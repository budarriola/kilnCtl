#pragma once
/* RULEHDR: the executor's per-zone approach-rate cap, one rule for the firing (executor_task_entry) and for the tests that used to retype it. Pure and inline: no state of its own,
 * no call level added to the executor task. */
#include <math.h>
#include <stdbool.h>

/* The zone's effective target for this tick. cap_c_per_hr <= 0 is "uncapped": the shared target, every tick. A non-finite stored value (first tick under a cap) snaps to the shared
 * target. Otherwise it moves toward the shared target by at most cap_c_per_hr * dt_s / 3600 in either direction; after a rule end (lowered) the cap never raises the base setpoint. */
static inline float exec_approach_cap_next_target_c(float effective_target_c, float shared_target_c, float cap_c_per_hr, float dt_s, bool lowered)
{
    if (cap_c_per_hr <= 0.0f) return shared_target_c;
    if (!isfinite(effective_target_c)) return shared_target_c;
    float max_step_c = cap_c_per_hr * (dt_s / 3600.0f);
    float delta_c = shared_target_c - effective_target_c;
    if (delta_c > max_step_c) {
        delta_c = max_step_c;
    } else if (delta_c < -max_step_c) {
        delta_c = -max_step_c;
    }
    if (lowered && delta_c > 0.0f) delta_c = 0.0f;
    return effective_target_c + delta_c;
}
