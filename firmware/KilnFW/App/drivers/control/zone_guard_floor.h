#pragma once
/* ONESETUP N4: guard 1/2's climbing-window floor of one zone, the same for a firing and for the autotune relay phase. Own header: it needs only two getters. */
#include <stdbool.h>
#include <stdint.h>
#include "thermal_guard.h"
#include "zones_config_accessors.h"
#ifdef _MSC_VER
#define ZONE_SETUP_NOINLINE_F /* cl.exe host tests: no GCC attribute syntax */
#else
#define ZONE_SETUP_NOINLINE_F __attribute__((noinline))
#endif

/* Guard 1/2's climbing-window floor for a zone: the model floor (0 without a model) and, with a protection tube declared on the zone and no operator progress window, never
 * below the 600 s tube floor (thermal_guard_climb_window_floor_s). The one function for a firing (exec_guard_climb_floor_s) and the autotune relay phase. */
static ZONE_SETUP_NOINLINE_F float zone_guard_climb_floor_s(uint8_t zi, float tau_s, float dead_time_s, bool model_valid, float progress_window_s)
{
    float tube_tau_s = 0.0f;
    (void)zones_config_get_tc_sheath_tau(zi, &tube_tau_s);
    return thermal_guard_climb_window_floor_s(tau_s, dead_time_s, model_valid, tube_tau_s > 0.0f, progress_window_s);
}
