#ifndef PID_RANGE_MODEL_H
#define PID_RANGE_MODEL_H
/* E3u: the PID functional range derived from an identified model, ONE definition for the all-zones autotune result and the profile executor.
 * range = max(25 C, 2 k' (1 - u) (Lff - window / 2)), k' = K / tau, u = the FF hold duty at the setpoint (0..1), Lff = the FF dead time stored with the
 * model (the measured L plus one heater window), window = the zone's heater window in seconds. An invalid model keeps the 25 C floor. */
#include <math.h>
#include <stdbool.h>

#define PID_RANGE_MODEL_FLOOR_C 25.0f
#define PID_RANGE_MODEL_MAX_C 2500.0f /* = ZONE_MAX_TEMP_C_MAX, the highest kiln temperature a zone can be set to: a range wider than that span is meaningless (boot_pi_range_c is 10 span, too wide to be a sane cap) */

/* The FF hold duty at a setpoint: (setpoint - ambient) / K, clamped to 0..1 (1 when K is unusable). */
static inline float pid_range_hold_duty(float k_dc, float setpoint_c, float ambient_c)
{
    if (!(isfinite(k_dc) && k_dc > 0.0f && isfinite(setpoint_c) && isfinite(ambient_c))) return 1.0f;
    const float u = (setpoint_c - ambient_c) / k_dc;
    return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
}

static inline float pid_range_from_model(float k_dc, float tau_s, float ff_l_s, float window_s, float u_hold)
{
    if (!(isfinite(k_dc) && isfinite(tau_s) && isfinite(ff_l_s) && k_dc > 0.0f && tau_s > 0.0f && ff_l_s > 0.0f)) return PID_RANGE_MODEL_FLOOR_C;
    const float w = (isfinite(window_s) && window_s > 0.0f) ? window_s : 0.0f;
    float l_eff = ff_l_s - 0.5f * w;
    if (l_eff < 0.0f) l_eff = 0.0f;
    float u = isfinite(u_hold) ? u_hold : 1.0f;
    if (!(u < 1.0f)) u = 1.0f;
    if (u < 0.0f) u = 0.0f;
    const float rng = 2.0f * (k_dc / tau_s) * (1.0f - u) * l_eff;
    if (!isfinite(rng)) return PID_RANGE_MODEL_FLOOR_C; /* tau 1e-38 and the like: a non-finite range falls back to the floor */
    if (rng > PID_RANGE_MODEL_MAX_C) return PID_RANGE_MODEL_MAX_C;
    return rng > PID_RANGE_MODEL_FLOOR_C ? rng : PID_RANGE_MODEL_FLOOR_C;
}
#endif
