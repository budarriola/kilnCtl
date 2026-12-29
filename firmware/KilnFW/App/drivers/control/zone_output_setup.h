#pragma once
/* ONESETUP: the one place that turns a zone's stored heater output settings (and, below, its guard settings) into the structs a run uses.
 * A firing (profile_executor_run.c, the mid-firing reload) and the relay phase of the all-zones autotune (autotune_engine_allzones_relay.c) call it, so the
 * two cannot differ. Header-only (static) so that every host program that links either caller needs no extra source file. */
#include <stdbool.h>
#include <stdint.h>
#include "heater_output.h"
#include "zones_config_accessors.h"
#ifdef _MSC_VER
#define ZONE_SETUP_NOINLINE /* cl.exe host tests: no GCC attribute syntax */
#else
#define ZONE_SETUP_NOINLINE __attribute__((noinline))
#endif

/* A stored 0 (or a failed read) means "the default": window, minimum on-time and minimum off-time of heater_output.h. */
static inline heater_output_cfg_t zone_heater_cfg_for_zone(uint8_t zi)
{
    float window_ms = 0.0f, min_on_ms = 0.0f, min_off_ms = 0.0f;
    (void)zones_config_get_heater_cfg(zi, &window_ms, &min_on_ms, &min_off_ms);
    return (heater_output_cfg_t){
        .window_ms = (window_ms > 0.0f) ? (uint32_t)window_ms : HEATER_DEFAULT_WINDOW_MS,
        .min_on_ms = (min_on_ms > 0.0f) ? (uint32_t)min_on_ms : HEATER_DEFAULT_MIN_ON_MS,
        .min_off_ms = (min_off_ms > 0.0f) ? (uint32_t)min_off_ms : HEATER_DEFAULT_MIN_OFF_MS,
    };
}

#include <string.h>
#include "thermal_guard.h"

/* A zone's guard configuration exactly as a firing builds it: limits, the eight thresholds, the five overrides, the arrival band, the sanity rate (0 = the
 * guard default). Raw pass-through otherwise: thermal_guard.c owns every 0 = default substitution. climb_window_floor_s is NOT set here: the caller knows
 * the plant model (see zone_guard_climb_floor_s below).
 * with_cross_zone_delta: guard 8's neighbour difference (0 = off). A firing passes true. The autotune relay phase passes false ON PURPOSE: its zones are driven
 * in alternating relay levels, so a difference between neighbours is expected there and would not be a fault. */
static ZONE_SETUP_NOINLINE void zone_guard_cfg_for_zone(uint8_t zi, bool with_cross_zone_delta, thermal_guard_cfg_t *out)
{
    float max_temp_c = 0.0f, min_temp_c = -20.0f, sanity_rate = 0.0f, cross_zone_delta_c = 0.0f;
    zones_config_get_temp_limits(zi, &max_temp_c, &min_temp_c);
    zones_config_get_sanity_rate(zi, &sanity_rate);
    if (with_cross_zone_delta) zones_config_get_cross_zone_delta(zi, &cross_zone_delta_c);
    float wd_window_s = 0.0f, wd_rate = 0.0f, off_settle_s = 0.0f, runaway_rate = 0.0f;
    float runaway_margin = 0.0f, drift_period_s = 0.0f, debounce_ticks = 0.0f, frozen_window_s = 0.0f;
    zones_config_get_guard_thresholds(zi, &wd_window_s, &wd_rate, &off_settle_s, &runaway_rate, &runaway_margin, &drift_period_s, &debounce_ticks, &frozen_window_s);
    float progress_duty_min = 0.0f, progress_window_s = 0.0f, drift_hysteresis_c = 0.0f, frozen_eps_c = 0.0f, cross_zone_period_s = 0.0f;
    zones_config_get_guard_extra(zi, &progress_duty_min, &progress_window_s, &drift_hysteresis_c, &frozen_eps_c, &cross_zone_period_s);
    float progress_band_c = 0.0f; /* this getter already substitutes its default */
    zones_config_get_progress_band_c(zi, &progress_band_c);
    memset(out, 0, sizeof(*out));
    out->max_temp_c = max_temp_c;
    out->min_temp_c = min_temp_c;
    out->sanity_rate_c_per_min = (sanity_rate > 0.0f) ? sanity_rate : THERMAL_GUARD_DEFAULT_SANITY_RATE_C_PER_MIN;
    out->wrong_dir_window_s = wd_window_s;
    out->wrong_dir_rate_c_per_min = wd_rate;
    out->off_settle_s = off_settle_s;
    out->runaway_rate_c_per_min = runaway_rate;
    out->runaway_margin_c = runaway_margin;
    out->drift_period_s = drift_period_s;
    out->sensor_fault_debounce_ticks = debounce_ticks;
    out->frozen_window_s = frozen_window_s;
    out->cross_zone_max_delta_c = cross_zone_delta_c; /* 0 = guard 8 off: the operator's own number, no invented default */
    out->cross_zone_period_s = cross_zone_period_s;
    out->progress_duty_min = progress_duty_min;
    out->progress_window_s = progress_window_s;
    out->drift_hysteresis_c = drift_hysteresis_c;
    out->frozen_eps_c = frozen_eps_c;
    out->progress_band_c = progress_band_c;
}
