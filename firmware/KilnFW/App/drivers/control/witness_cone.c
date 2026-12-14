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

#define WFC_STEP_MIN 1.0 // ramp and trim-slew step, minutes

static double rate_per_h(int cone, double temp_c)
{
    const heatwork_kinetics_t *k = &HEATWORK_KINETICS[cone];
    return exp(k->ln_a_per_hr - k->e_j_mol / (HEATWORK_R_J_MOL_K * (temp_c + HEATWORK_C_TO_K)));
}

// F added by `minutes` at the (TC) temperature temp_c, shifted down by dt_c.
static double hold_add(int cone, double temp_c, double dt_c, double minutes)
{
    const double t = temp_c - dt_c;
    if (!(minutes > 0.0) || t < (double)HEATWORK_MIN_TEMP_C) return 0.0;
    return rate_per_h(cone, t) * minutes / 60.0;
}

// Steps *t towards `to` at rate_c_hr in 60 s steps (midpoint temperature), adding F. rate <= 0 jumps.
static double move_add(int cone, double *t, double to, double rate_c_hr, double dt_c)
{
    double add = 0.0;
    if (!(rate_c_hr > 0.0)) {
        *t = to;
        return 0.0;
    }
    const double dir = to >= *t ? 1.0 : -1.0;
    const double per_min = rate_c_hr / 60.0;
    while (dir * (to - *t) > 1e-9) {
        const double left_min = fabs(to - *t) / per_min;
        const double m = left_min < WFC_STEP_MIN ? left_min : WFC_STEP_MIN;
        add += hold_add(cone, *t + dir * per_min * m * 0.5, dt_c, m);
        *t += dir * per_min * m;
    }
    *t = to;
    return add;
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
    if (!in || cone < 0 || cone >= HEATWORK_KINETICS_COUNT || in->n < 0 || (in->n > 0 && !in->seg) ||
        !isfinite(dt_c) || !isfinite(f_now) || !isfinite(s_now) || !isfinite(in->start_c))
        return NAN;
    double f = f_now > 0.0 ? witness_f_at_offset(f_now, s_now, HEATWORK_KINETICS[cone].e_j_mol, dt_c) : 0.0;
    double t = in->start_c;
    for (int i = 0; i < in->n; i++) {
        const witness_seg_t *sg = &in->seg[i];
        if (!isfinite(sg->target_c) || !isfinite(sg->rate_c_hr) || !isfinite(sg->hold_min)) return NAN;
        if (i != in->peak_idx) {
            f += move_add(cone, &t, sg->target_c, sg->rate_c_hr, dt_c);
            f += hold_add(cone, t, dt_c, sg->hold_min);
            continue;
        }
        double goal = (double)sg->target_c + in->trim_final_c;
        if (in->dwelling_peak) {
            // Holding already: a stalled zone holds at what it actually reaches (sec 4.4).
            const double reach = (double)in->start_c + (in->trim_final_c - in->trim_now_c);
            if (reach < goal) goal = reach;
        } else {
            f += move_add(cone, &t, (double)sg->target_c + in->trim_now_c, sg->rate_c_hr, dt_c);
        }
        f += move_add(cone, &t, goal, in->trim_slew_c_hr, dt_c);
        f += hold_add(cone, t, dt_c, in->peak_hold_min);
    }
    return f;
}

double witness_hold_min_to_f(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in,
                             double f_target)
{
    if (!in || !(f_target > 0.0) || !isfinite(f_target)) return NAN;
    witness_fc_in_t w = *in;
    w.peak_hold_min = 0.0f;
    const double a = witness_forecast_f(cone, f_now, s_now, dt_c, &w);
    w.peak_hold_min = 1.0f;
    const double b = witness_forecast_f(cone, f_now, s_now, dt_c, &w);
    if (!isfinite(a) || !isfinite(b)) return NAN;
    if (a >= f_target) return 0.0;
    if (!(b > a)) return INFINITY;
    return (f_target - a) / (b - a);
}

double witness_half_in(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in)
{
    return witness_hold_min_to_f(cone, f_now, s_now, dt_c, in, WITNESS_F_HALF);
}

double witness_down_in(int cone, double f_now, double s_now, double dt_c, const witness_fc_in_t *in)
{
    return witness_hold_min_to_f(cone, f_now, s_now, dt_c, in, WITNESS_F_DOWN);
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

int witness_pick_closest(const double *f, int n)
{
    int best = -1;
    double best_err = 0.0;
    for (int i = 0; f && i < n; i++) {
        if (!(f[i] > 0.0) || !isfinite(f[i])) continue;
        const double err = fabs(log(f[i]));
        if (best < 0 || err < best_err - 1e-12) {
            best = i;
            best_err = err;
        }
    }
    return best;
}

bool witness_select_cone_set(const witness_seg_t *seg, int n, witness_cone_set_t *out)
{
    if (!out) return false;
    out->guide = out->firing = out->guard = -1;
    const int peak = witness_peak_index(seg, n);
    if (peak < 0 || cone_table_count() != HEATWORK_KINETICS_COUNT) return false;
    witness_fc_in_t in = {.seg = seg, .n = n, .start_c = 20.0f, .peak_idx = peak, .peak_hold_min = seg[peak].hold_min};
    double f[HEATWORK_KINETICS_COUNT];
    for (int c = 0; c < HEATWORK_KINETICS_COUNT; c++) f[c] = witness_forecast_f(c, 0.0, 0.0, 0.0, &in);
    const int firing = witness_pick_closest(f, HEATWORK_KINETICS_COUNT);
    if (firing < 0 || !witness_firing_cone_valid(firing)) return false;
    out->firing = firing;
    out->guide = witness_neighbour_cone(firing, -1);
    out->guard = witness_neighbour_cone(firing, 1);
    return out->guide >= 0 && out->guard >= 0;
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
    if (empty || lo > hi) {
        out->status = WITNESS_INF_CONTRADICTION;
        return;
    }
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
