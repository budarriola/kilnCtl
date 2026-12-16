#include "witness_trim.h"

#include <math.h>
#include <string.h>

#define EPS 1e-9

static bool wt_finite(double v) { return isfinite(v) != 0; }
static int imax_i(int a, int b) { return a > b ? a : b; }

double witness_trim_flag_step_c(double excess_c)
{
    if (!wt_finite(excess_c) || !(excess_c > (double)WITNESS_TRIM_STEP_C)) return (double)WITNESS_TRIM_STEP_C;
    double v = floor(excess_c / WITNESS_TRIM_RES_C + 1e-9) * WITNESS_TRIM_RES_C;
    if (v > (double)WITNESS_TRIM_MAX_C) v = (double)WITNESS_TRIM_MAX_C;
    return v;
}

static double zone_step(const witness_trim_zone_t *z)
{
    const double s = (double)z->step_c;
    if (!wt_finite(s) || !(s > (double)WITNESS_TRIM_STEP_C)) return (double)WITNESS_TRIM_STEP_C;
    return s > (double)WITNESS_TRIM_MAX_C ? (double)WITNESS_TRIM_MAX_C : s;
}

witness_trim_reason_t witness_trim_check(const witness_trim_zone_t *z, double new_trim_c)
{
    if (!z || !wt_finite(new_trim_c) || !wt_finite(z->trim_now_c) || !wt_finite(z->target_c) || !wt_finite(z->max_temp_c) ||
        !wt_finite(z->ff_k_dc))
        return WITNESS_TRIM_BAD_INPUT;
    const double now = z->trim_now_c;
    const bool change = new_trim_c != now;
    if (change && !z->eligible) return WITNESS_TRIM_NOT_ELIGIBLE;
    const double q = new_trim_c / WITNESS_TRIM_RES_C;
    if (fabs(q - floor(q + 0.5)) > 1e-6) return WITNESS_TRIM_NOT_RES;
    if (fabs(new_trim_c) > (double)WITNESS_TRIM_MAX_C + EPS) return WITNESS_TRIM_MAX;
    if (fabs(new_trim_c - now) > ((new_trim_c > now && z->ahead) ? (double)WITNESS_TRIM_STEP_C : zone_step(z)) + EPS) return WITNESS_TRIM_STEP;
    if (new_trim_c > now) { // any raise, whatever the sign of the trim
        if ((double)z->target_c + new_trim_c > (double)z->max_temp_c - (double)WITNESS_TRIM_CEIL_MARGIN_C + EPS)
            return WITNESS_TRIM_CEILING;
        if (z->finish_short) return WITNESS_TRIM_FINISH_SHORT;
        if (!(z->duty >= 0.0f && z->duty < (float)WITNESS_TRIM_DUTY_MAX)) return WITNESS_TRIM_FULL_POWER; // also NaN
        const double inc = new_trim_c > new_trim_c - now ? new_trim_c : new_trim_c - now; // the larger of total and change
        if (z->ff_k_dc > 0.0f && !((double)z->duty + inc / (double)z->ff_k_dc <= WITNESS_TRIM_MODEL_DUTY_MAX + EPS))
            return WITNESS_TRIM_MODEL_DUTY;
    }
    return WITNESS_TRIM_OK;
}

void witness_trim_range(const witness_trim_zone_t *z, double *lo, double *hi)
{
    double l = 0.0, h = 0.0;
    if (z && wt_finite(z->trim_now_c)) {
        l = h = z->trim_now_c;
        if (witness_trim_check(z, z->trim_now_c) == WITNESS_TRIM_OK || z->trim_now_c == 0.0) {
            for (double v = z->trim_now_c + WITNESS_TRIM_RES_C; v <= z->trim_now_c + zone_step(z) + EPS; v += WITNESS_TRIM_RES_C) {
                if (witness_trim_check(z, v) != WITNESS_TRIM_OK) break;
                h = v;
            }
            for (double v = z->trim_now_c - WITNESS_TRIM_RES_C; v >= z->trim_now_c - zone_step(z) - EPS; v -= WITNESS_TRIM_RES_C) {
                if (witness_trim_check(z, v) != WITNESS_TRIM_OK) break;
                l = v;
            }
        }
    }
    if (lo) *lo = l;
    if (hi) *hi = h;
}

double witness_trim_coupling_gain(double coupling, double ff_k_dc)
{
    if (!wt_finite(coupling) || !wt_finite(ff_k_dc) || !(ff_k_dc > 0.0) || !(coupling > 0.0)) return WITNESS_TRIM_COUPLING_FALLBACK;
    double g = coupling / ff_k_dc;
    if (g > 1.0) g = 1.0;
    return g;
}

double witness_trim_spread(const witness_trim_zone_t *z, const double *t, int n)
{
    if (!z || !t || n <= 0 || n > WITNESS_TRIM_ZONES) return NAN;
    double lo = 0.0, hi = 0.0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!z[i].heating) continue;
        if (!wt_finite(t[i]) || !wt_finite(z[i].mean_c) || !wt_finite(z[i].trim_applied_c)) return NAN;
        const double v = (double)z[i].mean_c + t[i] - (double)z[i].trim_applied_c;
        if (k == 0 || v < lo) lo = v;
        if (k == 0 || v > hi) hi = v;
        k++;
    }
    return k ? hi - lo : 0.0;
}

bool witness_trim_spread_ok(const witness_trim_zone_t *z, const double *t, int n, double cross)
{
    if (!wt_finite(cross)) return false;
    const double sp = witness_trim_spread(z, t, n);
    if (isnan(sp)) return false;
    if (!(cross > 0.0)) return true;
    return sp <= cross - (double)WITNESS_TRIM_XZONE_MARGIN_C + EPS;
}

// ---- plans ----

static witness_fc_in_t fc_with(const witness_fc_in_t *base, double rn, double trim_final)
{
    witness_fc_in_t f = *base;
    f.peak_hold_min = (float)rn;
    f.trim_final_c = (float)trim_final;
    f.stalled_peak = false; // WP2e C5: guard forecasts never use the stalled temperature; fire_f sets it per zone
    return f;
}

typedef struct {
    const witness_trim_in_t *in;
    int n;
    bool any_pinned;
    double rn;   // remaining hold the firing forecasts are sized for (the cut hold under a Trim plan, reading 57)
    double rg;   // remaining hold of the guard checks: the current schedule (never shortened: conservative)
    double glim; // guard limit F (decision 44)
    bool drive[WITNESS_TRIM_ZONES];
    bool cap[WITNESS_TRIM_ZONES];
} ctx_t;

// Decision 68 (odd-by-flag): may zone i be raised in the Trim + hold plan? With no zone latched behind every zone may (today's
// behaviour); otherwise only the latched ones.
static bool raise_allowed(const ctx_t *c, int i)
{
    bool any = false;
    for (int j = 0; j < c->n; j++)
        if (c->drive[j] && c->in->trim_zone[j].odd) any = true; // only a driving odd zone can be raised
    return !any || c->in->trim_zone[i].odd;
}

static double fire_f(const ctx_t *c, int i, double trim_total)
{
    const witness_zone_in_t *z = &c->in->solve.zones[i];
    witness_fc_in_t f = fc_with(z->fc, c->rn, trim_total);
    f.stalled_peak = z->stalled;
    return witness_forecast_f(c->in->solve.fire_cone, z->f_fire, z->s_fire, z->dt_in_use, &f);
}

static bool fire_met(const ctx_t *c, int i, double trim_total)
{
    const double f = fire_f(c, i, trim_total);
    return f >= WITNESS_F_DOWN; // NaN fails
}

// Neighbour rise on zone i from the other zones' TOTAL trims (g * trim, positive trims only: a negative trim's
// cooling is never credited).
static double nb_for(const ctx_t *c, int i, const double *t)
{
    double nb = 0.0;
    for (int zz = 0; zz < c->n; zz++)
        if (zz != i && t[zz] > 0.0)
            nb += witness_trim_coupling_gain(c->in->coupling[i][zz], c->in->trim_zone[zz].ff_k_dc) * t[zz];
    return nb;
}

// Guard cone F of capping zone i at hold rn with own total trim and the neighbour rise.
static double guard_f(const ctx_t *c, int i, const double *t, double rn)
{
    const witness_zone_in_t *z = &c->in->solve.zones[i];
    const double nb = nb_for(c, i, t);
    const witness_fc_in_t f = fc_with(z->fc, rn, t[i] + nb);
    return witness_forecast_f(c->in->solve.guard_cone, z->f_guard, z->s_guard, witness_zone_cap_dt(c->in->solve.zones, c->n, i), &f);
}

// Guard cap obeyed for capping zone i: F < the guard limit at rn, or already at or above it on the unchanged trims on the CURRENT schedule
// (c->rn, not the longer final hold) and not worse.
static bool guard_ok(const ctx_t *c, int i, const double *t, double rn, const double *t0)
{
    const double g = guard_f(c, i, t, rn);
    if (isnan(g)) return false;
    if (g < c->glim) return true;
    const double g0 = guard_f(c, i, t0, c->rg);
    return !isnan(g0) && g0 >= c->glim && g <= g0 + EPS;
}

static void plan_clear(witness_plan_t *p, const ctx_t *c)
{
    memset(p, 0, sizeof(*p));
    for (int i = 0; i < WITNESS_TRIM_ZONES; i++)
        p->new_trim_c[i] = i < c->n ? (double)c->in->trim_zone[i].trim_now_c : 0.0;
}

static bool changed_trims(const ctx_t *c, const double *t)
{
    for (int i = 0; i < c->n; i++)
        if (t[i] != (double)c->in->trim_zone[i].trim_now_c) return true;
    return false;
}

// Judged on the integer hold (the one that would be written), not the continuous r.
static bool hold_meets(const ctx_t *c, const witness_hold_out_t *h)
{
    if (!h->ok || h->note == WITNESS_NOTE_NO_DRIVER) return false;
    const int nf = h->changed ? h->new_dwell_min : c->in->solve.dwell_min_old;
    if ((double)nf - h->elapsed_min >= h->r_need - EPS) return true;
    // Decision 51 (reading): a shortfall that is purely the deadband (the solve left the hold unchanged because the
    // needed change is under it) meets. A guard-cap cut keeps "not meeting" (decision 36).
    return !h->changed && h->limited_by != WITNESS_LIM_GUARD_CAP && h->r_need - h->r_now < (double)WITNESS_DEADBAND_MIN;
}

// Trim plan: smallest raise per driving zone behind, trim reduction for driving zones ahead with a positive
// trim, smallest negative trim on non-driving relay zones whose guard cone would otherwise be hit.
static bool build_trims(const ctx_t *c, double *t)
{
    const witness_trim_zone_t *tz = c->in->trim_zone;
    bool raised[WITNESS_TRIM_ZONES] = {false};
    for (int i = 0; i < c->n; i++) t[i] = (double)tz[i].trim_now_c;
    bool met_all = true;
    for (int i = 0; i < c->n; i++) {
        if (!c->drive[i]) continue;
        const double now = t[i];
        double lo, hi;
        witness_trim_range(&tz[i], &lo, &hi);
        if (fire_met(c, i, now) && c->in->solve.zones[i].lb_only) continue; // decision 68 e2: a lower bound never lowers a trim
        if (fire_met(c, i, now)) { // ahead (or on track): a positive trim comes down by what is not needed
            if (now > 0.0) {
                for (double v = lo > 0.0 ? lo : 0.0; v < now - EPS; v += WITNESS_TRIM_RES_C) {
                    if (witness_trim_check(&tz[i], v) == WITNESS_TRIM_OK && fire_met(c, i, v)) { t[i] = v; break; }
                }
            }
            // WP2e C7: a driving set that is ahead whose own guard cone is forecast at or past the cap (F >= the guard limit at the
            // current schedule) gets a negative trim even when it does not cap a lengthening: the first value going
            // down in 0.5 C steps that brings the guard below the limit with the firing cone still at F >= 1; when none does,
            // the lowest value that keeps the firing cone at F >= 1 (never an increase of the guard).
            if (c->in->solve.zones[i].relay_driving) { // a driving zone always has a set, is zone_ok and so is a capping zone
                const double g = guard_f(c, i, t, c->rg);
                if (!isnan(g) && g >= c->glim) {
                    const double keep = t[i];
                    double lowest = keep;
                    bool found = false;
                    for (double v = keep - WITNESS_TRIM_RES_C; v >= lo - EPS; v -= WITNESS_TRIM_RES_C) {
                        if (witness_trim_check(&tz[i], v) != WITNESS_TRIM_OK || !fire_met(c, i, v)) break; // F falls with the trim
                        lowest = v;
                        t[i] = v;
                        const double gv = guard_f(c, i, t, c->rg);
                        t[i] = keep;
                        if (!isnan(gv) && gv < c->glim) { found = true; break; }
                    }
                    if (lowest < keep) t[i] = lowest;
                    (void)found;
                }
            }
            continue;
        }
        if (tz[i].ahead) continue; // decision 68 (M1): a zone flagged AHEAD at this look is never raised
        raised[i] = true;
        bool found = false;
        for (double v = now + WITNESS_TRIM_RES_C; v <= hi + EPS; v += WITNESS_TRIM_RES_C) {
            if (witness_trim_check(&tz[i], v) == WITNESS_TRIM_OK && fire_met(c, i, v)) { t[i] = v; found = true; break; }
        }
        if (!found) met_all = false;
    }
    // Guard caps: lower a non-raised relay-driving capping zone's trim until its guard cone is below the guard limit.
    double t0[WITNESS_TRIM_ZONES];
    for (int i = 0; i < c->n; i++) t0[i] = (double)tz[i].trim_now_c;
    for (int i = 0; i < c->n; i++) {
        if (!c->cap[i]) continue;
        if (guard_ok(c, i, t, c->rg, t0)) continue;
        if (raised[i] || !c->in->solve.zones[i].relay_driving) return false; // lowering a raised zone would undo its raise
        double lo, hi;
        witness_trim_range(&tz[i], &lo, &hi);
        bool found = false;
        for (double v = t[i] - WITNESS_TRIM_RES_C; v >= lo - EPS; v -= WITNESS_TRIM_RES_C) {
            const double keep = t[i];
            t[i] = v;
            if (witness_trim_check(&tz[i], v) == WITNESS_TRIM_OK && guard_ok(c, i, t, c->rg, t0)) {
                found = true;
                break;
            }
            t[i] = keep;
        }
        if (!found) return false;
    }
    // Neighbour guards again with the final trims (a negative trim does not cool a neighbour), and every driving
    // set must still reach F = 1 on its final trim (a guard lowering may have taken one away).
    for (int i = 0; i < c->n; i++) {
        if (c->cap[i] && !guard_ok(c, i, t, c->rg, t0)) return false;
        if (c->drive[i] && !tz[i].ahead && !fire_met(c, i, t[i])) return false;
    }
    return met_all;
}

// Lengthening post-adjust: the neighbour rise of the trims t (and the zones' own trims) on every capping zone's
// guard cone cuts the lengthening to the tightest cap (rounded down, never below the old hold, never above the
// earlier integer clamp).
static void apply_guard_cap(const ctx_t *c, const double *t, const witness_fc_in_t *fcs, const witness_zone_in_t *zs,
                            witness_hold_out_t *h)
{
    if (!h->ok || h->action != WITNESS_ACT_LENGTHEN || !h->changed) return;
    const int old = c->in->solve.dwell_min_old;
    double r_capn = INFINITY;
    for (int i = 0; i < c->n; i++) {
        if (!c->cap[i]) continue;
        witness_fc_in_t f = fcs[i];
        f.stalled_peak = false; // WP2e C5: guard paths never use the stalled temperature
        f.trim_final_c = (float)(t[i] + nb_for(c, i, t));
        const double r = witness_hold_min_to_f(c->in->solve.guard_cone, zs[i].f_guard, zs[i].s_guard, witness_zone_cap_dt(zs, c->n, i), &f, c->glim);
        if (isnan(r)) { h->ok = false; return; }
        if (r < r_capn) r_capn = r;
    }
    if (!(r_capn < (double)h->new_dwell_min - h->elapsed_min)) return; // compare with the INTEGER hold
    const double rr = r_capn > h->r_now ? r_capn : h->r_now;
    if (rr < h->r) h->r = rr;
    int n = (int)floor(h->elapsed_min + rr + 1e-9);
    if (n > h->new_dwell_min) n = h->new_dwell_min;
    if (n < old) n = old;
    h->new_dwell_min = n;
    h->added_min = n - old;
    h->changed = h->added_min >= WITNESS_DEADBAND_MIN;
    if (!h->changed) { h->new_dwell_min = old; h->added_min = 0; h->action = WITNESS_ACT_NONE; }
    h->limited_by = WITNESS_LIM_GUARD_CAP;
}

// Every capping zone's guard cone on the final integer hold (guard cap obeyed on trims t).
static bool guards_hold(const ctx_t *c, const double *t, const double *t0, const witness_hold_out_t *h)
{
    const int nf = h->changed ? h->new_dwell_min : c->in->solve.dwell_min_old;
    double rem = (double)nf - h->elapsed_min;
    if (!(rem > 0.0)) rem = 0.0; // WP2e H1: a hold at or past its end still has its guard cones checked (trims in place, the cooling)
    for (int i = 0; i < c->n; i++)
        if (c->cap[i] && !guard_ok(c, i, t, rem, t0)) return false;
    return true;
}

static void count_drivers(ctx_t *c)
{
    const witness_solve_in_t *s = &c->in->solve;
    c->any_pinned = false;
    for (int i = 0; i < c->n; i++)
        if (s->zones[i].has_set && s->zones[i].zone_ok && s->zones[i].pinned) c->any_pinned = true;
    for (int i = 0; i < c->n; i++) {
        const witness_zone_in_t *z = &s->zones[i];
        c->drive[i] = z->has_set && z->observed && z->zone_ok && (!c->any_pinned || z->pinned);
        c->cap[i] = z->zone_ok && (z->relay_driving || z->has_set);
    }
}

// The 4.8 recommendation over the valid plans (meeting_only: only those that also meet every driving set).
static witness_plan_kind_t recommend(const witness_trim_out_t *o, bool other_down, bool meeting_only)
{
    const bool vh = o->hold.valid && (!meeting_only || o->hold.meets);
    const bool vt = o->trim.valid && (!meeting_only || o->trim.meets);
    const bool vth = o->trim_hold.valid && (!meeting_only || o->trim_hold.meets);
    const bool trim_possible = vt || vth;
    if (vt && other_down) return WITNESS_PLAN_TRIM;
    if ((o->dt_spread_c < (double)WITNESS_RECOMMEND_SPREAD_C || !trim_possible) && vh) return WITNESS_PLAN_HOLD;
    if (vth) return WITNESS_PLAN_TRIM_HOLD;
    if (vh) return WITNESS_PLAN_HOLD;
    if (vt) return WITNESS_PLAN_TRIM;
    return WITNESS_PLAN_NONE;
}

void witness_trim_solve(const witness_trim_in_t *in, witness_trim_out_t *out)
{
    memset(out, 0, sizeof(*out));
    out->recommended = WITNESS_PLAN_NONE;
    if (!in || !in->trim_zone || !in->solve.zones || in->solve.n_zones <= 0 || in->solve.n_zones > WITNESS_TRIM_ZONES ||
        !wt_finite(in->cross_zone_max_delta_c))
        return;
    ctx_t c;
    memset(&c, 0, sizeof(c));
    c.in = in;
    c.n = in->solve.n_zones;
    for (int i = 0; i < c.n; i++) {
        const witness_trim_zone_t *q = &in->trim_zone[i];
        if (!in->solve.zones[i].fc || !wt_finite(q->trim_now_c) || !wt_finite(q->trim_applied_c) || !wt_finite(q->mean_c)) return;
    }

    witness_solve_in_t s = in->solve;
    s.shorten_trim_first = false;
    witness_hold_out_t base;
    witness_hold_solve(&s, &base);
    if (!base.ok) return;
    out->ok = true;
    count_drivers(&c);
    c.rn = base.r_now;
    c.rg = base.r_now;
    c.glim = WITNESS_F_DOWN; // unused without a capping zone
    for (int i = 0; i < c.n; i++)
        if (in->solve.zones[i].zone_ok && (in->solve.zones[i].relay_driving || in->solve.zones[i].has_set)) {
            c.glim = witness_guard_limit_f(in->solve.fire_cone, in->solve.guard_cone);
            if (isnan(c.glim)) { out->ok = false; return; }
            break;
        }

    // Driving sets' offset spread and trim-before-shorten.
    double dmin = 0.0, dmax = 0.0;
    int nd = 0;
    for (int i = 0; i < c.n; i++) {
        if (!c.drive[i]) continue;
        const double d = in->solve.zones[i].dt_in_use;
        if (nd == 0 || d < dmin) dmin = d;
        if (nd == 0 || d > dmax) dmax = d;
        nd++;
        const witness_zone_in_t *z = &in->solve.zones[i];
        witness_fc_in_t fcz = *z->fc;
        fcz.stalled_peak = z->stalled;
        const double r = witness_hold_min_to_f(s.fire_cone, z->f_fire, z->s_fire, z->dt_in_use, &fcz, WITNESS_F_DOWN);
        if (r < base.r_now && in->trim_zone[i].trim_now_c > 0.0f) out->shorten_trim_first = true;
    }
    out->dt_spread_c = nd ? dmax - dmin : 0.0;
    // M1: no observed driver (decision 56 learned-offset driver only): trims rebalance zones from observed cones and
    // there is nothing to rebalance from before a look, so Trim and Trim + hold are invalid; Hold carries the learned need.
    const bool learned_only = nd == 0;

    // Hold plan.
    plan_clear(&out->hold, &c);
    s.shorten_trim_first = out->shorten_trim_first;
    witness_hold_solve(&s, &out->hold.hold);
    double t0[WITNESS_TRIM_ZONES];
    for (int i = 0; i < c.n; i++) t0[i] = (double)in->trim_zone[i].trim_now_c;
    {   // the rise of the trims already in place on each guard cone
        witness_fc_in_t fcs0[WITNESS_TRIM_ZONES];
        for (int i = 0; i < c.n; i++) fcs0[i] = *in->solve.zones[i].fc;
        apply_guard_cap(&c, t0, fcs0, in->solve.zones, &out->hold.hold);
    }
    // WP2e B1 (4.4): a capped or deadband Hold is a valid plan (it never cuts the scheduled hold); `meets` only says
    // it reaches F = 1 on every driving set (else the preview notes "cones may still be under-fired").
    out->hold.meets = hold_meets(&c, &out->hold.hold);
    out->hold.valid = out->hold.hold.ok && out->hold.hold.note != WITNESS_NOTE_NO_DRIVER &&
                      guards_hold(&c, t0, t0, &out->hold.hold);
    bool behind[WITNESS_TRIM_ZONES] = {false};
    for (int i = 0; i < c.n; i++)
        if (c.drive[i] && !fire_met(&c, i, t0[i])) { behind[i] = true; }

    // Trim plan (hold unchanged).
    plan_clear(&out->trim, &c);
    out->trim.hold = base;
    out->trim.hold.changed = false;
    out->trim.hold.action = WITNESS_ACT_NONE;
    out->trim.hold.new_dwell_min = in->solve.dwell_min_old;
    out->trim.hold.added_min = 0;
    out->trim.hold.limited_by = WITNESS_LIM_NONE;
    out->trim.hold.r = base.r_now;
    {   // Reading 57 (decision 49 "whatever r_need is"): the withdrawal ceiling applies under a Trim plan too. The trims are
        // sized for the hold that will exist (c.rn = the cut hold), so `meets` is judged at the cut hold; the guard
        // checks stay on the current schedule (c.rg).
        const int w = witness_withdraw_ceiling(&in->solve, base.elapsed_min, base.r_now, base.r_cap);
        if (w >= 0 && base.note != WITNESS_NOTE_NO_DRIVER && !base.nothing_to_correct && !learned_only) {
            const int old = in->solve.dwell_min_old;
            int n = imax_i(w, imax_i(old - WITNESS_CORR_MAX_MIN, (int)ceil(base.elapsed_min)));
            if (n < old && old - n >= WITNESS_DEADBAND_MIN) {
                out->trim.hold.changed = true;
                out->trim.hold.action = WITNESS_ACT_SHORTEN;
                out->trim.hold.new_dwell_min = n;
                out->trim.hold.limited_by = WITNESS_LIM_GUARD_CAP;
                out->trim.hold.r = (double)n - base.elapsed_min;
                c.rn = out->trim.hold.r;
            }
        }
    }
    if (base.note != WITNESS_NOTE_NO_DRIVER && !base.nothing_to_correct && !learned_only && build_trims(&c, out->trim.new_trim_c)) {
        out->trim.trims_changed = changed_trims(&c, out->trim.new_trim_c);
        out->trim.valid = out->trim.trims_changed &&
                          witness_trim_spread_ok(in->trim_zone, out->trim.new_trim_c, c.n, in->cross_zone_max_delta_c);
        out->trim.meets = out->trim.valid; // build_trims returns true only when every driving set reaches F = 1 (at c.rn, the cut hold)
    }
    c.rn = base.r_now;

    // Trim + hold plan: trims at their bounds, then the hold rule for the rest.
    plan_clear(&out->trim_hold, &c);
    out->trim_hold.hold = base;
    if (base.note != WITNESS_NOTE_NO_DRIVER && !base.nothing_to_correct && !learned_only) {
        double t[WITNESS_TRIM_ZONES];
        // Raise-bound trims need not meet the set on their own: the hold finishes the job.
        bool ok_t = true;
        {
            const witness_trim_zone_t *tz = in->trim_zone;
            for (int i = 0; i < c.n; i++) t[i] = t0[i];
            for (int i = 0; i < c.n; i++) {
                if (!c.drive[i] || !behind[i]) continue;
                if (tz[i].ahead) continue; // decision 68 (M1): never raised
                if (!raise_allowed(&c, i)) continue; // decision 68 odd-by-flag: an unflagged behind zone is not raised
                double lo, hi;
                witness_trim_range(&tz[i], &lo, &hi);
                t[i] = hi;
            }
            {   // decision 68 relief: a latched-behind zone is raised: every other capping relay zone goes down to at least -10 C (never a raise)
                bool any_odd = false;
                for (int i = 0; i < c.n; i++)
                    if (t[i] > t0[i] && tz[i].odd) any_odd = true;
                for (int i = 0; i < c.n && any_odd; i++) {
                    if (t[i] > t0[i] || !c.cap[i] || !in->solve.zones[i].relay_driving || !in->solve.zones[i].has_set || in->solve.zones[i].lb_only || tz[i].odd) continue;
                    double lo, hi;
                    witness_trim_range(&tz[i], &lo, &hi);
                    t[i] = lo < -(double)WITNESS_TRIM_RELIEF_C ? -(double)WITNESS_TRIM_RELIEF_C : lo;
                    if (t[i] > t0[i]) t[i] = t0[i];
                }
            }
            // Capping relay zone that limits the hold: its trim at the lowest bound.
            if (isfinite(base.r_cap) && base.r_cap < base.r_need && base.r_cap_zone >= 0) {
                for (int i = 0; i < c.n; i++) {
                    if (in->solve.zones[i].zone != base.r_cap_zone || behind[i] || !in->solve.zones[i].relay_driving || in->solve.zones[i].lb_only) continue;
                    double lo, hi;
                    witness_trim_range(&tz[i], &lo, &hi);
                    t[i] = lo;
                }
            }
            // Spread: shrink the changes towards the current trims until inside the bound.
            for (int it = 0; it < 100 && !witness_trim_spread_ok(tz, t, c.n, in->cross_zone_max_delta_c); it++) {
                int worst = -1;
                double wv = 0.0;
                for (int i = 0; i < c.n; i++) {
                    const double d = fabs(t[i] - t0[i]);
                    if (d > wv) { wv = d; worst = i; }
                }
                if (worst < 0) { ok_t = false; break; }
                t[worst] += t[worst] > t0[worst] ? -WITNESS_TRIM_RES_C : WITNESS_TRIM_RES_C;
            }
            if (ok_t && !witness_trim_spread_ok(tz, t, c.n, in->cross_zone_max_delta_c)) ok_t = false;
        }
        if (ok_t) {
            memcpy(out->trim_hold.new_trim_c, t, sizeof(double) * (size_t)c.n);
            out->trim_hold.trims_changed = changed_trims(&c, t);
            // Hold rule with the trims in the zones' forecasts (own trim only; the neighbour rise enters the guard
            // cap in apply_guard_cap and the final guard check).
            witness_fc_in_t fcs[WITNESS_TRIM_ZONES];
            witness_zone_in_t zs[WITNESS_TRIM_ZONES];
            for (int i = 0; i < c.n; i++) {
                fcs[i] = *in->solve.zones[i].fc;
                fcs[i].trim_final_c = (float)t[i];
                zs[i] = in->solve.zones[i];
                zs[i].fc = &fcs[i];
            }
            witness_solve_in_t s2 = in->solve;
            s2.zones = zs;
            s2.shorten_trim_first = out->shorten_trim_first;
            witness_hold_solve(&s2, &out->trim_hold.hold);
            witness_hold_out_t *h = &out->trim_hold.hold;
            apply_guard_cap(&c, t, fcs, zs, h);
            out->trim_hold.meets = hold_meets(&c, h);
            out->trim_hold.valid = out->trim_hold.trims_changed && h->ok && guards_hold(&c, t, t0, h); // WP2e B1
            for (int i = 0; i < c.n; i++) // defence in depth: every zone's trim (stored ones too) must itself pass
                if (witness_trim_check(&in->trim_zone[i], t[i]) != WITNESS_TRIM_OK) out->trim_hold.valid = false;
        }
    }

    // Recommendation (4.8).
    bool other_down = false;
    for (int i = 0; i < c.n && !other_down; i++) {
        if (!c.drive[i] || behind[i]) continue; // another observed set already down on the current schedule
        if (fire_met(&c, i, t0[i])) other_down = true;
    }
    if (!other_down && isfinite(base.r_cap) && base.r_cap < base.r_need && base.r_cap_zone >= 0) {
        for (int i = 0; i < c.n; i++)
            if (in->solve.zones[i].zone == base.r_cap_zone && !behind[i]) other_down = true;
    }
    // WP2e B1: a plan that meets every driving set beats one that does not; the 4.8 order applies within the
    // meeting plans, and over all valid plans when none meets.
    out->recommended = recommend(out, other_down, true);
    if (out->recommended == WITNESS_PLAN_NONE) out->recommended = recommend(out, other_down, false);
    // Reading 58: every driving set is ahead (r_need < r_now, so the Hold plan shortens) and the shortening is valid: recommend Hold.
    if (out->hold.valid && out->hold.hold.changed && out->hold.hold.action == WITNESS_ACT_SHORTEN && base.r_need < base.r_now) {
        bool all_ahead = true;
        int nd2 = 0;
        for (int i = 0; i < c.n; i++) {
            if (!c.drive[i]) continue;
            nd2++;
            if (behind[i]) all_ahead = false;
        }
        if (all_ahead && nd2 > 0) out->recommended = WITNESS_PLAN_HOLD;
    }
}

// ---- diff check ----

bool witness_trim_diff_ok(const witness_trim_zone_t *tz, const float *old_t, const float *new_t, int n, int old_seg,
                          int new_seg, int witness_seg, double cross_zone_max_delta_c)
{
    if (!tz || !old_t || !new_t || n <= 0 || n > WITNESS_TRIM_ZONES || witness_seg < 0 || witness_seg > 254) return false;
    bool changed = false, new_nonzero = false;
    for (int i = 0; i < n; i++) {
        if (!wt_finite(old_t[i]) || !wt_finite(new_t[i])) return false;
        if (new_t[i] != old_t[i]) changed = true;
        if (new_t[i] != 0.0f) new_nonzero = true;
    }
    if (new_nonzero ? new_seg != witness_seg : (new_seg != witness_seg && new_seg != 0xFF)) return false; // peak segment only
    if (!changed && new_seg != old_seg) return false; // trim_seg moves only with a trim change
    for (int i = 0; i < n; i++) {
        witness_trim_zone_t z = tz[i];
        z.trim_now_c = old_t[i];
        if (witness_trim_check(&z, (double)new_t[i]) != WITNESS_TRIM_OK) return false;
    }
    if (!changed) return true; // a Hold-only change is not refused for a spread the trims already have
    double nt[WITNESS_TRIM_ZONES];
    for (int i = 0; i < n; i++) nt[i] = (double)new_t[i];
    return witness_trim_spread_ok(tz, nt, n, cross_zone_max_delta_c);
}

bool witness_candidate_diff_trims_ok(const profile_t *working, const profile_t *cand, int witness_seg,
                                     double elapsed_min, const witness_trim_zone_t *tz, const float *old_t,
                                     const float *new_t, int n, int old_seg, int new_seg,
                                     double cross_zone_max_delta_c)
{
    return witness_candidate_diff_ok(working, cand, witness_seg, elapsed_min) &&
           witness_trim_diff_ok(tz, old_t, new_t, n, old_seg, new_seg, witness_seg, cross_zone_max_delta_c);
}
