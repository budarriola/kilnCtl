// sim_loss_truth.h -- C3 (docs/AUTOTUNE_ALL_ZONES_PLAN.md): ground truth and the two-point fit of the per-zone loss model
//   u_hold(T) = alpha (T - Tamb) + beta (T_K^4 - Tamb_K^4)
// from the S1 plant's own steady state (sim_kiln_steady_state, the exact linearisation the plant integrates).
// Shared by test_sim_firing_eval.c (feedforward hold duty) and test_profile_feasibility.c (verdict boundary).
#ifndef SIM_LOSS_TRUTH_H
#define SIM_LOSS_TRUTH_H

#include <math.h>
#include <string.h>

#include "sim_kiln_presets.h"
#include "sim_plant.h"

/* Common hold duty (every zone driven the same) that makes zone 0 read t_c at steady state. Bisection on the plant's
 * exact steady state. Returns a negative number if the target is out of reach (duty > 1) or the solve fails. */
static inline float slt_truth_u_hold(const sim_kiln_cfg_t *cfg, float t_c)
{
    float lo = 0.0f, hi = 1.0f;
    for (int it = 0; it < 40; it++) {
        const float mid = 0.5f * (lo + hi);
        float duty[SIM_KILN_MAX_ZONES];
        for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) duty[i] = mid;
        float rd = 0.0f;
        if (!sim_kiln_steady_state(cfg, NULL, duty, NULL, &rd)) return -1.0f;
        if (rd < t_c) lo = mid; else hi = mid;
    }
    float duty[SIM_KILN_MAX_ZONES];
    for (int i = 0; i < SIM_KILN_MAX_ZONES; i++) duty[i] = hi;
    float rd = 0.0f;
    if (!sim_kiln_steady_state(cfg, NULL, duty, NULL, &rd) || rd < t_c - 0.5f) return -1.0f;
    return hi;
}

static inline double slt_q(double t_c, double amb_c)
{
    const double tk = t_c + 273.15, ak = amb_c + 273.15;
    return tk * tk * tk * tk - ak * ak * ak * ak;
}

/* Two-hold-point fit (what a checkpoint/dwell producer would do). */
static inline bool slt_fit(const sim_kiln_cfg_t *cfg, float t1, float t2, double *alpha, double *beta)
{
    const double amb = cfg->zone[0].plant.ambient_c;
    const double u1 = slt_truth_u_hold(cfg, t1), u2 = slt_truth_u_hold(cfg, t2);
    if (u1 <= 0.0 || u2 <= 0.0) return false;
    const double d1 = t1 - amb, d2 = t2 - amb, q1 = slt_q(t1, amb), q2 = slt_q(t2, amb);
    const double det = d1 * q2 - d2 * q1;
    if (fabs(det) < 1e-9) return false;
    *alpha = (u1 * q2 - u2 * q1) / det;
    *beta = (d1 * u2 - d2 * u1) / det;
    return true;
}

#endif
