#include "witness_cone.h"

#include <math.h>
#include <string.h>

#include "cone_table.h"
#include "heatwork_estimator.h"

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
static double slew_minutes(const witness_fc_in_t *in)
{
    return in->trim_slew_c_hr > 0.0f ? fabs((double)in->trim_final_c - in->trim_now_c) / in->trim_slew_c_hr * 60.0 : 0.0;
}

static void walk(wk_t *w, const witness_fc_in_t *in)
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
        const double tn = in->trim_now_c, tf = in->trim_final_c;
        double goal = (double)sg->target_c + tf;
        if (in->dwelling_peak) {
            // Holding already: a stalled zone holds at what it actually reaches (sec 4.4); the slew starts at
            // goal - (tf - tn), any other gap to the zone temperature is a jump.
            const double reach = (double)in->start_c + (tf - tn);
            if (reach < goal) goal = reach;
            t = goal - (tf - tn);
        } else {
            wk_ramp_to(w, &t, (double)sg->target_c + tn, sg->rate_c_hr, fast);
        }
        double hold = in->peak_hold_min > 0.0f ? (double)in->peak_hold_min : 0.0;
        if (in->trim_slew_c_hr > 0.0f) {
            double sm = slew_minutes(in);
            if (sm > hold) sm = hold;
            wk_move(w, &t, goal, in->trim_slew_c_hr, sm);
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

double witness_forecast_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in)
{
    if (cone < 0 || cone >= HEATWORK_KINETICS_COUNT || !isfinite(dt_c) || !isfinite(f_now) || !isfinite(s_now) || !fc_in_ok(in))
        return NAN;
    const double f0 = start_f(f_now, s_now, dt_c, cone);
    if (isnan(f0)) return NAN;
    wk_t w;
    wk_init(&w, cone, f0, dt_c);
    walk(&w, in);
    return w.f;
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
    walk(&w, in);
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
    walk(&w, in);
    return w.steps;
}

double witness_hold_min_to_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                             double f_target)
{
    if (!(f_target > 0.0) || !isfinite(f_target) || !fc_in_ok(in)) return NAN;
    witness_fc_in_t w = *in;
    w.peak_hold_min = 0.0f;
    const double a = witness_forecast_f(cone, f_now, s_now, dt_c, &w);
    if (!isfinite(a)) return NAN;
    if (a >= f_target) return 0.0;
    // F is not linear in the hold while the trim slews (the dwell timer runs during it): bisect there,
    // then the hold at the goal is linear.
    const double sm = slew_minutes(in);
    double base = a, h0 = 0.0;
    if (sm > 0.0) {
        w.peak_hold_min = (float)sm;
        const double b = witness_forecast_f(cone, f_now, s_now, dt_c, &w);
        if (f_target <= b) {
            double lo = 0.0, hi = sm;
            for (int i = 0; i < 26; i++) { // 2^-26 of the slew span, below float resolution of the hold
                const double mid = 0.5 * (lo + hi);
                w.peak_hold_min = (float)mid;
                if (witness_forecast_f(cone, f_now, s_now, dt_c, &w) < f_target) lo = mid; else hi = mid;
            }
            return 0.5 * (lo + hi);
        }
        base = b;
        h0 = sm;
    }
    w.peak_hold_min = (float)(h0 + 1.0);
    const double c = witness_forecast_f(cone, f_now, s_now, dt_c, &w);
    if (!isfinite(c)) return NAN;
    if (!(c > base)) return INFINITY;
    return h0 + (f_target - base) / (c - base);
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
    if (l_z0 >= lo && l_z0 <= hi) out->learn_target = l_z0;
    else if (isfinite(lo) && isfinite(hi)) out->learn_target = 0.5 * (lo + hi);
    else out->learn_target = isfinite(lo) ? lo : hi;
    out->status = WITNESS_INF_OK;
    if (d0 >= lo && d0 <= hi) {
        out->action = WITNESS_ACT_NONE;
        out->dt_new = d0;
    } else if (lo > d0) {
        out->action = WITNESS_ACT_LENGTHEN;
        out->dt_new = isfinite(hi) ? 0.5 * (lo + hi) : lo;
    } else {
        out->action = WITNESS_ACT_SHORTEN;
        out->dt_new = hi;
    }
    if (!(fabs(out->dt_new) <= (double)WITNESS_DT_HARD_C)) out->status = WITNESS_INF_IMPLAUSIBLE;
}
