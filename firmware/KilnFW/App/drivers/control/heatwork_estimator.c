#include "heatwork_estimator.h"

#include <math.h>
#include <stddef.h>

#include "cone_table.h"

#define HW_R_J_MOL_K HEATWORK_R_J_MOL_K
#define HW_C_TO_K HEATWORK_C_TO_K
#define HW_EQ_BETA_K_PER_HR 60.0 // Orton reference rate for eq_c, 60 C/hr

void heatwork_reset(heatwork_state_t *s)
{
    if (!s) return;
    for (int i = 0; i < HEATWORK_KINETICS_COUNT; i++) { s->f[i] = 0.0; s->s[i] = 0.0; }
    s->peak_c = 0.0f;
    s->cool_s = 0.0;
    s->seen = false;
    s->accum = false;
    s->frozen = false;
}

void heatwork_accumulate(heatwork_state_t *s, float temp_c, bool valid, float dt_s, bool run_active)
{
    if (!s || s->frozen) return;
    s->seen = true;
    if (!valid || !isfinite(temp_c) || !isfinite(dt_s) || dt_s <= 0.0f) return;
    if (temp_c > s->peak_c) s->peak_c = temp_c;
    if (!run_active) {
        // Cooling tail: stop once 150 C below peak, or if the firing never got
        // hot enough to matter, or after the safety bound.
        if (s->peak_c < HEATWORK_MIN_TEMP_C || temp_c <= s->peak_c - HEATWORK_COOL_STOP_BELOW_PEAK_C ||
            s->cool_s >= HEATWORK_COOL_MAX_S) {
            s->frozen = true;
            return;
        }
        s->cool_s += (double)dt_s;
    }
    if (temp_c < HEATWORK_MIN_TEMP_C) return;
    const double t_k = (double)temp_c + HW_C_TO_K;
    const double dt_h = (double)dt_s / 3600.0;
    const double inv_rt2 = 1.0 / (HW_R_J_MOL_K * t_k * t_k);
    for (int i = 0; i < HEATWORK_KINETICS_COUNT; i++) {
        const heatwork_kinetics_t *k = &HEATWORK_KINETICS[i];
        const double inc = exp(k->ln_a_per_hr - k->e_j_mol / (HW_R_J_MOL_K * t_k)) * dt_h;
        s->f[i] += inc;
        s->s[i] += inc * (k->e_j_mol * inv_rt2);
    }
    s->accum = true;
}

// Constant 60 C/hr ramp from cold: F(T) ~= A*R*T^2/(E*beta) * exp(-E/(R*T)).
static double ramp_f(const heatwork_kinetics_t *k, double t_k)
{
    return HW_R_J_MOL_K * t_k * t_k / (k->e_j_mol * HW_EQ_BETA_K_PER_HR) *
           exp(k->ln_a_per_hr - k->e_j_mol / (HW_R_J_MOL_K * t_k));
}

static bool solve_eq_c(const heatwork_kinetics_t *k, double f, float *out_c)
{
    double lo = 500.0, hi = 2300.0; // K
    if (!(f > 0.0) || !isfinite(f) || f <= ramp_f(k, lo) || f >= ramp_f(k, hi)) return false;
    for (int i = 0; i < 60; i++) {
        double mid = 0.5 * (lo + hi);
        if (ramp_f(k, mid) < f) lo = mid; else hi = mid;
    }
    *out_c = (float)(0.5 * (lo + hi) - HW_C_TO_K);
    return true;
}

void heatwork_report(const heatwork_state_t *s, float max_target_c, heatwork_report_t *out)
{
    if (!out) return;
    out->valid = false;
    out->active = false;
    out->cone = NULL;
    out->has_target = false;
    out->target_cone = NULL;
    out->pct = 0.0f;
    out->eq_valid = false;
    out->eq_c = 0.0f;
    out->next_cone = NULL;
    out->next_pct = 0.0f;
    if (!s || !s->seen) return;
    out->valid = true;

    const int n = cone_table_count() < HEATWORK_KINETICS_COUNT ? cone_table_count() : HEATWORK_KINETICS_COUNT;
    int reached = -1;
    for (int i = 0; i < n; i++) {
        if (s->f[i] >= 1.0) reached = i;
    }
    if (reached >= 0) out->cone = cone_table_get(reached)->cone_label;

    int tidx = 0;
    if (isfinite(max_target_c) && max_target_c > 0.0f &&
        cone_table_cone_for_temp_c(max_target_c, &tidx) == CONE_TABLE_OK && tidx >= 0 && tidx < n) {
        out->has_target = true;
        out->target_cone = cone_table_get(tidx)->cone_label;
        double pct = 100.0 * s->f[tidx];
        if (!(pct > 0.0)) pct = 0.0;
        if (pct > 100.0) pct = 100.0;
        out->pct = (float)(floor(pct * 10.0 + 0.5) / 10.0);
        if (s->f[tidx] < 1.0 && out->pct > 99.9f) out->pct = 99.9f; /* rounding must not show 100 % before the target cone is reached */
    }

    int next = reached + 1 < n ? reached + 1 : n - 1;
    if (reached + 1 < n) { /* no next cone after the last one in the table: next_cone stays NULL */
        out->next_cone = cone_table_get(reached + 1)->cone_label;
        double np = 100.0 * s->f[reached + 1];
        if (!(np > 0.0)) np = 0.0; /* no upper clamp needed: `reached` is the hottest cone with F >= 1, so F of the cone above it is below 1 */
        out->next_pct = (float)(floor(np * 10.0 + 0.5) / 10.0);
        if (out->next_pct > 99.9f) out->next_pct = 99.9f; /* 99.96 % of the way rounds to 100.0: the next cone is not reached yet, so never show 100 */
    }
    out->eq_valid = solve_eq_c(&HEATWORK_KINETICS[next], s->f[next], &out->eq_c);
}
