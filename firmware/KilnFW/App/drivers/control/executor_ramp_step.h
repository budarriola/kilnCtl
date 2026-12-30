#pragma once
/* RULEHDR: the executor's ramp-stepping arithmetic (elapsed-time accumulation and one tick's advance of the shared target), shared by executor_task_entry and the tests. Pure and inline. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

/* Defined in profile_executor_ramp_assist.c (declared with its doc comment in profile_executor_internal.h). */
float ramp_assist_stretch_target_c(float target_c, float direction, float stretch_rate_c_per_s,
                                   float commanded_c_per_s, float dt_s, float cap_c);

/* Accumulate one tick's measured dt into a whole-second counter without per-tick rounding loss: the sub-second remainder carries in *rem_ms (firing review 2026-10-09 item 3;
 * the old (uint32_t)(dt_s + 0.5f) per tick let a 0.4 s tick add 0 and a 0.6 s tick add 1, drifting elapsed time and so dwell/rule timing). NaN/negative/absurd dt adds nothing. */
static inline void exec_elapsed_accumulate(uint32_t *seconds, uint16_t *rem_ms, float dt_s)
{
    if (!(dt_s > 0.0f) || dt_s > 3600.0f) return;
    uint32_t ms = (uint32_t)(dt_s * 1000.0f + 0.5f) + (uint32_t)*rem_ms;
    *seconds += ms / 1000u;
    *rem_ms = (uint16_t)(ms % 1000u);
}

/* One tick of a ramp segment: the shared target after the advance toward seg_target_c. seg_ramp_c_per_hr <= 0 is a step: the target arrives at once. While stretched_this_tick the
 * advance is the achievable one (ramp_assist_stretch_target_c, never faster than commanded, heating gap-capped by stretch_cap_c), otherwise the commanded rate. *reached is true when
 * the target arrives this tick (the result is then exactly seg_target_c). *rate_c_per_s is the signed rate actually driving the target this tick (the advance actually made while
 * stretched), meaningful only when !*reached. */
static inline float exec_ramp_step_target_c(float target_c, float seg_target_c, float seg_ramp_c_per_hr, bool stretched_this_tick, float stretch_rate_c_per_s,
                                            float stretch_cap_c, float dt_s, bool *reached, float *rate_c_per_s)
{
    *reached = true;
    *rate_c_per_s = 0.0f;
    if (seg_ramp_c_per_hr <= 0.0f) return seg_target_c;
    float direction = (seg_target_c >= target_c) ? 1.0f : -1.0f;
    float rate_c_per_hr = seg_ramp_c_per_hr;
    float new_target;
    if (stretched_this_tick) {
        new_target = ramp_assist_stretch_target_c(target_c, direction, stretch_rate_c_per_s, seg_ramp_c_per_hr / 3600.0f, dt_s, stretch_cap_c);
        rate_c_per_hr = fabsf(new_target - target_c) * 3600.0f / dt_s; /* the advance actually made, so feedforward and guard 1 see the real rise (a capped tick is 0) */
    } else {
        new_target = target_c + direction * rate_c_per_hr * (dt_s / 3600.0f);
    }
    *reached = (direction > 0.0f) ? (new_target >= seg_target_c) : (new_target <= seg_target_c);
    if (*reached) return seg_target_c;
    *rate_c_per_s = direction * rate_c_per_hr / 3600.0f;
    return new_target;
}
