/* E3i: see profile_executor_at_boot_pi.h. */
#include "profile_executor_at_boot_pi.h"

#include <stdio.h>
#include <string.h>

#include "autotune_boot_pi_wire.h"

#if defined(_MSC_VER)
#define AT_BP_NOINLINE __declspec(noinline)
#else
#define AT_BP_NOINLINE __attribute__((noinline))
#endif

static bool at_bp_zone_max_c(uint8_t zi, float *out_max_c)
{
    float zone_min_c = 0.0f;
    *out_max_c = 0.0f;
    (void)zones_config_get_temp_limits(zi, out_max_c, &zone_min_c); /* same use as profile_executor_at_hold_now(): 0 = none */
    return *out_max_c > 0.0f;
}

bool at_bp_start_check(const profile_exec_at_cfg_t *cfg, uint32_t zone_mask, float ambient_c, char *err, size_t err_cap)
{
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!(zone_mask & (1u << zi)) || !profile_executor_zone_drives_run(zi) || !cfg->zone[zi].bootstrap) continue;
        float max_c = 0.0f;
        if (!at_bp_zone_max_c(zi, &max_c) || !boot_pi_args_ok(cfg->zone[zi].kp, max_c, ambient_c)) {
            if (err) snprintf(err, err_cap, "autotune run: zone %u has no valid max temperature for the bootstrap PI", (unsigned)zi + 1u);
            return false;
        }
        /* ATWIN H1: the heater timing must render a partial pulse, else the cold cap never closes the relay (guard 7 would end it after 30 min). */
        float win_ms = 0.0f, on_ms = 0.0f, off_ms = 0.0f;
        boot_pi_t probe;
        (void)boot_pi_init(&probe, 1.0f, 1000.0f, 20.0f);
        if (zones_config_get_heater_cfg(zi, &win_ms, &on_ms, &off_ms) &&
            !boot_pi_set_heater(&probe, (win_ms > 0.0f) ? (uint32_t)win_ms : HEATER_DEFAULT_WINDOW_MS, (on_ms > 0.0f) ? (uint32_t)on_ms : HEATER_DEFAULT_MIN_ON_MS,
                                (off_ms > 0.0f) ? (uint32_t)off_ms : HEATER_DEFAULT_MIN_OFF_MS)) {
            if (err) snprintf(err, err_cap, "autotune run: zone %u heater timing (window %.0f s, on %.0f s, off %.0f s) cannot give a short heat pulse. Lengthen the window or shorten the times on the zones page", (unsigned)zi + 1u, (double)win_ms / 1000.0, (double)on_ms / 1000.0, (double)off_ms / 1000.0);
            return false;
        }
    }
    return true;
}

void at_bp_run_init(const profile_exec_at_cfg_t *cfg, uint32_t zone_mask)
{
    memset(s_exec.at_bp, 0, sizeof(s_exec.at_bp));
    if (cfg == NULL) return;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        if (!(zone_mask & (1u << zi)) || !profile_executor_zone_drives_run(zi) || !cfg->zone[zi].bootstrap) continue;
        float max_c = 0.0f;
        (void)at_bp_zone_max_c(zi, &max_c);
        /* A refusal here cannot happen after at_bp_start_check(); if it did, the state is left refused: enabled, the cap
         * returns 0 duty (fail closed) and nothing accumulates. */
        (void)boot_pi_init(&s_exec.at_bp[zi].bp, cfg->zone[zi].kp, max_c, s_exec.ambient_c);
        boot_pi_set_expected_rate(&s_exec.at_bp[zi].bp, cfg->first_heat_rate_cpm);
        /* ATWIN H1: the cold cap is at least the smallest duty this zone's window renders (heater_cfg was set by the run loop above). */
        (void)boot_pi_set_heater(&s_exec.at_bp[zi].bp, s_exec.zones[zi].heater_cfg.window_ms, s_exec.zones[zi].heater_cfg.min_on_ms, s_exec.zones[zi].heater_cfg.min_off_ms);
        s_exec.at_bp[zi].enabled = true;
        /* The module owns a bootstrap zone's integral gain and range (Ti = BOOT_PI_TI_S until k' is known, range from the
         * kiln maximum): never trust the caller's ki / pid_range_c. Also what the E3g run-start override (and a reload)
         * reads, so the executor and sfe start the same. */
        zone_runtime_t *z = &s_exec.zones[zi];
        const float ki = cfg->zone[zi].kp / BOOT_PI_TI_S, range_c = boot_pi_range_c(max_c);
        s_exec.at_zone[zi].ki = ki;
        s_exec.at_zone[zi].pid_range_c = range_c;
        z->pid_cfg.ki = ki;
        z->pid_cfg.pid_range_c = range_c;
    }
}

AT_BP_NOINLINE void at_bp_pre_tick(zone_runtime_t *z, uint8_t zi, bool sensor_ok, float measured_dt_s)
{
    (void)measured_dt_s;
    if (zi >= MAX31856_CHANNEL_COUNT || !s_exec.at_bp[zi].enabled) return;
    /* The previous tick's applied relay state and commanded duty are still in z (this tick has not run yet), and z's
     * reading is the one that tick's heating produced: the same pairing sim_firing_eval makes after its plant step. An
     * invalid reading goes in as NaN (the module taints the block and skips the tick); a held ramp lock taints it too. */
    if (s_exec.at_bp[zi].primed) { /* l_meas is timed at AT_BP_NOMINAL_DT_S (the nominal tick, same as k') */
        const float q = (sensor_ok && z->actual_valid && !z->tc_held) ? z->actual_cal_c : NAN; /* tcdrop M2: a held sample is NaN to boot_pi (l_meas, k_est) */
        /* A1: measured temperature, not the lag-compensated control value */
        const unsigned r = at_bp_wire_tick(&s_exec.at_bp[zi].bp, z, zi, q, z->relay_commanded_on, z->duty,
                                           s_exec.ramp_lock_held, AT_BP_NOMINAL_DT_S, s_exec.ambient_c);
        if (r & BOOT_PI_R_GAINS) { /* the engine and a reload read the gains this run is using */
            s_exec.at_zone[zi].kp = z->pid_cfg.kp;
            s_exec.at_zone[zi].ki = z->pid_cfg.ki;
        }
    }
    s_exec.at_bp[zi].primed = true;
    if (!s_exec.dwelling) {
        const float r = fabsf(s_exec.target_rate_c_per_s);
        if (r > 0.0f) s_exec.at_bp[zi].ramp_rate_c_per_s = r; /* a ramp-lock stall zeroes the rate; keep the last real one */
        s_exec.at_bp[zi].unwound = false;
    } else if (!s_exec.at_bp[zi].unwound) {
        /* Ramp-to-hold only (sfe's rule): the segment being dwelt in must actually hold, once per dwell. A 0-minute dwell
         * between two ramps is a pass-through (no unwind, latch stays open); hold_now() turns the segment into the open
         * hold (huge dwell_min) mid-dwell and the unwind then fires on that very tick. */
        const bool real_hold = s_exec.segment_index < s_exec.profile.segment_count &&
                               s_exec.profile.segments[s_exec.segment_index].dwell_min > 0;
        if (real_hold) {
            s_exec.at_bp[zi].unwound = true;
            at_bp_wire_unwind(&s_exec.at_bp[zi].bp, z, s_exec.at_bp[zi].ramp_rate_c_per_s);
        }
    }
}

AT_BP_NOINLINE float at_bp_cap_duty(uint8_t zi, float duty)
{
    if (zi >= MAX31856_CHANNEL_COUNT || !s_exec.at_bp[zi].enabled) return duty;
    return boot_pi_cap_duty(&s_exec.at_bp[zi].bp, duty);
}

/* First-heat limit inside the heater window (the budget is otherwise enforced only at window boundaries). */
AT_BP_NOINLINE float at_bp_window_cap(uint8_t zi, float duty, uint32_t window_ms, uint32_t min_on_ms)
{
    if (zi >= MAX31856_CHANNEL_COUNT || !s_exec.at_bp[zi].enabled) return duty;
    return boot_pi_window_cap(&s_exec.at_bp[zi].bp, duty, (float)window_ms * 0.001f, (float)min_on_ms * 0.001f);
}
