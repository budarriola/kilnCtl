#pragma once
/* Two-term zone loss model (docs/AUTOTUNE_ALL_ZONES_PLAN.md sec 2.1 / C3). Header-only, plain floats,
 * no config or RTOS dependency, so the control tick, feasibility, the config validator and the host
 * tests all share one definition.
 *
 *   u_hold(T) = alpha * (T - T_amb) + beta * (T_K^4 - T_amb_K^4)        [duty, 0..1]
 *   K(T)      = (T - T_amb) / u_hold(T)                                 [C per unit duty]
 *
 * alpha: duty per K (linear / convective loss). beta: duty per K^4 (radiative). T in C, converted
 * with 273.15. T^4 is two multiplications, never powf (this runs in the control tick). */
#include <math.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* zone_cfg_t::loss_source (ZONES_CFG_VERSION 28->29): who produced the loss model. */
#define ZONE_LOSS_SOURCE_NONE 0u       /* no loss model; every consumer behaves as before v29 */
#define ZONE_LOSS_SOURCE_CHECKPOINT 1u /* fitted to the hold-duty curve along the all-zones ramp (E3) */
#define ZONE_LOSS_SOURCE_DWELL 2u      /* refitted exactly from the checkpoint and T_test hold points (E5) */
#define ZONE_LOSS_SOURCE_MAX ZONE_LOSS_SOURCE_DWELL

/* Plausibility bounds, deliberately loose (garbage refusal, not a physics judgement): alpha at most
 * 0.5 duty per K, beta at most 1e-9 duty per K^4 (a real kiln is ~1e-13 at T_K^4 ~ 1e12). */
#define ZONE_LOSS_ALPHA_MAX 0.5f
#define ZONE_LOSS_BETA_MAX 1.0e-9f
#define ZONE_LOSS_T_AMB_MIN_C (-40.0f)
#define ZONE_LOSS_T_AMB_MAX_C 100.0f
#define ZONE_LOSS_T_MAX_C 1500.0f
/* Below this rise over ambient the K(T) ratio is 0/0: evaluate at ambient + this instead. */
#define ZONE_LOSS_MIN_RISE_C 5.0f
/* The effective gain must stay inside the same physical envelope model_k_dc itself is held to. */
#define ZONE_LOSS_K_MIN 1.0f
#define ZONE_LOSS_K_MAX 5000.0f

static inline float zone_loss_t4(float t_c)
{
    const float k = t_c + 273.15f;
    const float k2 = k * k;
    return k2 * k2;
}

/* Hold duty at reading t_c. Unchecked: callers validate the model first. */
static inline float zone_loss_u_hold(float alpha, float beta, float t_amb_c, float t_c)
{
    return alpha * (t_c - t_amb_c) + beta * (zone_loss_t4(t_c) - zone_loss_t4(t_amb_c));
}

/* Parameter validation shared by the config validator and the setter. source NONE requires every
 * field to be exactly 0 ("absent"). A real model needs finite non-negative alpha and beta (loss
 * cannot be negative), not both zero, a sane ambient, 0 <= t_lo < t_hi <= ZONE_LOSS_T_MAX_C with
 * t_lo above... only above ambient - 1, and an effective gain at t_hi inside [K_MIN, K_MAX]. */
static inline bool zone_loss_params_valid(unsigned source, float alpha, float beta, float t_amb_c, float t_lo_c,
                                          float t_hi_c)
{
    if (source > ZONE_LOSS_SOURCE_MAX) {
        return false;
    }
    if (source == ZONE_LOSS_SOURCE_NONE) {
        return alpha == 0.0f && beta == 0.0f && t_amb_c == 0.0f && t_lo_c == 0.0f && t_hi_c == 0.0f;
    }
    if (!isfinite(alpha) || !isfinite(beta) || !isfinite(t_amb_c) || !isfinite(t_lo_c) || !isfinite(t_hi_c)) {
        return false;
    }
    if (alpha < 0.0f || beta < 0.0f || alpha > ZONE_LOSS_ALPHA_MAX || beta > ZONE_LOSS_BETA_MAX ||
        (alpha == 0.0f && beta == 0.0f)) {
        return false;
    }
    if (t_amb_c < ZONE_LOSS_T_AMB_MIN_C || t_amb_c > ZONE_LOSS_T_AMB_MAX_C) {
        return false;
    }
    if (t_lo_c < t_amb_c - 1.0f || t_hi_c <= t_lo_c || t_hi_c > ZONE_LOSS_T_MAX_C || t_hi_c < t_amb_c + ZONE_LOSS_MIN_RISE_C) {
        return false;
    }
    const float u = zone_loss_u_hold(alpha, beta, t_amb_c, t_hi_c);
    if (!(u > 0.0f)) {
        return false;
    }
    const float k_hi = (t_hi_c - t_amb_c) / u;
    return k_hi >= ZONE_LOSS_K_MIN && k_hi <= ZONE_LOSS_K_MAX;
}

/* Highest temperature the model is evaluated at: the zone's max_temp_c when it is above the fitted range (the
 * model extrapolates up to the zone's own safety ceiling, never beyond it), else t_hi_c. Extrapolating the two
 * physical terms (conduction + radiation) stays within ~12% to 1285 C; falling back to the single K above t_hi
 * is 10-50% off and jumps at t_hi (C3 review). */
static inline float zone_loss_eval_cap(float t_hi_c, float max_temp_c)
{
    if (isfinite(max_temp_c) && max_temp_c > t_hi_c) {
        return max_temp_c < ZONE_LOSS_T_MAX_C ? max_temp_c : ZONE_LOSS_T_MAX_C;
    }
    return t_hi_c;
}

/* A stored loss model is usable only with a known fit temperature inside [ambient + MIN_RISE, t_hi] (the
 * model_k_dc anchor). NONE needs nothing. Shared by the setter, the config validator and backup import. */
static inline bool zone_loss_fit_temp_ok(unsigned source, float t_amb_c, float t_hi_c, float fit_temp_c)
{
    if (source == ZONE_LOSS_SOURCE_NONE) {
        return true;
    }
    return isfinite(fit_temp_c) && fit_temp_c >= t_amb_c + ZONE_LOSS_MIN_RISE_C && fit_temp_c <= t_hi_c;
}

/* Effective gain at t_c. t_c is clamped into [ambient + MIN_RISE, t_cap_c] (zone_loss_eval_cap); above the fitted
 * t_hi the model extrapolates. False for NONE or a non-finite t_c (the caller keeps the single K). */
static inline bool zone_loss_k_at(unsigned source, float alpha, float beta, float t_amb_c, float t_cap_c, float t_c,
                                  float *out_k)
{
    if (source == ZONE_LOSS_SOURCE_NONE || !isfinite(t_c)) {
        return false;
    }
    float t = t_c;
    if (t > t_cap_c) {
        t = t_cap_c;
    }
    if (t < t_amb_c + ZONE_LOSS_MIN_RISE_C) {
        t = t_amb_c + ZONE_LOSS_MIN_RISE_C;
    }
    const float u = zone_loss_u_hold(alpha, beta, t_amb_c, t);
    if (!(u > 0.0f)) {
        return false;
    }
    const float k = (t - t_amb_c) / u;
    if (!isfinite(k) || !(k > 0.0f)) {
        return false;
    }
    *out_k = k;
    return true;
}

/* The gain the stored single K implies at t_c: model_k_dc is the effective gain AT t_ref_c (the fit
 * temperature), the loss model supplies the shape between temperatures:
 *     K(T) = model_k_dc * S(T) / S(t_ref),   S(T) = (T - T_amb) / u_hold(T)
 * so a later change to model_k_dc (adaptive_tune ageing) rescales the whole curve. Needs t_ref_c inside
 * [ambient + MIN_RISE, t_hi] (zone_loss_fit_temp_ok; the sentinel ZONE_MODEL_FIT_TEMP_UNKNOWN is below ambient);
 * t_c is evaluated per zone_loss_k_at (extrapolated up to t_cap_c). False otherwise and the caller keeps the single K. */
static inline bool zone_loss_scaled_k(unsigned source, float alpha, float beta, float t_amb_c, float t_hi_c,
                                      float t_cap_c, float model_k_dc, float t_ref_c, float t_c, float *out_k)
{
    float s_ref = 0.0f, s_t = 0.0f;
    if (!zone_loss_fit_temp_ok(source, t_amb_c, t_hi_c, t_ref_c) || !(model_k_dc > 0.0f) ||
        !zone_loss_k_at(source, alpha, beta, t_amb_c, t_hi_c, t_ref_c, &s_ref) ||
        !zone_loss_k_at(source, alpha, beta, t_amb_c, t_cap_c, t_c, &s_t)) {
        return false;
    }
    const float k = model_k_dc * (s_t / s_ref);
    if (!isfinite(k) || !(k > 0.0f)) {
        return false;
    }
    *out_k = k;
    return true;
}

#ifdef __cplusplus
}
#endif
