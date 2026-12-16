// witness_record -- see witness_record.h.
#include "witness_record.h"

#include <math.h>
#include <string.h>

#include "witness_hotstart.h"
#include "witness_learn.h"

static bool zone_ok(int zone) { return zone >= 0 && zone < WITNESS_REC_ZONES; }

void witness_rec_reset(witness_record_t *r, bool hot_start, uint8_t run_id)
{
    memset(r, 0, sizeof *r);
    r->run_id = run_id;
    r->witness_seg = WITNESS_REC_SEG_NONE;
    r->hot_start = hot_start;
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
            z->lz0_set = true;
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

bool witness_rec_take_learned_start(witness_record_t *r, bool any_placed_learned, bool dwelling, int seg_idx)
{
    if (!r->setup || r->pre_done || r->hot_start || dwelling || !any_placed_learned) return false;
    for (int i = 0; i < WITNESS_REC_ZONES; i++)
        if (r->z[i].observed) return false; // M3: the learned-offset-only solve precedes every look
    if (r->witness_seg == WITNESS_REC_SEG_NONE || seg_idx != (int)r->witness_seg) return false;
    r->pre_done = true;
    r->learned_token = true;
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
    if (token) *token = ((uint32_t)r->run_id << 24) | ((uint32_t)r->run_id << 24) | ((uint32_t)r->gen << 16) | z->zseq;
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
    if (token != (((uint32_t)r->run_id << 24) | ((uint32_t)r->run_id << 24) | ((uint32_t)r->gen << 16) | z->zseq)) return false; // M4: stale infer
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
    out->learned_start = r->learned_token;             // decision 62: one-shot
    r->learned_token = false;
}

void witness_rec_snapshot(const witness_record_t *r, witness_rec_snap_t *out)
{
    memset(out, 0, sizeof *out);
    out->setup = r->setup;
    out->hot_start = r->hot_start;
    out->pre_done = r->pre_done;
    out->witness_seg = r->witness_seg;
    out->seq = r->seq;
    out->scheduled_dwell_min = (int16_t)r->scheduled_dwell_min;
    out->added_min = (int16_t)r->added_min;
    out->headroom_min = (int16_t)witness_rec_headroom_min(r);
    for (int i = 0; i < WITNESS_REC_ZONES; i++) {
        out->z[i].placed = r->z[i].placed;
        out->z[i].observed = r->z[i].observed;
        out->z[i].has_cap = r->z[i].has_cap;
        out->z[i].nint = r->z[i].nint;
        out->z[i].nrepl = r->z[i].nrepl;
        out->z[i].dt_use = (float)r->z[i].dt_use;
        out->z[i].cap = (float)r->z[i].cap;
        out->z[i].lz0 = (float)r->z[i].lz0;
    }
}
