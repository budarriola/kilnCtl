#include "witness_cone.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cone_table.h"
#include "heatwork_estimator.h"
#include "witness_tc.h"

witness_state_t witness_state_from_f(double f)
{
    if (!(f >= WITNESS_F_STARTING)) return WITNESS_UPRIGHT; // also NaN
    if (f < WITNESS_F_HALF) return WITNESS_STARTING;
    if (f < WITNESS_F_DOWN) return WITNESS_HALF;
    return WITNESS_DOWN;
}

static int bend_in(double f, double lo, double hi)
{
    double b = 1000.0 * (f - lo) / (hi - lo);
    if (b < 0.0) b = 0.0;
    if (b > 1000.0) b = 1000.0;
    return (int)(b + 0.5);
}

int witness_bend_from_f(double f)
{
    switch (witness_state_from_f(f)) {
    case WITNESS_STARTING: return bend_in(f, WITNESS_F_STARTING, WITNESS_F_HALF);
    case WITNESS_HALF: return bend_in(f, WITNESS_F_HALF, WITNESS_F_DOWN);
    case WITNESS_DOWN: {
        double b = 1000.0 * (f - 1.0);
        if (!(b < 1000.0)) b = 1000.0; // also +Inf
        return (int)(b + 0.5);
    }
    default: return 0;
    }
}

static bool effective_te(double f, double s, double e, double *te)
{
    if (!(f > 0.0) || !(s > 0.0) || !(e > 0.0) || !isfinite(f) || !isfinite(s) || !isfinite(e)) return false;
    *te = sqrt(e * f / (HEATWORK_R_J_MOL_K * s));
    return isfinite(*te) && *te > 0.0;
}

double witness_f_at_offset(double f, double s, double e_j_mol, double dt_c)
{
    double te;
    if (!effective_te(f, s, e_j_mol, &te) || !isfinite(dt_c) || !(dt_c < te)) return 0.0;
    return f * exp(-(e_j_mol / HEATWORK_R_J_MOL_K) * (1.0 / (te - dt_c) - 1.0 / te));
}

double witness_offset_for_f(double f, double s, double e_j_mol, double f_th)
{
    double te;
    if (!effective_te(f, s, e_j_mol, &te) || !(f_th > 0.0) || !isfinite(f_th)) return NAN;
    const double d = 1.0 / te - (HEATWORK_R_J_MOL_K / e_j_mol) * log(f_th / f);
    if (!(d > 0.0)) return NAN;
    return te - 1.0 / d;
}

void witness_set_states(const double f[WITNESS_SET_CONES], witness_state_t state_out[WITNESS_SET_CONES],
                        int bend_out[WITNESS_SET_CONES])
{
    double prev = 0.0;
    for (int i = 0; i < WITNESS_SET_CONES; i++) {
        double e = (f && f[i] > 0.0) ? f[i] : 0.0;
        if (i > 0 && e > prev) e = prev;
        prev = e;
        if (state_out) state_out[i] = witness_state_from_f(e);
        if (bend_out) bend_out[i] = witness_bend_from_f(e);
    }
}

bool witness_reading_is_hot_start(float first_reading_c)
{
    return isfinite(first_reading_c) && first_reading_c > WITNESS_HOT_START_C;
}

bool witness_firing_cone_valid(int idx)
{
    int lo = -1, hi = -1;
    for (int i = 0; i < cone_table_count(); i++) {
        const char *l = cone_table_get(i)->cone_label;
        if (strcmp(l, WITNESS_FIRING_CONE_MIN_LABEL) == 0) lo = i;
        if (strcmp(l, WITNESS_FIRING_CONE_MAX_LABEL) == 0) hi = i;
    }
    if (idx >= 0 && idx < cone_table_count() && strstr(cone_table_get(idx)->cone_label, "HALF")) return false; // decision 45
    return lo >= 0 && hi >= lo && idx >= lo && idx <= hi;
}

// ---- forecast (plan sec 4.4) ----

#define WFC_MAX_STEP_C 2.0        // a ramp step covers at most this much temperature ...
#define WFC_MAX_STEP_MIN 1.0      // ... and at most this long (60 s) ...
#define WFC_MAX_STEPS_PER_SEG 2000 // ... unless that needs more steps than this: then coarser, never fails
#define WFC_FAST_DEFAULT_C_HR 60.0 // rising rate-0 segment with no caller-supplied achievable rate

// One walk over the schedule for one cone: F accumulates, time elapses, and (time mode, target > 0) the
// first crossing of `target` is recorded.
typedef struct {
    int cone;
    double dt_c;
    double f;
    double elapsed_min;
    double target; // > 0: record the time F first reaches it
    bool hit;
    double hit_min;
    long steps;
    bool count_only; // count steps, skip the exponentials
    float ln_a, e_over_r;
} wk_t;

static void wk_init(wk_t *w, int cone, double f0, double dt_c)
{
    memset(w, 0, sizeof(*w));
    w->cone = cone;
    w->dt_c = dt_c;
    w->f = f0;
    w->ln_a = (float)HEATWORK_KINETICS[cone].ln_a_per_hr;
    w->e_over_r = (float)(HEATWORK_KINETICS[cone].e_j_mol / HEATWORK_R_J_MOL_K);
}

// F per hour at the (TC) temperature temp_c shifted down by dT; 0 under the estimator's floor.
// Float inside the exponential (precision test: 0.5 % against 1 s re-integration); doubles accumulate.
static double wk_rate_h(const wk_t *w, double temp_c)
{
    const double t = temp_c - w->dt_c;
    if (t < (double)HEATWORK_MIN_TEMP_C) return 0.0;
    return (double)expf(w->ln_a - w->e_over_r / (float)(t + HEATWORK_C_TO_K));
}

// Adds `add` over `minutes`, noting a crossing (linear inside the step).
static void wk_add(wk_t *w, double add, double minutes)
{
    if (w->target > 0.0 && !w->hit && w->f + add >= w->target) {
        w->hit = true;
        w->hit_min = w->elapsed_min + (add > 0.0 ? minutes * (w->target - w->f) / add : 0.0);
    }
    w->f += add;
    w->elapsed_min += minutes;
}

static void wk_hold(wk_t *w, double temp_c, double minutes)
{
    if (!(minutes > 0.0)) return;
    w->steps++;
    wk_add(w, w->count_only ? 0.0 : wk_rate_h(w, temp_c) * minutes / 60.0, minutes);
}

// Moves *t towards `to` at rate_c_hr (rate <= 0: a jump, zero time), for at most max_min minutes
// (< 0: to the end). Stepped by temperature (<= 2 C and <= 60 s), at most WFC_MAX_STEPS_PER_SEG steps.
static void wk_move(wk_t *w, double *t, double to, double rate_c_hr, double max_min)
{
    if (!(rate_c_hr > 0.0)) {
        *t = to;
        return;
    }
    const double per_min = rate_c_hr / 60.0;
    double span = fabs(to - *t);
    double total = span / per_min;
    if (max_min >= 0.0 && max_min < total) {
        total = max_min;
        span = total * per_min;
    }
    if (!(total > 0.0)) return;
    const double dir = to >= *t ? 1.0 : -1.0;
    double n = ceil(span / WFC_MAX_STEP_C);
    const double n_t = ceil(total / WFC_MAX_STEP_MIN);
    if (n_t > n) n = n_t;
    if (n > WFC_MAX_STEPS_PER_SEG) n = WFC_MAX_STEPS_PER_SEG;
    if (n < 1.0) n = 1.0;
    const double m = total / n, d = span / n;
    for (long i = 0; i < (long)n; i++) {
        w->steps++;
        wk_add(w, w->count_only ? 0.0 : wk_rate_h(w, *t + dir * d * (i + 0.5)) * m / 60.0, m);
    }
    *t += dir * span;
}

// Rising rate 0 = no ramp-rate limit: climbs at fast_c_hr. Falling rate 0 = free cool: zero time.
static void wk_ramp_to(wk_t *w, double *t, double to, double seg_rate, double fast_c_hr)
{
    double rate = seg_rate;
    if (!(rate > 0.0) && to > *t) rate = fast_c_hr;
    wk_move(w, t, to, rate, -1.0);
}

static double fast_rate(const witness_fc_in_t *in)
{
    return (isfinite(in->fast_rate_c_hr) && in->fast_rate_c_hr > 0.0f) ? (double)in->fast_rate_c_hr : WFC_FAST_DEFAULT_C_HR;
}

static bool fc_in_ok(const witness_fc_in_t *in)
{
    if (!in || in->n < 0 || (in->n > 0 && !in->seg) || !isfinite(in->start_c) || !isfinite(in->peak_hold_min) ||
        !isfinite(in->trim_now_c) || !isfinite(in->trim_final_c) || !isfinite(in->trim_slew_c_hr))
        return false;
    if (in->peak_idx < -1 || in->peak_idx >= in->n) return false;
    if (in->dwelling_peak && in->peak_idx != 0) return false;
    for (int i = 0; i < in->n; i++)
        if (!isfinite(in->seg[i].target_c) || !isfinite(in->seg[i].rate_c_hr) || !isfinite(in->seg[i].hold_min)) return false;
    return true;
}

// Minutes of the peak hold the trim slew takes (the dwell timer runs during it, sec 4.8).
static double slew_minutes(double tn, double tf, double slew_c_hr)
{
    return slew_c_hr > 0.0 ? fabs(tf - tn) / slew_c_hr * 60.0 : 0.0;
}

// dwell_dt_scale (WITNESS_GUARD_LAG_DECAY for the guard cap, else 1): from the peak dwell on (the trim slew and the hold, not
// the ramp to the peak) a positive offset is scaled by it, for good: any segment after the peak is also forecast at the scaled offset (more guard F, so only ever toward under-fire).
static void walk(wk_t *w, const witness_fc_in_t *in, double dwell_dt_scale)
{
    double t = in->start_c;
    const double fast = fast_rate(in);
    for (int i = 0; i < in->n; i++) {
        const witness_seg_t *sg = &in->seg[i];
        if (i != in->peak_idx) {
            wk_ramp_to(w, &t, sg->target_c, sg->rate_c_hr, fast);
            wk_hold(w, t, sg->hold_min);
            continue;
        }
        double tn = in->trim_now_c;
        const double tf = in->trim_final_c;
        const double slew = in->odd_traj ? (double)witness_tc_odd_slew_c_hr(in->trim_slew_c_hr) : (double)in->trim_slew_c_hr;
        double goal = (double)sg->target_c + tf;
        if (in->dwelling_peak) {
            // Holding already: a stalled zone holds at what it actually reaches (sec 4.4); the slew starts at
            // goal - (tf - tn), any other gap to the zone temperature is a jump.
            const double reach = (double)in->start_c + (tf - tn);
            if (in->stalled_peak && reach < goal) goal = reach;
            t = goal - (tf - tn);
        } else if (in->odd_traj && slew > 0.0 && tf > 0.0 && tf > tn && sg->rate_c_hr > 0.0f && (double)sg->target_c > t) {
            // Decision 69 (MED-2a): the odd zone's trim grows during the ramp (and the wait to arrive), so the own setpoint climbs at the ramp rate plus
            // the slew: the rise to the peak is d, takes d / rate hours, in which the trim gains up to slew * that, bounded by the goal.
            const double d = (double)sg->target_c - t;
            double gain = slew * (d / (double)sg->rate_c_hr);
            if (gain > tf - tn) gain = tf - tn;
            wk_ramp_to(w, &t, (double)sg->target_c + tn + gain, (float)((double)sg->rate_c_hr * (d + gain) / d), fast);
            tn += gain;
            goal = (double)sg->target_c + tf;
        } else {
            wk_ramp_to(w, &t, (double)sg->target_c + tn, sg->rate_c_hr, fast);
        }
        double hold = in->peak_hold_min > 0.0f ? (double)in->peak_hold_min : 0.0;
        if (dwell_dt_scale != 1.0 && w->dt_c > 0.0) w->dt_c *= dwell_dt_scale;
        if (slew > 0.0) {
            double sm = slew_minutes(tn, tf, slew);
            if (sm > hold) sm = hold;
            wk_move(w, &t, goal, (float)slew, sm);
            hold -= sm;
            if (hold > 0.0) t = goal; // slew finished (sm == slew time) or no slew
        } else {
            t = goal; // steps in at once
        }
        wk_hold(w, t, hold);
    }
}

static double start_f(double f_now, double s_now, double dt_c, int cone)
{
    if (!(f_now > 0.0)) return 0.0;
    if (dt_c == 0.0) return f_now;
    if (!(s_now > 0.0)) return NAN; // no sensitivity: F at an offset is unknown
    const double f = witness_f_at_offset(f_now, s_now, HEATWORK_KINETICS[cone].e_j_mol, dt_c);
    return f;
}

int witness_peak_index(const witness_seg_t *seg, int n)
{
    int best = -1;
    for (int i = 0; seg && i < n; i++)
        if (best < 0 || seg[i].target_c >= seg[best].target_c) best = i;
    return best;
}

static double forecast_ex(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in, double dwell_dt_scale)
{
    if (cone < 0 || cone >= HEATWORK_KINETICS_COUNT || !isfinite(dt_c) || !isfinite(f_now) || !isfinite(s_now) || !fc_in_ok(in))
        return NAN;
    const double f0 = start_f(f_now, s_now, dt_c, cone);
    if (isnan(f0)) return NAN;
    wk_t w;
    wk_init(&w, cone, f0, dt_c);
    walk(&w, in, dwell_dt_scale);
    return w.f;
}

double witness_forecast_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in)
{
    return forecast_ex(cone, f_now, s_now, dt_c, in, 1.0);
}

double witness_time_to_f_s(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in, double f_target)
{
    if (cone < 0 || cone >= HEATWORK_KINETICS_COUNT || !isfinite(dt_c) || !isfinite(f_now) || !isfinite(s_now) ||
        !(f_target > 0.0) || !isfinite(f_target) || !fc_in_ok(in))
        return NAN;
    const double f0 = start_f(f_now, s_now, dt_c, cone);
    if (isnan(f0)) return NAN;
    if (f0 >= f_target) return 0.0;
    wk_t w;
    wk_init(&w, cone, f0, dt_c);
    w.target = f_target;
    walk(&w, in, 1.0);
    return w.hit ? w.hit_min * 60.0 : -1.0;
}

double witness_half_in(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in)
{
    return witness_time_to_f_s(cone, f_now, s_now, dt_c, in, WITNESS_F_HALF);
}

double witness_down_in(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in)
{
    return witness_time_to_f_s(cone, f_now, s_now, dt_c, in, WITNESS_F_DOWN);
}

long witness_forecast_step_count(const witness_fc_in_t *in)
{
    if (!fc_in_ok(in)) return -1;
    wk_t w;
    wk_init(&w, 0, 0.0, 0.0);
    w.count_only = true;
    walk(&w, in, 1.0);
    return w.steps;
}

static double hold_min_ex(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in, double f_target,
                          double dwell_dt_scale)
{
    if (!(f_target > 0.0) || !isfinite(f_target) || !fc_in_ok(in)) return NAN;
    witness_fc_in_t w = *in;
    w.peak_hold_min = 0.0f;
    const double a = forecast_ex(cone, f_now, s_now, dt_c, &w, dwell_dt_scale);
    if (!isfinite(a)) return NAN;
    if (a >= f_target) return 0.0;
    // F is not linear in the hold while the trim slews (the dwell timer runs during it): bisect there,
    // then the hold at the goal is linear.
    // Any span >= the true slew span gives the same answer (F is linear in the hold after it): the odd zone's slew starts from a trim already grown in the
    // ramp, so its true span is at most this one.
    const double sm = slew_minutes((double)in->trim_now_c, (double)in->trim_final_c,
                                   in->odd_traj ? (double)witness_tc_odd_slew_c_hr(in->trim_slew_c_hr) : (double)in->trim_slew_c_hr);
    double base = a, h0 = 0.0;
    if (sm > 0.0) {
        w.peak_hold_min = (float)sm;
        const double b = forecast_ex(cone, f_now, s_now, dt_c, &w, dwell_dt_scale);
        if (f_target <= b) {
            double lo = 0.0, hi = sm;
            for (int i = 0; i < 26; i++) { // 2^-26 of the slew span, below float resolution of the hold
                const double mid = 0.5 * (lo + hi);
                w.peak_hold_min = (float)mid;
                if (forecast_ex(cone, f_now, s_now, dt_c, &w, dwell_dt_scale) < f_target) lo = mid; else hi = mid;
            }
            return 0.5 * (lo + hi);
        }
        base = b;
        h0 = sm;
    }
    w.peak_hold_min = (float)(h0 + 1.0);
    const double c = forecast_ex(cone, f_now, s_now, dt_c, &w, dwell_dt_scale);
    if (!isfinite(c)) return NAN;
    if (!(c > base)) return INFINITY;
    return h0 + (f_target - base) / (c - base);
}

double witness_hold_min_to_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                             double f_target)
{
    return hold_min_ex(cone, f_now, s_now, dt_c, in, f_target, 1.0);
}

double witness_hold_min_to_f_decayed(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                                     double f_target, double dwell_dt_scale)
{
    return hold_min_ex(cone, f_now, s_now, dt_c, in, f_target, dwell_dt_scale);
}

// ---- cone set (sec 3.4) ----

static bool is_half_cone(int idx)
{
    const char *l = cone_table_get(idx)->cone_label;
    return strcmp(l, "05HALF") == 0 || strcmp(l, "5HALF") == 0;
}

int witness_neighbour_cone(int idx, int dir)
{
    if (idx < 0 || idx >= cone_table_count() || (dir != -1 && dir != 1)) return -1;
    int g = idx + dir;
    while (g >= 0 && g < cone_table_count() && is_half_cone(g)) g += dir;
    return g >= 0 && g < cone_table_count() ? g : -1;
}

static bool closer(double f, int best, double best_err)
{
    if (!(f > 0.0) || !isfinite(f)) return false;
    return best < 0 || fabs(log(f)) < best_err - 1e-12;
}

int witness_pick_closest(const double *f, int n)
{
    int best = -1;
    double best_err = 0.0;
    for (int i = 0; f && i < n; i++) {
        if (closer(f[i], best, best_err)) {
            best = i;
            best_err = fabs(log(f[i]));
        }
    }
    return best;
}

bool witness_cone_set_eligible(double f_guide, double f_firing, double f_guard)
{
    // ln 4 clause: the firing cone is within a factor of 4 of F = 1. Bracket clause: guide down, guard not.
    // For monotone fits the bracket follows from the firing cone being closest to 1; it backstops non-monotone ones.
    if (!(f_firing > 0.0) || !(fabs(log(f_firing)) <= log(WITNESS_CONE_SET_F_RATIO_MAX))) return false;
    return f_guide >= 1.0 && f_guard < 1.0;
}

bool witness_select_cone_set(const witness_seg_t *seg, int n, float fast_rate_c_hr, witness_cone_set_t *out)
{
    if (!out) return false;
    out->guide = out->firing = out->guard = -1;
    const int peak = witness_peak_index(seg, n);
    if (peak < 0 || cone_table_count() != HEATWORK_KINETICS_COUNT) return false;
    witness_fc_in_t in = {.seg = seg, .n = n, .start_c = 20.0f, .peak_idx = peak, .peak_hold_min = seg[peak].hold_min,
                          .fast_rate_c_hr = fast_rate_c_hr};
    if (!fc_in_ok(&in)) return false;
    int firing = -1;
    double best_err = 0.0, f_firing = 0.0;
    for (int c = 0; c < HEATWORK_KINETICS_COUNT; c++) {
        if (is_half_cone(c)) continue; // owner 2026-12-14 (decision 45): a half cone is never the firing cone
        const double f = witness_forecast_f(c, 0.0, 0.0, 0.0, &in);
        if (closer(f, firing, best_err)) {
            firing = c;
            best_err = fabs(log(f));
            f_firing = f;
        }
    }
    if (firing < 0 || !witness_firing_cone_valid(firing)) return false;
    // Beyond the chart the per-cone fits extrapolate wildly: eligible only when the set brackets F = 1
    // (guide down, guard not) and the firing cone is within a factor of 4 of it.
    const int guide = witness_neighbour_cone(firing, -1), guard = witness_neighbour_cone(firing, 1);
    if (guide < 0 || guard < 0) return false;
    if (!witness_cone_set_eligible(witness_forecast_f(guide, 0.0, 0.0, 0.0, &in), f_firing,
                                   witness_forecast_f(guard, 0.0, 0.0, 0.0, &in)))
        return false;
    out->firing = firing;
    out->guide = guide;
    out->guard = guard;
    return true;
}

double witness_guard_limit_from_f(double guard_f_chart)
{
    if (!isfinite(guard_f_chart)) return NAN;
    const double l = guard_f_chart + WITNESS_GUARD_MARGIN_F;
    return l < WITNESS_F_DOWN ? l : WITNESS_F_DOWN;
}

double witness_guard_limit_f(int firing, int guard)
{
    // Fixed 60 C/hr chart reference (the kinetics fits extrapolate outside 15-150 C/hr and the limit would exceed 1).
    // Walk the ramp from 20 C until the firing cone's F reaches 1 (the model chart point), then the guard cone's F there.
    witness_seg_t sg = {.target_c = 2000.0f, .rate_c_hr = 60.0f, .hold_min = 0.0f};
    witness_fc_in_t in = {.seg = &sg, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 0.0f};
    const double t_s = witness_time_to_f_s(firing, 0.0, 0.0, 0.0, &in, WITNESS_F_DOWN);
    if (!(t_s >= 0.0) || !isfinite(t_s)) return NAN;
    sg.target_c = (float)(20.0 + 60.0 * t_s / 3600.0);
    const double g = witness_forecast_f(guard, 0.0, 0.0, 0.0, &in);
    return witness_guard_limit_from_f(g);
}

// ---- inference (sec 4.3) ----

// dT at which the cone's F equals f_th. false when no finite offset gives it (f_th at or above the
// F reached at an infinitely hot offset, F*exp(E/(R*T_e))).
static bool dt_at_f(const witness_cone_fit_t *c, double f_th, double *dt)
{
    double te;
    const double e = HEATWORK_KINETICS[c->cone].e_j_mol;
    if (!effective_te(c->f, c->s, e, &te)) return false;
    if (!(f_th < c->f * exp(e / (HEATWORK_R_J_MOL_K * te)))) return false;
    *dt = witness_offset_for_f(c->f, c->s, e, f_th);
    return isfinite(*dt);
}

static const double K_STATE_LO[4] = {0.0, WITNESS_F_STARTING, WITNESS_F_HALF, WITNESS_F_DOWN};

// Decision 46/48 (owner 2026-12-14): the midpoint of a two-sided interval (the edge rule is gone). A half-open interval
// has no midpoint and keeps the least-correction rule: `keep` (d0 or L_z0) when inside it, else the finite end. Shared by
// the offset in use and the learning target.
static double interval_point(double lo, double hi, double keep)
{
    if (isfinite(lo) && isfinite(hi)) return 0.5 * (lo + hi);
    if (keep >= lo && keep <= hi) return keep;
    return isfinite(lo) ? lo : hi;
}

double witness_learn_target_interval(double lo, double hi, double l_z0)
{
    return interval_point(lo, hi, l_z0);
}

static void apply_point(witness_inference_t *out, double d0);

void witness_infer(const witness_cone_fit_t fit[WITNESS_SET_CONES], const witness_state_t states[WITNESS_SET_CONES],
                   double d0, double l_z0, witness_inference_t *out)
{
    if (!out) return;
    out->status = WITNESS_INF_BAD_INPUT;
    out->action = WITNESS_ACT_NONE;
    out->dt_lo = -INFINITY;
    out->dt_hi = INFINITY;
    out->dt_new = d0;
    out->learn_target = l_z0;
    out->look_again = false;
    out->dt_cap = d0;
    out->replaced_prev = false;
    if (!fit || !states || !isfinite(d0) || !isfinite(l_z0)) return;
    for (int i = 0; i < WITNESS_SET_CONES; i++)
        if (fit[i].cone < 0 || fit[i].cone >= HEATWORK_KINETICS_COUNT || (int)states[i] < 0 || (int)states[i] > WITNESS_DOWN)
            return;
    for (int i = 1; i < WITNESS_SET_CONES; i++) {
        if (states[i] > states[i - 1]) {
            out->status = WITNESS_INF_ORDER;
            return;
        }
    }
    double lo = -INFINITY, hi = INFINITY;
    bool empty = false;
    for (int i = 0; i < WITNESS_SET_CONES; i++) {
        double te_unused;
        if (!(fit[i].f >= 1e-6) || !effective_te(fit[i].f, fit[i].s, HEATWORK_KINETICS[fit[i].cone].e_j_mol, &te_unused))
            continue; // no constraint
        const double f_lo = K_STATE_LO[states[i]];
        double b;
        if (states[i] != WITNESS_DOWN) { // F below the next threshold: dT above the offset reaching it
            const double f_hi = K_STATE_LO[states[i] + 1];
            if (dt_at_f(&fit[i], f_hi, &b) && b > lo) lo = b;
        }
        if (states[i] != WITNESS_UPRIGHT) { // F at or above f_lo: dT at or below the offset reaching it
            if (dt_at_f(&fit[i], f_lo, &b)) {
                if (b < hi) hi = b;
            } else {
                empty = true; // F >= f_lo is unreachable at any offset
            }
        }
    }
    if (isfinite(lo)) lo -= WITNESS_OBS_WIDEN_C;
    if (isfinite(hi)) hi += WITNESS_OBS_WIDEN_C;
    out->dt_lo = lo;
    out->dt_hi = hi;
    if (empty || lo > hi + 1e-9) { // intervals exactly 3 C apart (touching once widened) meet
        out->status = WITNESS_INF_CONTRADICTION;
        return;
    }
    if (lo > hi) lo = hi = 0.5 * (lo + hi);
    out->dt_lo = lo;
    out->dt_hi = hi;
    // Learning target against the run-start offset.
    out->learn_target = witness_learn_target_interval(lo, hi, l_z0);
    out->status = WITNESS_INF_OK;
    if (states[0] == WITNESS_UPRIGHT && states[1] == WITNESS_UPRIGHT && states[2] == WITNESS_UPRIGHT) {
        if (lo > (double)WITNESS_DT_HARD_C) { // WP2g P1 (decision 50): wholly beyond the plausibility limit, refused before look-again
            out->status = WITNESS_INF_IMPLAUSIBLE;
            out->action = WITNESS_ACT_LENGTHEN;
            out->dt_new = lo;
            out->learn_target = NAN; // a refusal never learns
            return;
        }
        // C4: all Upright gives only a lower bound: look again nearer the top, no correction, no learning.
        out->look_again = true;
        out->action = WITNESS_ACT_NONE;
        out->dt_new = d0;
        out->learn_target = NAN; // M2: never learn from it (witness_learn_step treats a NaN D as no change); not recorded for the C6 intersection
        return;
    }
    apply_point(out, d0);
}

// Decision 46: the offset in use is the midpoint of the (intersected) interval, replacing the edge rule.
static void apply_point(witness_inference_t *out, double d0)
{
    out->dt_new = interval_point(out->dt_lo, out->dt_hi, d0);
    out->dt_cap = out->dt_new;
    if (isfinite(out->dt_lo) && out->dt_lo < out->dt_cap) out->dt_cap = out->dt_lo; // decision 52: cautious lower edge
    if (fabs(out->dt_new - d0) < 1e-9) {
        out->action = WITNESS_ACT_NONE;
        out->dt_new = d0;
    } else {
        out->action = out->dt_new > d0 ? WITNESS_ACT_LENGTHEN : WITNESS_ACT_SHORTEN;
    }
    if (!(fabs(out->dt_new) <= (double)WITNESS_DT_HARD_C)) out->status = WITNESS_INF_IMPLAUSIBLE;
}

void witness_infer_firing(const witness_cone_fit_t fit[WITNESS_SET_CONES], const witness_state_t states[WITNESS_SET_CONES],
                          const double *prev_lo, const double *prev_hi, int n_prev, double d0, double l_z0,
                          witness_inference_t *out)
{
    witness_infer(fit, states, d0, l_z0, out);
    if (!out || out->status != WITNESS_INF_OK || out->look_again || n_prev <= 0) return;
    if (!prev_lo || !prev_hi) {
        out->status = WITNESS_INF_BAD_INPUT;
        return;
    }
    double lo = out->dt_lo, hi = out->dt_hi;
    for (int i = 0; i < n_prev; i++) {
        if (isnan(prev_lo[i]) || isnan(prev_hi[i]) || prev_lo[i] > prev_hi[i]) {
            out->status = WITNESS_INF_BAD_INPUT;
            return;
        }
        if (prev_lo[i] > lo) lo = prev_lo[i];
        if (prev_hi[i] < hi) hi = prev_hi[i];
    }
    if (lo > hi + 1e-9) { // decision 55: the observations of one firing contradict each other: the latest look replaces the earlier ones
        out->replaced_prev = true; // out still holds this look's own interval, midpoint and learning target (witness_infer)
        return;
    }
    out->dt_lo = lo;
    out->dt_hi = hi;
    if (lo > hi) lo = hi = 0.5 * (lo + hi);
    out->dt_lo = lo;
    out->dt_hi = hi;
    out->learn_target = witness_learn_target_interval(lo, hi, l_z0);
    apply_point(out, d0);
}

// ---- WP2a: refusals (sec 4.2) ----

const char *witness_refusal_code(witness_refusal_t r)
{
    switch (r) {
    case WITNESS_REF_NOT_RUNNING: return "not_running";
    case WITNESS_REF_NO_SET: return "no_set";
    case WITNESS_REF_PEAK_CHANGED: return "peak_changed";
    case WITNESS_REF_PAST_PEAK: return "past_peak";
    case WITNESS_REF_ZONE_INVALID: return "zone_invalid";
    case WITNESS_REF_ORDER: return "order";
    case WITNESS_REF_CONTRADICTION: return "contradiction";
    case WITNESS_REF_BAD_INPUT: return "bad_input";
    case WITNESS_REF_IMPLAUSIBLE: return "implausible";
    case WITNESS_REF_TOO_EARLY: return "too_early";
    case WITNESS_REF_PINNED_UNOBSERVED: return "pinned_unobserved";
    default: return "";
    }
}

int witness_refusal_http(witness_refusal_t r)
{
    switch (r) {
    case WITNESS_REF_NONE: return 0;
    case WITNESS_REF_ORDER:
    case WITNESS_REF_BAD_INPUT:
    case WITNESS_REF_CONTRADICTION:
    case WITNESS_REF_IMPLAUSIBLE: return 400;
    default: return 409;
    }
}

witness_refusal_t witness_refusal_eval(const witness_ref_in_t *in)
{
    if (!in || (in->n_sets > 0 && !in->sets)) return WITNESS_REF_NO_SET;
    if (!in->running) return WITNESS_REF_NOT_RUNNING;
    if (in->n_sets <= 0) return WITNESS_REF_NO_SET;
    if (in->peak_seg_now != in->witness_seg) return WITNESS_REF_PEAK_CHANGED;
    if (in->seg_idx > in->witness_seg) return WITNESS_REF_PAST_PEAK;
    for (int i = 0; i < in->n_sets; i++) {
        const witness_ref_set_t *s = &in->sets[i];
        if ((s->in_request || s->pinned) && !s->zone_ok) return WITNESS_REF_ZONE_INVALID;
    }
    bool order = false, contra = false, impl = false, bad = false;
    for (int i = 0; i < in->n_sets; i++) {
        const witness_ref_set_t *s = &in->sets[i];
        if (!s->in_request) continue;
        if (s->inf == WITNESS_INF_ORDER) order = true;
        else if (s->inf == WITNESS_INF_CONTRADICTION) contra = true;
        else if (s->inf == WITNESS_INF_BAD_INPUT) bad = true;
        else if (s->inf == WITNESS_INF_IMPLAUSIBLE) impl = true;
    }
    if (bad) return WITNESS_REF_BAD_INPUT; // caller bug, refused (fail closed) before any user-facing refusal
    if (order) return WITNESS_REF_ORDER;
    if (contra) return WITNESS_REF_CONTRADICTION;
    if (impl) return WITNESS_REF_IMPLAUSIBLE;
    for (int i = 0; i < in->n_sets; i++) {
        const witness_ref_set_t *s = &in->sets[i];
        if (s->in_request && !(s->zone_temp_c >= in->peak_target_c - WITNESS_GATE_BELOW_PEAK_C))
            return WITNESS_REF_TOO_EARLY;
    }
    for (int i = 0; i < in->n_sets; i++) {
        const witness_ref_set_t *s = &in->sets[i];
        if (s->pinned && !s->observed_before && !s->in_request) return WITNESS_REF_PINNED_UNOBSERVED;
    }
    return WITNESS_REF_NONE;
}

// ---- WP2a: hold solve (sec 4.4) ----

double witness_dwell_elapsed_min(int seg_idx, int witness_seg, bool dwelling, float segment_elapsed_s)
{
    if (!dwelling || seg_idx != witness_seg || !(segment_elapsed_s > 0.0f)) return 0.0;
    return (double)segment_elapsed_s / 60.0;
}

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

static bool zone_drives(const witness_zone_in_t *z, bool any_pinned)
{
    return z->has_set && z->observed && z->zone_ok && (!any_pinned || z->pinned);
}

// Decision 56: before any look (no placed, ok set observed), a set whose zone has a learned offset drives at dt = L_z.
static bool zone_drives_learned(const witness_zone_in_t *z, bool any_pinned)
{
    return z->has_set && !z->observed && z->zone_ok && z->has_learned && isfinite(z->l_z) && (!any_pinned || z->pinned);
}

static int cmp_dbl(const void *a, const void *b)
{
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

// Guard-cone offset of a capping zone (4.4): its own dT when observed, L_z when its set is unobserved and the zone has a
// learned offset (decision 60; min(L_z, 0) without one), and for a zone without a set the median of the observed sets'
// offsets (decision 47); with none observed (before the first look) the median of the unobserved learned sets' caps
// (decision 60), bare TC when there are none. Pinning never relaxes a cap.
static double zone_cap_dt(const witness_zone_in_t *zones, int n, int i, bool cautious);

double witness_zone_cap_dt(const witness_zone_in_t *zones, int n, int i)
{
    return zone_cap_dt(zones, n, i, false);
}

double witness_zone_cap_dt_cautious(const witness_zone_in_t *zones, int n, int i)
{
    return zone_cap_dt(zones, n, i, true);
}

// Decision 52: an observed set's cautious offset is min(dt_cap, dt_in_use) when it carries one.
static double observed_cap_dt(const witness_zone_in_t *z, bool cautious)
{
    if (cautious && z->has_dt_cap && isfinite(z->dt_cap) && z->dt_cap < z->dt_in_use) return z->dt_cap;
    return z->dt_in_use;
}

// Decision 60: the cap offset of an unobserved set is its zone's learned offset (a learned lag tightens the cap, a learned lead
// loosens it: measured in the WP3 sim); without a learned offset min(l_z, 0) = 0.
static double unobserved_cap_dt(const witness_zone_in_t *z)
{
    if (z->has_learned && isfinite(z->l_z)) return z->l_z;
    return z->l_z < 0.0 ? z->l_z : 0.0;
}

static double zone_cap_dt(const witness_zone_in_t *zones, int n, int i, bool cautious)
{
    const witness_zone_in_t *z = &zones[i];
    if (z->has_set && z->observed) return observed_cap_dt(z, cautious);
    if (z->has_set) return unobserved_cap_dt(z);
    // Decision 47: a zone without a set uses the median of the observed sets' offsets (lag); none observed: bare TC.
    double v[32];
    int m = 0;
    for (int k = 0; k < n && m < 32; k++)
        if (zones[k].has_set && zones[k].observed && !zones[k].lb_only && zones[k].zone_ok && isfinite(zones[k].dt_in_use)) v[m++] = observed_cap_dt(&zones[k], cautious); // decision 68 (L1): a lower bound is no median input
    if (m == 0) // decision 60: before the first look the coneless zones follow the learned zones' limits
        for (int k = 0; k < n && m < 32; k++)
            if (zones[k].has_set && !zones[k].observed && zones[k].zone_ok && zones[k].has_learned && isfinite(zones[k].l_z)) v[m++] = unobserved_cap_dt(&zones[k]);
    if (m == 0) return 0.0;
    qsort(v, (size_t)m, sizeof(v[0]), cmp_dbl);
    return (m & 1) ? v[m / 2] : 0.5 * (v[m / 2 - 1] + v[m / 2]);
}

int witness_withdraw_ceiling(const witness_solve_in_t *in, double elapsed_min, double r_now, double r_cap)
{
    if (!in || !isfinite(elapsed_min) || !isfinite(r_now)) return -1;
    // Decision 68 (w0): with has_scheduled_dwell the scheduled hold is explicit and 0 is a real schedule; without it 0 = unset (fail closed).
    if ((in->has_scheduled_dwell ? in->scheduled_dwell_min >= 0 : in->scheduled_dwell_min > 0) && in->dwell_min_old > in->scheduled_dwell_min && isfinite(r_cap) && r_cap < r_now) {
        const int w = imax(in->scheduled_dwell_min, imin(in->dwell_min_old, (int)floor(elapsed_min + r_cap + 1e-9)));
        if (w < in->dwell_min_old) return w;
    }
    return -1;
}

void witness_hold_solve(const witness_solve_in_t *in, witness_hold_out_t *out)
{
    memset(out, 0, sizeof(*out));
    out->r_need_zone = out->r_cap_zone = -1;
    out->r_cap = INFINITY;
    out->new_dwell_min = in ? in->dwell_min_old : 0;
    if (!in || !in->zones || in->n_zones <= 0 || in->dwell_min_old < 0) return;

    if (!isfinite(in->segment_elapsed_s)) return; // (int) of NaN/INF below is undefined
    const int old = in->dwell_min_old;
    const double elapsed = witness_dwell_elapsed_min(in->seg_idx, in->witness_seg, in->dwelling, in->segment_elapsed_s);
    const double r_now = (double)old - elapsed;
    out->elapsed_min = elapsed;
    out->r_now = r_now;
    // WP2e B2: a 0 min peak hold that has not started dwelling is observed during the final ramp and is correctable.
    const bool in_peak_dwell = in->dwelling && in->seg_idx == in->witness_seg;
    if (in_peak_dwell && !(r_now > 0.0)) { // the dwell is already at or past its scheduled end: nothing to correct
        out->ok = true;
        out->nothing_to_correct = true;
        return;
    }

    bool any_pinned = false;
    for (int i = 0; i < in->n_zones; i++)
        if (in->zones[i].has_set && in->zones[i].zone_ok && in->zones[i].pinned) any_pinned = true;

    // r_need: max over driving sets of the smallest r with the firing cone's F_end >= 1. Tracked while
    // iterating (no per-set arrays).
    bool any_observed = false;
    for (int i = 0; i < in->n_zones; i++)
        if (in->zones[i].has_set && in->zones[i].zone_ok && in->zones[i].observed) any_observed = true;
    int n_drive = 0;
    double r_need = 0.0;
    for (int i = 0; i < in->n_zones; i++) {
        const witness_zone_in_t *z = &in->zones[i];
        const bool learned = in->learned_start && !any_observed && zone_drives_learned(z, any_pinned); // decision 62
        if (!zone_drives(z, any_pinned) && !learned) continue;
        if (!z->fc) return;
        witness_fc_in_t fcn = *z->fc;
        fcn.stalled_peak = z->stalled; // C5: only the firing forecast, only for a stalled zone
        const double r = witness_hold_min_to_f(in->fire_cone, z->f_fire, z->s_fire, learned ? z->l_z : z->dt_in_use, &fcn, WITNESS_F_DOWN);
        if (isnan(r)) return;
        if (n_drive == 0 || r > r_need) {
            r_need = r;
            out->r_need_zone = z->zone;
        }
        n_drive++;
    }
    out->r_need = r_need;
    if (n_drive == 0) {
        out->ok = true;
        out->note = WITNESS_NOTE_NO_DRIVER;
        return;
    }

    // r_cap: min over capping zones of the hold at which the guard cone reaches the guard limit (decision 44).
    double r_cap = INFINITY;
    double glim = NAN; // per cone set: computed once, only when some zone caps
    for (int i = 0; i < in->n_zones && isnan(glim); i++) {
        const witness_zone_in_t *z = &in->zones[i];
        if (z->zone_ok && (z->relay_driving || z->has_set)) glim = witness_guard_limit_f(in->fire_cone, in->guard_cone);
    }
    for (int i = 0; i < in->n_zones; i++) {
        const witness_zone_in_t *z = &in->zones[i];
        if (!z->zone_ok || !(z->relay_driving || z->has_set)) continue;
        if (!z->fc) return;
        witness_fc_in_t fcg = *z->fc;
        fcg.stalled_peak = false; // C5: the guard cap never uses the stalled temperature
        if (isnan(glim)) return;
        // Decision 61: the guard cone's lag to the thermocouple keeps falling through the hold, so a positive cap offset is
        // forecast at WITNESS_GUARD_LAG_DECAY of itself over the peak dwell (slew and hold), full over the ramp part.
        const double r = witness_hold_min_to_f_decayed(in->guard_cone, z->f_guard, z->s_guard, witness_zone_cap_dt_cautious(in->zones, in->n_zones, i), &fcg, glim, WITNESS_GUARD_LAG_DECAY);
        if (isnan(r)) return;
        if (r < r_cap) {
            r_cap = r;
            out->r_cap_zone = z->zone;
        }
    }
    out->r_cap = r_cap;
    out->ok = true;

    double r = r_now;
    witness_limited_by_t by = WITNESS_LIM_NONE;
    witness_action_t act = WITNESS_ACT_NONE;
    // Decision 49: whenever witness-added minutes exist (dwell above the explicit scheduled hold) and the guard cap
    // is below the remaining hold, the new dwell is at most max(scheduled hold, min(dwell, cap)), whatever r_need is
    // and whichever branch below runs (a ceiling after the normal path). scheduled_dwell_min <= 0 (unset) or above
    // the dwell: no withdrawal (fail closed).
    const int wceil = witness_withdraw_ceiling(in, elapsed, r_now, r_cap);
    if (r_need > r_now) {
        // Lengthening: the cap limits added time only, never the scheduled hold.
        act = WITNESS_ACT_LENGTHEN;
        r = r_need;
        const double capv = r_cap > r_now ? r_cap : r_now;
        if (capv < r) { r = capv; by = WITNESS_LIM_GUARD_CAP; }
        if (r_now + WITNESS_ADD_MAX_MIN < r) { r = r_now + WITNESS_ADD_MAX_MIN; by = WITNESS_LIM_ADD_MAX; } // decision 53 (45 min, decision 59)
        const double head = in->headroom_min > 0 ? (double)in->headroom_min : 0.0;
        if (r_now + head < r) { r = r_now + head; by = WITNESS_LIM_FIRING_120; }
    } else if (r_need < r_now) {
        // Shortening (every driving set is ahead: r_need is the max over them). Held when an unobserved placed
        // set exists with several sets and none pinned, or when WP2c reduces a trim first.
        bool all_observed = true, lb_any = false;
        int placed = 0;
        for (int i = 0; i < in->n_zones; i++) {
            const witness_zone_in_t *z = &in->zones[i];
            if (!z->has_set || !z->zone_ok) continue; // a faulted set no longer takes part
            placed++;
            if (!z->observed) all_observed = false;
            if (z->lb_only) lb_any = true;
        }
        // Decision 68 (M3): a lower bound is no observation of the lag: it never authorises a shortening.
        const bool hold_observe = lb_any || (placed > 1 && !any_pinned && !all_observed);
        if (hold_observe || in->shorten_trim_first) {
            out->note = hold_observe ? WITNESS_NOTE_OBSERVE_ALL : WITNESS_NOTE_TRIM_FIRST;
            out->r = r_now;
            if (wceil < 0) return; // nothing to withdraw: the hold stays
        } else {
            act = WITNESS_ACT_SHORTEN;
            r = r_need;
            const double half = r_now * WITNESS_SHORTEN_MAX_FRAC;
            if (half > r) { r = half; by = WITNESS_LIM_HALF; }
            if (r_now - WITNESS_CORR_MAX_MIN > r) { r = r_now - WITNESS_CORR_MAX_MIN; by = WITNESS_LIM_CORR_60; }
        }
    }
    out->r = r;

    // Round up, then clamp the integer (the clamp after rounding keeps float noise inside the diff check).
    const int el_ceil = (int)ceil(elapsed);
    double x = ceil(elapsed + r);
    int n = x > 1.0e6 ? 1000000 : (int)x;
    int hi = imin(old + WITNESS_CORR_MAX_MIN, WITNESS_DWELL_MAX_MIN);
    int hi_head = old + WITNESS_CORR_MAX_MIN; // lengthening: the firing headroom bounds the integer too
    if (act == WITNESS_ACT_LENGTHEN) {
        hi_head = old + imax(0, in->headroom_min);
        hi = imin(hi, imin(hi_head, old + WITNESS_ADD_MAX_MIN)); // decision 53: at most WITNESS_ADD_MAX_MIN (45) per correction
        // Round DOWN at the guard cap: rounding up would hold up to a minute past the guard limit. Never
        // below the scheduled hold (the cap never cuts it).
        if (isfinite(r_cap) && r_cap < 1.0e6) {
            const int capn = imax(old, (int)floor(elapsed + r_cap + 1e-9));
            if (n > capn) { n = capn; by = WITNESS_LIM_GUARD_CAP; }
        }
    }
    if (wceil >= 0 && n > wceil) { n = wceil; by = WITNESS_LIM_GUARD_CAP; } // decision 49 ceiling
    int lo = imax(old - WITNESS_CORR_MAX_MIN, el_ceil);
    if (lo > hi) lo = hi;
    if (n > hi) {
        const int add_hi = act == WITNESS_ACT_LENGTHEN ? old + WITNESS_ADD_MAX_MIN : old + WITNESS_CORR_MAX_MIN;
        if (hi == WITNESS_DWELL_MAX_MIN && hi < add_hi && hi < hi_head) by = WITNESS_LIM_DWELL_MAX;
        else if (hi_head < add_hi) by = WITNESS_LIM_FIRING_120;
        else by = act == WITNESS_ACT_LENGTHEN ? WITNESS_LIM_ADD_MAX : WITNESS_LIM_CORR_60;
        n = hi;
    }
    if (n < lo) {
        by = (lo == el_ceil && el_ceil > old - WITNESS_CORR_MAX_MIN) ? WITNESS_LIM_ELAPSED : WITNESS_LIM_CORR_60;
        n = lo;
    }
    out->limited_by = by;
    const int d = n - old;
    if (d >= WITNESS_DEADBAND_MIN || -d >= WITNESS_DEADBAND_MIN) {
        out->changed = true;
        out->action = d > 0 ? WITNESS_ACT_LENGTHEN : WITNESS_ACT_SHORTEN;
        out->new_dwell_min = n;
        out->added_min = d > 0 ? d : 0;
    } else {
        (void)act;
        out->new_dwell_min = old;
    }
}

// ---- WP2a: diff check (sec 4.5) ----

static bool seg_equal(const profile_segment_t *a, const profile_segment_t *b, bool with_dwell)
{
    return a->target_c == b->target_c && a->ramp_c_per_hr == b->ramp_c_per_hr &&
           (!with_dwell || a->dwell_min == b->dwell_min) && a->seg_kind == b->seg_kind &&
           a->io_target == b->io_target && a->io_state == b->io_state && a->io_blocking == b->io_blocking &&
           a->io_leave_on_at_end == b->io_leave_on_at_end;
}

static bool rule_equal(const profile_on_off_rule_t *a, const profile_on_off_rule_t *b)
{
    return a->segment_index == b->segment_index && a->zone_index == b->zone_index && a->enable == b->enable &&
           a->phase_mask == b->phase_mask && a->direction_mask == b->direction_mask &&
           a->temp_source == b->temp_source && a->temp_ref_zone == b->temp_ref_zone &&
           a->temp_cmp == b->temp_cmp && a->temp_threshold_c == b->temp_threshold_c &&
           a->time_start_s == b->time_start_s && a->time_stop_s == b->time_stop_s && a->invert == b->invert;
}

bool witness_candidate_diff_ok(const profile_t *working, const profile_t *cand, int witness_seg, double elapsed_min)
{
    if (!working || !cand || !isfinite(elapsed_min) || elapsed_min < 0.0) return false;
    if (witness_seg < 0 || witness_seg >= working->segment_count || witness_seg >= PROFILE_MAX_SEGMENTS) return false;
    if (working->segment_count != cand->segment_count || working->zone_mask != cand->zone_mask ||
        working->on_off_rule_count != cand->on_off_rule_count)
        return false;
    if (memcmp(working->name, cand->name, sizeof(working->name)) != 0) return false;
    for (int i = 0; i < PROFILE_MAX_SEGMENTS; i++)
        if (!seg_equal(&working->segments[i], &cand->segments[i], i != witness_seg)) return false;
    for (int i = 0; i < PROFILE_MAX_ON_OFF_RULES; i++)
        if (!rule_equal(&working->on_off_rules[i], &cand->on_off_rules[i])) return false;
    const profile_segment_t *w = &working->segments[witness_seg];
    const profile_segment_t *c = &cand->segments[witness_seg];
    if (w->seg_kind != PROFILE_SEG_KIND_ZONE_RAMP) return false;
    const int64_t wd = (int64_t)w->dwell_min, cd = (int64_t)c->dwell_min;
    if (cd > WITNESS_DWELL_MAX_MIN) return false;
    if (cd - wd > WITNESS_CORR_MAX_MIN || wd - cd > WITNESS_CORR_MAX_MIN) return false;
    if ((double)cd < ceil(elapsed_min)) return false;
    return true;
}

int witness_late_look_lead_min(int peak_hold_min)
{
    return peak_hold_min == 0 ? WITNESS_LATE_LOOK_LEAD_MIN : 0;
}

static double look_rate(double rate_c_per_h)
{
    return rate_c_per_h > 0.0 ? rate_c_per_h : WITNESS_STEP_PEAK_RATE_C_H;
}

double witness_look_threshold_c(int lead_min, double peak_c, double rate_c_per_h)
{
    return peak_c - look_rate(rate_c_per_h) * lead_min / 60.0;
}

bool witness_look_reached(int lead_min, double peak_c, double rate_c_per_h, double sp_c, double zone_c)
{
    if (lead_min <= 0 || !isfinite(peak_c) || !isfinite(rate_c_per_h)) return false;
    const double thr = witness_look_threshold_c(lead_min, peak_c, rate_c_per_h);
    const double v = rate_c_per_h > 0.0 ? sp_c : zone_c;
    return isfinite(v) && v >= thr;
}

double witness_look_eta_min(int lead_min, double peak_c, double rate_c_per_h, double sp_c, double zone_c)
{
    if (lead_min <= 0 || !isfinite(peak_c) || !isfinite(rate_c_per_h)) return NAN;
    const double v = rate_c_per_h > 0.0 ? sp_c : zone_c;
    if (!isfinite(v)) return NAN;
    const double gap = witness_look_threshold_c(lead_min, peak_c, rate_c_per_h) - v;
    return gap <= 0.0 ? 0.0 : gap / look_rate(rate_c_per_h) * 60.0;
}
