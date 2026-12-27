#ifndef AUTOTUNE_AZ_RESULT_OK_H
#define AUTOTUNE_AZ_RESULT_OK_H
/* The pure "may Accept store this zone's result" predicate, one definition for autotune_az_accept.c and the host sims (which must count only results Accept would take). */
#include <math.h>
#include <stdbool.h>
#include "autotune_engine.h"
#include "zones_config_accessors.h"

static inline bool autotune_az_result_acceptable_inl(const az_result_t *r)
{
    if (r == NULL) return false;
    if (r->kind != AUTOTUNE_AZ_RES_FULL && r->kind != AUTOTUNE_AZ_RES_QUICK && r->kind != AUTOTUNE_AZ_RES_SKIPPED) return false;
    if (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_REF_LOOP_WEAK)) return false;
    return isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f && isfinite(r->k) && r->k > 0.0f && isfinite(r->tau_s) &&
           r->tau_s > 0.0f && isfinite(r->l_s) && r->l_s > 0.0f;
}

/* E3w LOW-5: the store bounds of one tuned zone, ONE definition for Accept's pass 1 (autotune_az_accept.c) and the host sims (a result the store would refuse
 * is not a population Accept can take). Returns false and names the quantity: K, tau, L (the stored dead time), Kp, Ki = kp / Ti. */
static inline float autotune_az_stored_l_inl(const az_result_t *r)
{
    return (isfinite(r->ff_l_s) && r->ff_l_s > 0.0f) ? r->ff_l_s : r->l_s;
}

/* MIDCURVE-3: the factor s = min(1, K_MAX / K, TIME_MAX / tau) a result is stored with (K and tau times s, dead time, Kp, Ti, Td unchanged): the early slope K / tau stays the
 * same. 1.0 exactly for a result inside the bounds, so those store bit-identically. */
static inline float autotune_az_store_scale_inl(const float k, const float tau_s)
{
    float s = 1.0f;
    const float kmax = ZONE_MODEL_K_MAX < ZONE_AUTOTUNE_K_DC_MAX ? ZONE_MODEL_K_MAX : ZONE_AUTOTUNE_K_DC_MAX;
    if (k > kmax) s = kmax / k;
    if (tau_s > ZONE_MODEL_TIME_MAX_S && ZONE_MODEL_TIME_MAX_S / tau_s < s) s = ZONE_MODEL_TIME_MAX_S / tau_s;
    return s;
}

/* The stored K and tau of a result: scaled, then clamped (float rounding must never leave one a hair above its store bound). */
static inline float autotune_az_stored_k_inl(const az_result_t *r)
{
    const float v = r->k * autotune_az_store_scale_inl(r->k, r->tau_s);
    return v > ZONE_MODEL_K_MAX ? ZONE_MODEL_K_MAX : v;
}

static inline float autotune_az_stored_tau_inl(const az_result_t *r)
{
    const float v = r->tau_s * autotune_az_store_scale_inl(r->k, r->tau_s);
    return v > ZONE_MODEL_TIME_MAX_S ? ZONE_MODEL_TIME_MAX_S : v;
}

static inline bool autotune_az_bounds_inl(const az_result_t *r, const char **what, float *val)
{
    const float ki = r->kp / r->ti_s;
    /* MIDCURVE-3: K and tau above the store bounds are not refused, they are stored scaled (autotune_az_store_scale_inl); only a garbage-sized value is. */
    if (r->k > ZONE_AUTOTUNE_RESULT_K_MAX) { *what = "K"; *val = r->k; return false; }
    if (r->tau_s > ZONE_AUTOTUNE_RESULT_TAU_MAX_S) { *what = "tau"; *val = r->tau_s; return false; }
    const float l = autotune_az_stored_l_inl(r);
    if (l > ZONE_MODEL_TIME_MAX_S) { *what = "L"; *val = l; return false; }
    if (r->kp > ZONE_PID_GAIN_MAX) { *what = "Kp"; *val = r->kp; return false; }
    if (!isfinite(ki) || ki > ZONE_PID_GAIN_MAX) { *what = "Ki"; *val = ki; return false; }
    return true;
}

/* Everything Accept's pass 1 requires of one zone: acceptable AND inside the store bounds. */
static inline bool autotune_az_result_storable_inl(const az_result_t *r)
{
    const char *what = NULL;
    float val = 0.0f;
    return autotune_az_result_acceptable_inl(r) && autotune_az_bounds_inl(r, &what, &val);
}
#endif
