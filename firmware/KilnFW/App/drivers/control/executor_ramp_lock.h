#pragma once
/* RULEHDR: the executor's ramp-lock decision for one zone, shared by executor_task_entry and the tests. Pure and inline. */
#include <math.h>
#include <stdbool.h>

/* Does this zone hold the ramp (the schedule waits for it)? An invalid reading holds it (it says nothing about direction). Otherwise only a zone COLDER than its own target by more
 * than the band holds it; a hotter zone does not (a frozen setpoint cannot cool it). A negative applied trim lowers the zone's own target. */
static inline bool exec_ramp_lock_zone_held(bool sensor_ok, float target_c, float trim_applied_c, float actual_c, float band_c)
{
    return !sensor_ok || ((target_c + fminf(trim_applied_c, 0.0f)) - actual_c) > band_c;
}
