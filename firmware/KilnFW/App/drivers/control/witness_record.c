// witness_record -- see witness_record.h.
#include "witness_record.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "witness_hotstart.h"
#include "witness_learn.h"

static bool zone_ok(int zone) { return zone >= 0 && zone < WITNESS_REC_ZONES; }

void witness_rec_reset(witness_record_t *r, bool hot_start, uint8_t run_id)
{
    memset(r, 0, sizeof *r);
    r->run_id = run_id;
    r->witness_seg = WITNESS_REC_SEG_NONE;
    r->pinned_zone = -1;
    for (int i = 0; i < WITNESS_SET_CONES; i++) r->cone_set[i] = -1;
    r->hot_start = hot_start;
    r->look_eta_min = -1;
    for (int i = 0; i < WITNESS_REC_ZONES; i++) r->first_reading_c[i] = NAN;
}

bool witness_rec_hot_start_update(witness_record_t *r, bool warm_started, bool live_edit_copy, bool prev_unfinished,
                                  const float first_reading_c[WITNESS_REC_ZONES])
{
    for (int i = 0; i < WITNESS_REC_ZONES; i++)
        if (isnan(r->first_reading_c[i]) && first_reading_c != NULL && !isnan(first_reading_c[i])) r->first_reading_c[i] = first_reading_c[i];
    // L3: once the sets are placed or a zone was observed the record is built on a cold estimate; flipping would invalidate it.
    bool observed = false;
    for (int i = 0; i < WITNESS_REC_ZONES; i++) observed = observed || r->z[i].observed;
    if (r->setup || observed) return r->hot_start;
    // Only ever upgrades false -> true (plan sec 3.6).
    if (!r->hot_start && witness_hot_start_decide(warm_started, live_edit_copy, prev_unfinished, r->first_reading_c, WITNESS_REC_ZONES))
        r->hot_start = true;
    return r->hot_start;
}

void witness_rec_set_origin_peak(witness_record_t *r, int dwell_min, float target_c)
{
    r->origin_valid = true;
    r->origin_peak_dwell_min = (uint16_t)(dwell_min < 0 ? 0 : dwell_min > 65535 ? 65535 : dwell_min);
    r->origin_peak_target_c = target_c;
}

void witness_rec_set_origin_plateau_hold(witness_record_t *r, int hold_min)
{
    r->origin_plateau_valid = true;
    r->origin_plateau_hold_min = (uint16_t)(hold_min < 0 ? 0 : hold_min > 65535 ? 65535 : hold_min);
}

static int late_lead_for(const witness_record_t *r)
{
    return witness_late_look_lead_min(r->origin_plateau_valid ? (int)r->origin_plateau_hold_min : -1);
}

static void look_due_eval(witness_record_t *r, const witness_look_in_t *in);

void witness_rec_look_clear(witness_record_t *r)
{
    r->look_due = WITNESS_LOOK_DUE_NONE;
    r->fu_armed = false;
    r->look_eta_min = -1;
}

void witness_rec_look_due_tick(witness_record_t *r, const witness_look_in_t *in)
{
    r->look_note = (in->rate_c_per_h <= 0.0 && !in->gate_can_wait && r->origin_plateau_valid && r->origin_plateau_hold_min == 0)
                       ? WITNESS_LOOK_NOTE_STEP_NO_HOLD : WITNESS_LOOK_NOTE_NONE;
    r->look_eta_min = -1;
    if (!r->setup) return;
    look_due_eval(r, in);
    const double eta = witness_rec_look_eta_min(r, in);
    if (isfinite(eta)) r->look_eta_min = (int16_t)(eta > 32000.0 ? 32000 : (int)ceil(eta));
}

static void look_due_eval(witness_record_t *r, const witness_look_in_t *in)
{
    if (r->look_due != WITNESS_LOOK_DUE_NONE && r->look_count != r->look_due_at) {
        if (r->look_due != WITNESS_LOOK_DUE_FOLLOWUP) r->ramp_look_done = true;
        if (r->look_due == WITNESS_LOOK_DUE_LATE) r->late_look_done = true;
        r->look_due = WITNESS_LOOK_DUE_NONE;
    }
    if (in->past_peak) {
        r->look_due = WITNESS_LOOK_DUE_NONE;
        r->fu_armed = false;
        return;
    }
    if (r->fu_armed && r->look_due == WITNESS_LOOK_DUE_NONE && in->now_s >= r->fu_due_at_s) {
        r->look_due = WITNESS_LOOK_DUE_FOLLOWUP;
        r->look_due_at = r->look_count;
        r->fu_armed = false;
    }
    if (!in->in_peak_ramp) return;
    const int late_lead = late_lead_for(r);
    if (late_lead > 0 && !r->late_look_done &&
        witness_look_reached(late_lead, in->peak_c, in->rate_c_per_h, in->sp_c, in->zone_c)) {
        if (r->look_due == WITNESS_LOOK_DUE_NONE) r->look_due_at = r->look_count;
        r->look_due = WITNESS_LOOK_DUE_LATE;
    } else if (!r->ramp_look_done && (r->look_due == WITNESS_LOOK_DUE_NONE || r->look_due == WITNESS_LOOK_DUE_FOLLOWUP) &&
               witness_look_reached(WITNESS_RAMP_LOOK_LEAD_MIN, in->peak_c, in->rate_c_per_h, in->sp_c, in->zone_c)) {
        /* the ramp look supersedes a latched follow-up and keeps its look_due_at: the one look that answers the follow-up also is the ramp look */
        if (r->look_due == WITNESS_LOOK_DUE_NONE) r->look_due_at = r->look_count;
        r->look_due = WITNESS_LOOK_DUE_RAMP;
    }
}

double witness_rec_look_eta_min(const witness_record_t *r, const witness_look_in_t *in)
{
    if (!r->setup || in->past_peak) return NAN;
    if (r->look_due != WITNESS_LOOK_DUE_NONE) return 0.0;
    const double fu = r->fu_armed ? (in->now_s >= r->fu_due_at_s ? 0.0 : (double)(r->fu_due_at_s - in->now_s) / 60.0) : NAN;
    if (!in->in_peak_ramp) return fu;
    const int late_lead = late_lead_for(r);
    const int lead = !r->ramp_look_done ? WITNESS_RAMP_LOOK_LEAD_MIN : (late_lead > 0 && !r->late_look_done) ? late_lead : 0;
    const double pk = lead <= 0 ? NAN : witness_look_eta_min(lead, in->peak_c, in->rate_c_per_h, in->sp_c, in->zone_c);
    return !isfinite(fu) ? pk : (!isfinite(pk) || fu < pk ? fu : pk);
}

bool witness_rec_setup(witness_record_t *r, uint8_t witness_seg, int working_dwell_min, float working_target_c, bool working_is_peak,
                       uint8_t placed_mask, const double lz0[WITNESS_REC_ZONES])
{
    if (r->setup) {
        if (witness_seg != r->witness_seg) { // M1: a re-setup only changes zones
            r->setup_refusal = WITNESS_SETUP_SEG_CHANGED;
            return false;
        }
    } else {
        if (!r->origin_valid) {
            r->setup_refusal = WITNESS_SETUP_NO_ORIGIN;
            return false;
        }
        if (!working_is_peak || !(fabsf(working_target_c - r->origin_peak_target_c) < 0.05f)) {
            r->setup_refusal = WITNESS_SETUP_PEAK_CHANGED; // the peak moved or was edited: the origin hold no longer describes it
            return false;
        }
        r->setup_refusal = WITNESS_SETUP_OK;
        r->setup = true;
        r->witness_seg = witness_seg;
        r->scheduled_dwell_min = r->origin_peak_dwell_min; // the ORIGIN profile's peak hold, captured at run start
        const int seed = working_dwell_min - r->scheduled_dwell_min;
        r->added_min = seed > 0 ? seed : 0; // HIGH 2
    }
    for (int i = 0; i < WITNESS_REC_ZONES; i++) {
        witness_rec_zone_t *z = &r->z[i];
        if ((placed_mask & (1u << i)) == 0) {
            if (r->pinned_zone == i) r->pinned_zone = -1; // a pinned zone that lost its set no longer pins
            r->odd_mask = (uint8_t)(r->odd_mask & ~(1u << i)); // its observations go, so does its behind latch
            r->fu_mask = (uint8_t)(r->fu_mask & ~(1u << i));
            const bool l_updated = z->l_updated, lz0_set = z->lz0_set; // L2: kept across unplace/re-place
            const double keep_lz0 = z->lz0;
            memset(z, 0, sizeof *z);
            z->l_updated = l_updated;
            z->lz0_set = lz0_set;
            z->lz0 = keep_lz0;
            continue;
        }
        if (z->placed) continue;
        z->placed = true;
        if (!z->lz0_set) {
            z->lz0 = lz0 != NULL ? lz0[i] : 0.0;
            z->lz0_set = lz0 != NULL; // NULL: the learned offsets were not readable yet, the caller sets L_z0 at the first look (M4)
        }
        z->dt_use = z->lz0;
    }
    r->seq++;
    r->gen++;
    return true;
}

int witness_rec_headroom_min(const witness_record_t *r)
{
    const int h = WITNESS_FIRING_ADD_MAX_MIN - r->added_min;
    return h > 0 ? h : 0;
}

void witness_rec_note_added(witness_record_t *r, int added_min)
{
    if (added_min <= 0) return;
    r->added_min += added_min;
    r->seq++;
}

bool witness_rec_learned_start_available(const witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx)
{
    if (!r->setup || r->pre_done || r->hot_start || r->look_committed || dwelling || !any_placed_learned) return false;
    for (int i = 0; i < WITNESS_REC_ZONES; i++)
        if (r->z[i].observed) return false; // M3: the learned-offset-only solve precedes every look
    return r->witness_seg != WITNESS_REC_SEG_NONE && seg_idx == (int)r->witness_seg;
}

double witness_rec_learn_target_preview(const witness_record_t *r, int zone, const witness_inference_t *inf)
{
    if (!zone_ok(zone) || inf == NULL || inf->look_again || inf->status != WITNESS_INF_OK) return NAN;
    const witness_rec_zone_t *z = &r->z[zone];
    double lo[WITNESS_REC_MAX_INTERVALS], hi[WITNESS_REC_MAX_INTERVALS];
    int n = inf->replaced_prev ? 0 : (int)z->nint;
    for (int i = 0; i < n; i++) {
        lo[i] = z->lo[i];
        hi[i] = z->hi[i];
    }
    if (n >= WITNESS_REC_MAX_INTERVALS) {
        memmove(&lo[0], &lo[1], (WITNESS_REC_MAX_INTERVALS - 1) * sizeof lo[0]);
        memmove(&hi[0], &hi[1], (WITNESS_REC_MAX_INTERVALS - 1) * sizeof hi[0]);
        n = WITNESS_REC_MAX_INTERVALS - 1;
    }
    lo[n] = inf->dt_lo;
    hi[n] = inf->dt_hi;
    n++;
    return witness_learn_target_from_intervals(lo, hi, n, z->lz0);
}

bool witness_rec_take_learned_start(witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx)
{
    if (!witness_rec_learned_start_available(r, any_placed_learned, dwelling, seg_idx)) return false;
    r->pre_done = true;
    r->learned_token = true;
    r->seq++;
    return true;
}

bool witness_rec_spend_learned_start(witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx)
{
    if (!witness_rec_learned_start_available(r, any_placed_learned, dwelling, seg_idx)) return false;
    r->pre_done = true; // the route already solved with learned_start forced: no token is left for a later solve (decision 62)
    r->seq++;
    return true;
}

void witness_rec_infer(const witness_record_t *r, int zone, const witness_cone_fit_t fit[WITNESS_SET_CONES],
                       const witness_state_t states[WITNESS_SET_CONES], double l_cur, witness_inference_t *out, uint32_t *token)
{
    memset(out, 0, sizeof *out);
    out->status = WITNESS_INF_BAD_INPUT;
    if (token) *token = 0;
    if (!zone_ok(zone)) return;
    const witness_rec_zone_t *z = &r->z[zone];
    if (token) *token = ((uint32_t)r->run_id << 24) | ((uint32_t)r->gen << 16) | z->zseq;
    const double d0 = z->observed ? z->dt_use : l_cur;
    witness_infer_firing(fit, states, z->lo, z->hi, z->nint, d0, z->lz0, out);
}

bool witness_rec_commit(witness_record_t *r, int zone, const witness_inference_t *inf, uint32_t token, double *learn_target,
                        bool *first_update)
{
    if (first_update) *first_update = false;
    if (learn_target) *learn_target = NAN;
    if (!zone_ok(zone) || !r->z[zone].placed || inf == NULL) return false;
    witness_rec_zone_t *z = &r->z[zone];
    if (inf->status != WITNESS_INF_OK) return false; // M4: never store a refused / NaN interval
    if (token != (((uint32_t)r->run_id << 24) | ((uint32_t)r->gen << 16) | z->zseq)) return false; // M4: stale infer
    z->dt_use = inf->dt_new;
    double tgt = NAN;
    if (!inf->look_again) {
        z->has_cap = true; // decision 52: a look-again keeps the earlier cap
        z->cap = inf->dt_cap;
        z->observed = true;
        if (inf->replaced_prev) { // decision 55: the replacing look restarts the recorded intervals and the learning list
            z->nint = 0;
            z->nrepl++;
        }
        if (z->nint >= WITNESS_REC_MAX_INTERVALS) { // full: drop the oldest
            memmove(&z->lo[0], &z->lo[1], (WITNESS_REC_MAX_INTERVALS - 1) * sizeof z->lo[0]);
            memmove(&z->hi[0], &z->hi[1], (WITNESS_REC_MAX_INTERVALS - 1) * sizeof z->hi[0]);
            z->nint = WITNESS_REC_MAX_INTERVALS - 1;
        }
        z->lo[z->nint] = inf->dt_lo;
        z->hi[z->nint] = inf->dt_hi;
        z->nint++;
        tgt = witness_learn_target_from_intervals(z->lo, z->hi, z->nint, z->lz0);
        if (first_update) *first_update = !z->l_updated;
        z->l_updated = true;
    }
    z->zseq++;
    r->seq++;
    r->look_committed = true;
    r->look_count++;
    if (learn_target) *learn_target = tgt;
    return true;
}

void witness_rec_zone_input(const witness_record_t *r, int zone, bool requested, const witness_inference_t *inf, int n_z,
                            double l_z, witness_zone_in_t *out)
{
    if (!zone_ok(zone)) return;
    const witness_rec_zone_t *z = &r->z[zone];
    const bool req = requested && z->placed && inf != NULL;
    out->observed = z->observed || (req && !inf->look_again); // decision 47: an all-Upright-only set is not observed
    out->dt_in_use = req ? inf->dt_new : z->dt_use;
    bool has_cap = z->has_cap;
    double cap = z->cap;
    if (req && !inf->look_again) { // decision 52: copy dt_cap while the intersection stands
        has_cap = true;
        cap = inf->dt_cap;
    }
    out->has_dt_cap = has_cap;
    out->dt_cap = cap;
    out->has_learned = n_z > 0; // decision 56
    out->l_z = l_z;
}

void witness_rec_solve_fill(witness_record_t *r, witness_solve_in_t *out)
{
    out->witness_seg = r->witness_seg == WITNESS_REC_SEG_NONE ? -1 : (int)r->witness_seg;
    out->scheduled_dwell_min = r->scheduled_dwell_min; // decision 49
    out->headroom_min = witness_rec_headroom_min(r);
    out->has_scheduled_dwell = r->setup; // decision 68 (w0): the record owns the scheduled hold, so decision 49 applies even at 0 min
    out->learned_start = r->learned_token;             // decision 62: one-shot
    r->learned_token = false;
}

void witness_rec_snapshot(const witness_record_t *r, witness_rec_snap_t *out)
{
    memset(out, 0, sizeof *out);
    out->setup = r->setup;
    out->hot_start = r->hot_start;
    out->pre_done = r->pre_done;
    out->look_committed = r->look_committed;
    out->witness_seg = r->witness_seg;
    out->seq = r->seq;
    out->scheduled_dwell_min = (int16_t)r->scheduled_dwell_min;
    out->origin_dwell_min = r->origin_valid ? (int16_t)r->origin_peak_dwell_min : (int16_t)-1;
    out->added_min = (int16_t)r->added_min;
    out->headroom_min = (int16_t)witness_rec_headroom_min(r);
    out->net_min = r->net_min;
    out->pinned_zone = r->pinned_zone;
    out->cones_frozen = r->cones_frozen;
    for (int i = 0; i < WITNESS_SET_CONES; i++) out->cone_set[i] = r->cone_set[i];
    out->cone_gen = r->cone_gen;
    for (int i = 0; i < WITNESS_REC_ZONES; i++) {
        out->z[i].placed = r->z[i].placed;
        out->z[i].observed = r->z[i].observed;
        out->z[i].has_cap = r->z[i].has_cap;
        out->z[i].anchored = r->z[i].anchored;
        out->z[i].tx_min = r->z[i].tx_min;
        out->z[i].nint = r->z[i].nint;
        out->z[i].nrepl = r->z[i].nrepl;
        out->z[i].dt_use = (float)r->z[i].dt_use;
        out->z[i].cap = (float)r->z[i].cap;
        out->z[i].lz0 = (float)r->z[i].lz0;
        out->z[i].lz0_set = r->z[i].lz0_set;
    }
}

// ---- WP7b ----
uint32_t witness_rec_zone_token(const witness_record_t *r, int zone)
{
    if (!zone_ok(zone)) return 0;
    return ((uint32_t)r->run_id << 24) | ((uint32_t)r->gen << 16) | r->z[zone].zseq;
}

bool witness_rec_commit_anchor(witness_record_t *r, int zone, double tx_min, double dt_c, uint32_t token)
{
    if (!r->hot_start || !isfinite(dt_c)) return false; // anchoring exists only for a hot start
    if (!zone_ok(zone) || !r->setup || !r->z[zone].placed || r->z[zone].anchored) return false;
    if (!(isfinite(tx_min) && tx_min >= 0.0)) return false;
    witness_rec_zone_t *z = &r->z[zone];
    if (token != witness_rec_zone_token(r, zone)) return false;
    z->anchored = true;
    z->tx_min = (float)tx_min;
    z->dt_use = dt_c; // the anchoring dT, and the zone's cautious cap (decision 52: every observed zone has its cap)
    z->has_cap = true;
    z->cap = dt_c;
    z->observed = true; // the anchoring look counts as an observation: the set drives (sim_witness.c)
    z->zseq++;
    r->seq++;
    r->look_committed = true;
    r->look_count++;
    return true;
}

bool witness_rec_set_pinned(witness_record_t *r, int zone)
{
    if (zone != -1 && (!zone_ok(zone) || !r->z[zone].placed)) return false;
    if (r->pinned_zone != zone) {
        r->pinned_zone = (int8_t)zone;
        r->seq++;
    }
    return true;
}

/* WP9: a zone's learned offset changed outside a look (undo, reset_learned, invalidation): L_z0 follows it, or the next apply would step from the
 * old value and overwrite the change (plan sec 7.1 route notes). The zone has no learning step this firing any more (l_updated false: the next
 * look counts as its first update again); an unobserved set predicts at the new offset. */
bool witness_rec_set_lz0(witness_record_t *r, int zone, double lz0)
{
    if (!zone_ok(zone) || !isfinite(lz0)) return false;
    witness_rec_zone_t *z = &r->z[zone];
    z->lz0 = lz0;
    z->lz0_set = true;
    z->l_updated = false;
    if (z->placed && !z->observed) z->dt_use = lz0;
    r->seq++;
    return true;
}

int witness_rec_freeze_cone_set(witness_record_t *r, const int cones[WITNESS_SET_CONES], uint32_t live_gen)
{
    if (!r->setup) return WITNESS_FREEZE_NO_SETUP;
    for (int i = 0; i < WITNESS_SET_CONES; i++)
        if (cones[i] < 0 || cones[i] > 127) return WITNESS_FREEZE_BAD_CONE;
    for (int i = 0; i < WITNESS_SET_CONES; i++) r->cone_set[i] = (int8_t)cones[i];
    r->cone_gen = live_gen;
    r->cones_frozen = true;
    r->gen++; // Change sets: every infer token taken against the old set is stale
    r->seq++;
    return WITNESS_FREEZE_OK;
}

// ---- WP7c: decision 68 caller duties ----
// Mark one zone's set for witness_tc, THIS look only. status OK (BENT / UPRIGHT_LB); with implausible, an IMPLAUSIBLE refusal is also marked (display).
static void tc_mark(const witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES], bool implausible,
                    witness_tc_zone_in_t tq[WITNESS_REC_ZONES])
{
    memset(tq, 0, sizeof(witness_tc_zone_in_t) * WITNESS_REC_ZONES);
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        const witness_inference_t *f = inf[z];
        if (f == NULL || !r->z[z].placed) continue;
        const bool okst = f->status == WITNESS_INF_OK || (implausible && f->status == WITNESS_INF_IMPLAUSIBLE);
        if (!okst) continue;
        if (f->look_again) {
            if (isfinite(f->dt_lo)) tq[z].kind = WITNESS_TC_UPRIGHT_LB, tq[z].dt = f->dt_lo;
        } else {
            double dt = f->dt_new;
            if (!isfinite(dt)) dt = isfinite(f->dt_lo) ? f->dt_lo : f->dt_hi;
            if (isfinite(dt)) tq[z].kind = WITNESS_TC_BENT, tq[z].dt = dt;
        }
    }
}

void witness_rec_tc_eval_ctl(const witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES], witness_tc_out_t *o)
{
    witness_tc_zone_in_t tq[WITNESS_REC_ZONES];
    tc_mark(r, inf, false, tq); // (a) no learned inputs: has_learned false, n_z 0 (zeroed by tc_mark)
    witness_tc_suspect(tq, WITNESS_REC_ZONES, WITNESS_TC_SUSPECT_TH_C, o);
    if (o->zones_differ) memset(o, 0, sizeof *o); // every latch, step and e2 decision needs !zones_differ (sim_witness.c)
}

void witness_rec_tc_eval_disp(const witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES],
                              const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES], witness_tc_out_t *o)
{
    witness_tc_zone_in_t tq[WITNESS_REC_ZONES];
    tc_mark(r, inf, true, tq);
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        if (n_z != NULL && l_z != NULL && n_z[z] > 0) {
            tq[z].has_learned = true;
            tq[z].l_z = l_z[z];
            tq[z].n_z = n_z[z];
        }
    }
    witness_tc_suspect(tq, WITNESS_REC_ZONES, WITNESS_TC_SUSPECT_TH_C, o);
}

void witness_rec_tc_zone_fill(const witness_record_t *r, const witness_tc_out_t *o_ctl, int zone, const witness_inference_t *inf,
                              witness_zone_in_t *zi, witness_trim_zone_t *tz)
{
    if (!zone_ok(zone)) return;
    const bool req = inf != NULL && r->z[zone].placed;
    const bool repl = req && inf->replaced_prev; // decision 55 / L4: a replacing look restarts the zone's flag
    const unsigned bit = 1u << zone;
    bool odd = (r->odd_mask & bit) != 0u && !repl;
    if ((witness_tc_behind_mask(o_ctl) & bit) != 0u) odd = true; // (b) this look's behind-mask joins the latch for THIS solve
    tz->odd = odd;
    tz->ahead = witness_tc_ahead(o_ctl, zone); // M1: flagged AHEAD at THIS look: never raised
    double lag_c = 0.0;
    tz->step_c = 0.0f;
    if (witness_tc_step_lag(o_ctl, zone, &lag_c)) tz->step_c = (float)witness_trim_flag_step_c(lag_c); // (d)
    zi->lb_only = false;
    if (req && inf->status == WITNESS_INF_OK && inf->look_again && isfinite(inf->dt_lo) && witness_tc_lb_driver(o_ctl, zone)) { // (c) e2
        zi->observed = true;
        zi->dt_in_use = inf->dt_lo;
        zi->has_dt_cap = true;
        zi->dt_cap = inf->dt_lo;
        zi->lb_only = true;
    }
}

void witness_rec_tc_pack(const witness_tc_out_t *o, witness_tc_sum_t *out)
{
    memset(out, 0, sizeof *out);
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        out->reason[z] = (uint8_t)o->reason[z];
        out->behind_c[z] = (float)o->excess_behind_c[z];
        out->ahead_c[z] = (float)o->excess_ahead_c[z];
    }
    out->differ = o->zones_differ;
    out->differ_c = o->zones_differ ? (float)o->differ_c : 0.0f;
}

uint32_t witness_rec_tc_token(const witness_record_t *r)
{
    if (!r->setup) return 0u;
    return ((uint32_t)r->run_id << 24) | ((uint32_t)r->gen << 16) | r->seq;
}

// The learned reasons alone (no look marked), so their excess is never mixed into the look's own.
static void tc_eval_learned(const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES], witness_tc_out_t *o)
{
    witness_tc_zone_in_t tq[WITNESS_REC_ZONES];
    memset(tq, 0, sizeof tq);
    for (int z = 0; z < WITNESS_REC_ZONES; z++)
        if (n_z != NULL && l_z != NULL && n_z[z] > 0) tq[z].has_learned = true, tq[z].l_z = l_z[z], tq[z].n_z = n_z[z];
    witness_tc_suspect(tq, WITNESS_REC_ZONES, WITNESS_TC_SUSPECT_TH_C, o);
}

int witness_rec_gross_count(int count, double behind_c, double learned_part)
{
    const double ex = behind_c - (learned_part > 0.0 ? learned_part : 0.0); // only the part the learned offset does not explain counts
    if (ex >= WITNESS_TC_BLOCK_EXCESS_C && count < 255) count++;
    return count;
}

double witness_rec_learned_part(const witness_record_t *r, int z, const int n_z[WITNESS_REC_ZONES])
{
    if (!zone_ok(z) || n_z == NULL || n_z[z] <= 0 || !r->z[z].lz0_set) return 0.0;
    double v[WITNESS_REC_ZONES];
    int n = 0;
    for (int i = 0; i < WITNESS_REC_ZONES; i++)
        if (n_z[i] > 0 && r->z[i].lz0_set) v[n++] = r->z[i].lz0;
    const double med = witness_tc_median(v, n); // the same median witness_tc's learned reasons use
    if (!isfinite(med)) return 0.0;
    const double part = r->z[z].lz0 - med;
    return part > 0.0 ? part : 0.0;
}

bool witness_rec_gross_note(witness_record_t *r, int z, double behind_c, const int n_z[WITNESS_REC_ZONES])
{
    if (!zone_ok(z)) return false;
    const uint8_t w0 = r->warn_mask, g0 = r->gross_mask;
    r->warn_mask = (uint8_t)(r->warn_mask | (1u << z));
    const double part = witness_rec_learned_part(r, z, n_z);
    const bool seen = (r->gross_seen & (1u << z)) != 0u;
    const bool spaced = !seen || r->tc_now_s >= r->gross_last_s[z] + (uint32_t)WITNESS_TC_FOLLOWUP_LOOK_MIN * 60u;
    if (spaced && witness_rec_gross_count(0, behind_c, part) > 0) {
        r->gross_cnt[z] = (uint8_t)witness_rec_gross_count(r->gross_cnt[z], behind_c, part);
        r->gross_last_s[z] = r->tc_now_s;
        r->gross_seen = (uint8_t)(r->gross_seen | (1u << z));
        if (r->gross_cnt[z] >= WITNESS_TC_BLOCK_LOOKS) r->gross_mask = (uint8_t)(r->gross_mask | (1u << z));
    }
    const bool changed = r->warn_mask != w0 || r->gross_mask != g0;
    if (changed) r->suspect_dirty = true;
    return changed;
}

bool witness_rec_note_implausible(witness_record_t *r, const witness_inference_t *const inf[WITNESS_REC_ZONES],
                                  const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES])
{
    (void)l_z;
    witness_tc_zone_in_t tq[WITNESS_REC_ZONES];
    tc_mark(r, inf, true, tq);
    for (int z = 0; z < WITNESS_REC_ZONES; z++) // neighbours must be OK: another refused (implausible) zone makes the look untrustworthy
        if (inf[z] != NULL && r->z[z].placed && inf[z]->status != WITNESS_INF_OK && inf[z]->status != WITNESS_INF_IMPLAUSIBLE) return false;
    witness_tc_out_t o;
    witness_tc_suspect(tq, WITNESS_REC_ZONES, WITNESS_TC_SUSPECT_TH_C, &o);
    if (o.zones_differ) return false;
    const unsigned behind = witness_tc_behind_mask(&o);
    bool changed = false;
    int implausible = 0;
    for (int z = 0; z < WITNESS_REC_ZONES; z++)
        if (inf[z] != NULL && r->z[z].placed && inf[z]->status == WITNESS_INF_IMPLAUSIBLE) implausible++;
    if (implausible != 1) return false; // exactly one refused zone, the rest OK
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        const witness_inference_t *f = inf[z];
        if (f == NULL || !r->z[z].placed || f->status != WITNESS_INF_IMPLAUSIBLE) continue;
        if ((behind & (1u << z)) == 0u || witness_tc_ahead(&o, z)) continue;
        if (tq[z].dt <= (double)WITNESS_DT_HARD_C) continue; // high side only
        if (witness_rec_gross_note(r, z, o.excess_behind_c[z], n_z)) changed = true;
    }
    return changed;
}

bool witness_rec_tc_commit(witness_record_t *r, uint32_t token, const witness_inference_t *const inf[WITNESS_REC_ZONES],
                           const int n_z[WITNESS_REC_ZONES], const double l_z[WITNESS_REC_ZONES])
{
    if (token == 0u || token != witness_rec_tc_token(r)) return false;
    witness_tc_out_t o; // one buffer, reused: the control pass, then the learned-only pass
    witness_tc_zone_in_t tq[WITNESS_REC_ZONES];
    tc_mark(r, inf, false, tq);
    witness_tc_suspect(tq, WITNESS_REC_ZONES, WITNESS_TC_SUSPECT_TH_C, &o);
    witness_tc_sum_t cur;
    witness_rec_tc_pack(&o, &cur); // the look's own output (zones_differ kept for the summary)
    if (o.zones_differ) memset(&o, 0, sizeof o);
    const unsigned behind = witness_tc_behind_mask(&o);
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        if (inf[z] != NULL && r->z[z].placed && inf[z]->replaced_prev) { // LOW-3: a replaced zone starts over: latch and follow-up memory
            r->odd_mask = (uint8_t)(r->odd_mask & ~(1u << z));
            r->fu_mask = (uint8_t)(r->fu_mask & ~(1u << z));
            r->gross_cnt[z] = 0u;
            r->gross_mask = (uint8_t)(r->gross_mask & ~(1u << z));
            r->gross_seen = (uint8_t)(r->gross_seen & ~(1u << z));
        }
        if ((behind & (1u << z)) != 0u) {
            r->odd_mask = (uint8_t)(r->odd_mask | (1u << z));
            (void)witness_rec_gross_note(r, z, cur.behind_c[z], n_z);
        }
    }
    // decision 69: a BEHIND / lower-bound flag (the under-fire side the trims act on) of a zone that no earlier look of the firing carried asks for a follow-up
    // look. An AHEAD flag does not: the follow-up of a low-reading zone's mirror cells only raised its neighbours (measured, plan decision 69).
    // Its own memory (fu_mask), not tc_run.reason: `behind` is already empty for a zones_differ look (LOW-2), and a replacement clears the zone (LOW-3).
    {
        const bool fresh = (behind & ~(unsigned)r->fu_mask & 0xFFu) != 0u;
        r->fu_mask = (uint8_t)(r->fu_mask | (behind & 0xFFu));
        cur.followup_min = fresh ? (uint8_t)WITNESS_TC_FOLLOWUP_LOOK_MIN : 0u;
    }
    tc_eval_learned(n_z, l_z, &o);
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        cur.reason[z] = (uint8_t)(cur.reason[z] | o.reason[z]);
        cur.lbehind_c[z] = (float)o.excess_behind_c[z];
        cur.lahead_c[z] = (float)o.excess_ahead_c[z];
    }
    r->tc_last = cur;
    r->tc_seen = true;
    // WP11 / decision 69: the follow-up look is server state (last look time + followup_min), so a reload, another device or a viewer sees it; a later
    // look without a follow-up disarms it
    r->fu_armed = cur.followup_min > 0u;
    r->fu_due_at_s = r->tc_now_s + (uint32_t)cur.followup_min * 60u;
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        r->tc_run.reason[z] = (uint8_t)(r->tc_run.reason[z] | cur.reason[z]);
        if (cur.behind_c[z] > r->tc_run.behind_c[z]) r->tc_run.behind_c[z] = cur.behind_c[z];
        if (cur.ahead_c[z] > r->tc_run.ahead_c[z]) r->tc_run.ahead_c[z] = cur.ahead_c[z];
        if (cur.lbehind_c[z] > r->tc_run.lbehind_c[z]) r->tc_run.lbehind_c[z] = cur.lbehind_c[z];
        if (cur.lahead_c[z] > r->tc_run.lahead_c[z]) r->tc_run.lahead_c[z] = cur.lahead_c[z];
    }
    if (cur.differ) {
        r->tc_run.differ = true;
        if (cur.differ_c > r->tc_run.differ_c) r->tc_run.differ_c = cur.differ_c;
    }
    r->seq++;
    return true;
}

bool witness_rec_commit_look(witness_record_t *r, uint32_t tc_token, const uint32_t zone_tok[WITNESS_REC_ZONES],
                             const witness_inference_t *const inf[WITNESS_REC_ZONES], const int n_z[WITNESS_REC_ZONES],
                             const double l_z[WITNESS_REC_ZONES], double learn_target[WITNESS_REC_ZONES], bool first_update[WITNESS_REC_ZONES])
{
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        if (learn_target) learn_target[z] = NAN;
        if (first_update) first_update[z] = false;
    }
    if (tc_token == 0u || tc_token != witness_rec_tc_token(r)) return false;
    for (int z = 0; z < WITNESS_REC_ZONES; z++) { // validate everything first: all or nothing
        if (inf[z] == NULL) continue;
        if (!r->z[z].placed || inf[z]->status != WITNESS_INF_OK || zone_tok == NULL || zone_tok[z] != witness_rec_zone_token(r, z)) return false;
    }
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        if (inf[z] == NULL) continue;
        double t = NAN;
        bool fu = false;
        if (!witness_rec_commit(r, z, inf[z], zone_tok[z], &t, &fu)) return false; // cannot happen after the validation above
        if (learn_target) learn_target[z] = t;
        if (first_update) first_update[z] = fu;
    }
    // the tc commit takes its own token: the zone commits above bumped seq
    return witness_rec_tc_commit(r, witness_rec_tc_token(r), inf, n_z, l_z);
}

int witness_rec_tc_items(const witness_tc_sum_t *s, witness_tc_item_t *items, int max)
{
    int n = 0;
    for (int z = 0; z < WITNESS_REC_ZONES; z++) {
        const unsigned rs = s->reason[z];
        uint8_t kind = 0;
        float ex = 0.0f;
        if (rs & WITNESS_TC_REASON_BEHIND) kind = WITNESS_TC_ITEM_BEHIND, ex = s->behind_c[z];
        else if (rs & WITNESS_TC_REASON_UPRIGHT_LB) kind = WITNESS_TC_ITEM_BEHIND_AT_LEAST, ex = s->behind_c[z];
        else if (rs & WITNESS_TC_REASON_LEARNED_BEHIND) kind = WITNESS_TC_ITEM_LEARNED_BEHIND, ex = s->lbehind_c[z];
        if (kind != 0 && n < max) items[n].zone = (uint8_t)z, items[n].reason = kind, items[n].excess_c = ex, n++;
        kind = 0;
        if (rs & WITNESS_TC_REASON_AHEAD) kind = WITNESS_TC_ITEM_AHEAD, ex = s->ahead_c[z];
        else if (rs & WITNESS_TC_REASON_LEARNED_AHEAD) kind = WITNESS_TC_ITEM_LEARNED_AHEAD, ex = s->lahead_c[z];
        if (kind != 0 && n < max) items[n].zone = (uint8_t)z, items[n].reason = kind, items[n].excess_c = ex, n++;
    }
    return n;
}


int32_t witness_rec_event_arg_dwell(int new_dwell_min, int old_dwell_min)
{
    const uint32_t n = (uint32_t)(new_dwell_min < 0 ? 0 : new_dwell_min > 65535 ? 65535 : new_dwell_min);
    const uint32_t o = (uint32_t)(old_dwell_min < 0 ? 0 : old_dwell_min > 65535 ? 65535 : old_dwell_min);
    return (int32_t)((n << 16) | o);
}

void witness_rec_note_net(witness_record_t *r, int old_dwell_min, int new_dwell_min)
{
    const int d = new_dwell_min - old_dwell_min;
    if (d == 0) return;
    int v = (int)r->net_min + d;
    r->net_min = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    r->seq++;
}

static int note_label(char *dst, size_t cap, const char *label)
{
    // 05HALF -> 05H, 5HALF -> 5H
    size_t n = 0;
    for (; label != NULL && label[n] != '\0' && n + 1 < cap; n++) dst[n] = label[n];
    dst[n] = '\0';
    if (n >= 5 && strcmp(dst + n - 4, "HALF") == 0) dst[n - 3] = '\0'; // keep the H
    return (int)strlen(dst);
}

static char st_ch(int s) { return (char)('0' + (s < 0 ? 0 : s > 3 ? 3 : s)); }

int witness_rec_note_obs(char *buf, int cap, const char *cone_label, const int states[WITNESS_SET_CONES], double dt_c, bool ramp)
{
    char lb[8];
    note_label(lb, sizeof lb, cone_label);
    snprintf(buf, (size_t)cap, "%s %c%c%c %+.1f%s", lb, st_ch(states[0]), st_ch(states[1]), st_ch(states[2]), dt_c, ramp ? "r" : "");
    return (int)strlen(buf);
}

int witness_rec_note_anchor(char *buf, int cap, const char *cone_label, const int states[WITNESS_SET_CONES], double tx_min)
{
    char lb[8];
    note_label(lb, sizeof lb, cone_label);
    snprintf(buf, (size_t)cap, "%s %c%c%c a%.0f", lb, st_ch(states[0]), st_ch(states[1]), st_ch(states[2]), tx_min);
    return (int)strlen(buf);
}

int witness_rec_note_learn(char *buf, int cap, int zone, int kind, double offset_c, int n)
{
    switch (kind) {
    case WITNESS_LEARN_NOTE_N: snprintf(buf, (size_t)cap, "z%d %+.1f n%d", zone, offset_c, n); break;
    case WITNESS_LEARN_NOTE_BIG: snprintf(buf, (size_t)cap, "z%d %+.1f big", zone, offset_c); break;
    case WITNESS_LEARN_NOTE_UNDO: snprintf(buf, (size_t)cap, "z%d undo", zone); break;
    case WITNESS_LEARN_NOTE_RESET: snprintf(buf, (size_t)cap, "z%d reset", zone); break;
    default: snprintf(buf, (size_t)cap, "z%d cal", zone); break;
    }
    return (int)strlen(buf);
}

int witness_rec_note_trim(char *buf, int cap, int seg, double trim_c)
{
    snprintf(buf, (size_t)cap, "seg%d %+.1f", seg, trim_c);
    return (int)strlen(buf);
}
