#pragma once
/* RULEHDR: the executor's guard 1 sanity rate and guard 4 drift band for one tick, shared by the firing (profile_executor_relay_io.c, profile_executor_ramp_assist.c) and the tests
 * that used to retype them. Pure and inline. */
#include <math.h>
#include <stdbool.h>
#include "profile_executor.h"
#include "thermal_guard.h"

/* Guard 4's band before the frame offset: the configured band (0 = guard 4's own default), widened to lock band + 5 C while the lock holds the zone or the arrival gate waits
 * (extend), never narrower than configured. A lock band of 0 means the default PROFILE_EXECUTOR_RAMP_LOCK_BAND_C. */
static inline float exec_guard_drift_band_base_c(float configured_drift_c, float lock_band_c, bool extend)
{
    float base = (configured_drift_c > 0.0f) ? configured_drift_c : THERMAL_GUARD_DRIFT_HYSTERESIS_C;
    float lock = (lock_band_c > 0.0f) ? lock_band_c : PROFILE_EXECUTOR_RAMP_LOCK_BAND_C;
    float ext = lock + THERMAL_GUARD_DRIFT_LOCK_EXTEND_C;
    return (extend && ext > base) ? ext : base;
}

/* EA C1 (docs/ELEMENT_AGING_PLAN.md F1): guard 4's band for this tick. Guard 4 reads raw_c while the ramp lock and setpoint use actual_c, so the calibration/lead offset
 * (actual_c - raw_c, NaN or negative counts 0, capped at THERMAL_GUARD_DRIFT_OFFSET_CAP_C) is always added on top of the base band: it aligns the two frames and is no loosening. */
static inline float exec_guard_drift_band_c(float configured_drift_c, float lock_band_c, float actual_c, float raw_c, bool extend)
{
    float off = actual_c - raw_c;
    if (!(off > 0.0f)) off = 0.0f;
    if (off > THERMAL_GUARD_DRIFT_OFFSET_CAP_C) off = THERMAL_GUARD_DRIFT_OFFSET_CAP_C;
    return exec_guard_drift_band_base_c(configured_drift_c, lock_band_c, extend) + off;
}

/* Guard 1's effective rate requirement: the configured rate (0 = the default) narrowed to the zone's own ramp rate while a ramp is moving (target_rate_c_per_s is exactly 0 in a
 * dwell, step or lock tick: then the full configured rate stands). EA C4: while rate_is_stretch the rate is the lagging zone's own achieved one and must not narrow guard 1. */
static inline float exec_guard_sanity_rate_ex(float configured_rate_c_per_min, float target_rate_c_per_s, bool rate_is_stretch)
{
    float configured = (configured_rate_c_per_min > 0.0f) ? configured_rate_c_per_min : PROFILE_EXECUTOR_DEFAULT_SANITY_RATE_C_PER_MIN;
    if (rate_is_stretch) return configured;
    float ramp_rate_c_per_min = fabsf(target_rate_c_per_s) * 60.0f;
    return (ramp_rate_c_per_min > 0.0f && ramp_rate_c_per_min < configured) ? ramp_rate_c_per_min : configured;
}
