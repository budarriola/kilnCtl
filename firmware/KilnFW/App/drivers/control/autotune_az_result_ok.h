#ifndef AUTOTUNE_AZ_RESULT_OK_H
#define AUTOTUNE_AZ_RESULT_OK_H
/* The pure "may Accept store this zone's result" predicate, one definition for autotune_az_accept.c and the host sims (which must count only results Accept would take). */
#include <math.h>
#include <stdbool.h>
#include "autotune_engine.h"

static inline bool autotune_az_result_acceptable_inl(const az_result_t *r)
{
    if (r == NULL) return false;
    if (r->kind != AUTOTUNE_AZ_RES_FULL && r->kind != AUTOTUNE_AZ_RES_QUICK && r->kind != AUTOTUNE_AZ_RES_SKIPPED) return false;
    if (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_REF_LOOP_WEAK)) return false;
    return isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f && isfinite(r->k) && r->k > 0.0f && isfinite(r->tau_s) &&
           r->tau_s > 0.0f && isfinite(r->l_s) && r->l_s > 0.0f;
}
#endif
