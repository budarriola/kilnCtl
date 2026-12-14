// sim_firing_eval.c -- see sim_firing_eval.h (S3, docs/AUTOTUNE_ALL_ZONES_PLAN.md sec 7.3).
//
// Links the production pid.c, heater_output.c, zone_coupling_solve.c, firing_score.c and
// profile_executor_feedforward.c. The zone_runtime_t / s_exec the FF code reads are the REAL ones
// (profile_executor_internal.h), so a layout change in the firmware cannot silently desync this harness the
// way a hand-copied stand-in struct can. This file defines s_exec and the few symbols profile_executor.c
// would supply (zones_config_* accessors, zone_model_at, coupling_at, PE_TAG, zone_commanded_setpoint_c).
//
// Control order per tick mirrors the firmware: readings for every zone are published into s_exec.zones[]
// first (plus the neighbour low-pass), then each zone runs taper -> zone_feedforward -> (bumpless re-seed on a
// neighbour-set change) -> pid_update_terms -> heater_output_duty, then relay lag, plant step, quantised read.

#include "sim_firing_eval.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "profile_executor_internal.h"

// ---- symbols profile_executor*.c / zones_config*.c normally provide ----------------------------------------
s_exec_state_t s_exec;
const char *PE_TAG = "sim_firing_eval";

static const sfe_cfg_t *g_cur = NULL; // run in progress (the fakes below read it)

bool zones_config_get_coupling(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (g_cur == NULL || zone_index >= SFE_MAX_ZONES) return false;
    memset(out_row, 0, sizeof(float) * MAX31856_CHANNEL_COUNT);
    for (int j = 0; j < g_cur->plant.zone_count && j < SFE_MAX_ZONES; j++) out_row[j] = g_cur->zone[zone_index].coupling_row[j];
    return true;
}

bool zones_config_get_coupling_diag_k_dc(uint8_t zone_index, float *out_k_dc)
{
    if (g_cur == NULL || zone_index >= SFE_MAX_ZONES) return false;
    // Same shape as sim_wide_temp_sweep.c: getter true, 0 == the field's own "never measured" value.
    *out_k_dc = g_cur->zone[zone_index].diag_measured ? g_cur->zone[zone_index].diag_k_dc : 0.0f;
    return true;
}

bool zone_model_at(uint8_t zone_index, float T_c, float *out_k_dc, float *out_tau_s, float *out_dead_time_s)
{
    (void)zone_index; (void)T_c; (void)out_k_dc; (void)out_tau_s; (void)out_dead_time_s;
    return false; // zone_load_model() is never called here: ff fields are set directly from sfe_zone_t
}

bool coupling_at(uint8_t zone_index, float T_c, float out_row[MAX31856_CHANNEL_COUNT])
{
    (void)T_c;
    // This is the row only the Phase-3b correction reads (the solve reads zones_config_get_coupling()).
    if (g_cur != NULL && !g_cur->use_phase3b) {
        memset(out_row, 0, sizeof(float) * MAX31856_CHANNEL_COUNT);
        return true;
    }
    return zones_config_get_coupling(zone_index, out_row);
}

bool zones_config_get_ease_off_window_mult(uint8_t zone_index, float *out_mult)
{
    (void)zone_index;
    *out_mult = ZONE_EASE_OFF_WINDOW_MULT_DEFAULT; // the firmware's sentinel default
    return false;
}

float zone_commanded_setpoint_c(const zone_runtime_t *z, uint8_t zi)
{
    (void)z; (void)zi;
    return s_exec.target_c; // no per-zone approach-rate cap in these runs
}

// ---- config helpers ----------------------------------------------------------------------------------------
void sfe_cfg_default(sfe_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->heater = (heater_output_cfg_t){ .window_ms = 60000, .min_on_ms = 10000, .min_off_ms = 2000 };
    cfg->relay_lag_s = 0.5f;
    cfg->dt_s = 1.0f;
    cfg->use_taper = true;
    cfg->use_phase3b = true;
    cfg->seed_on_membership = true;
    cfg->ramp_lock_band_c = PROFILE_EXECUTOR_RAMP_LOCK_BAND_C; // firmware default; auto-stretch is NOT modelled (see header)
    cfg->score_dead_time_s = 120.0f;
    cfg->score_tau_s = 600.0f;
    for (int i = 0; i < SFE_MAX_ZONES; i++) {
        cfg->zone[i].pid = (pid_cfg_t){ .kp = 0.0f, .ki = 0.0f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                                        .pid_range_c = PID_FUNCTIONAL_RANGE_C };
    }
}

void sfe_cfg_sweep_compat(sfe_cfg_t *cfg)
{
    cfg->use_taper = false;
    cfg->use_phase3b = false;
    cfg->seed_on_membership = false;
    cfg->ramp_lock_band_c = 0.0f; // the sweep has no ramp lock
}

void sfe_profile_standard(sfe_cfg_t *cfg, float peak_c)
{
    cfg->n_seg = 2;
    cfg->seg[0] = (sfe_seg_t){ .rate_c_per_hr = 150.0f, .target_c = 600.0f, .hold_s = 1800.0f };
    cfg->seg[1] = (sfe_seg_t){ .rate_c_per_hr = 300.0f, .target_c = peak_c, .hold_s = 900.0f };
}

void sfe_bootstrap_zone_ex(float max_temp_c, sfe_boot_variant_t v, sfe_zone_t *out)
{
    memset(out, 0, sizeof(*out));
    float span = max_temp_c - 20.0f;
    if (!(span > 1.0f)) span = 1.0f; // no divide by zero on a degenerate max temperature
    float kp = 1.0f / (0.1f * span);
    float range = PID_FUNCTIONAL_RANGE_C;
    if (v == SFE_BOOT_HIGH_KP) kp = 1.0f / PID_FUNCTIONAL_RANGE_C; // full duty at the range edge
    if (v == SFE_BOOT_WIDE_KP50 || v == SFE_BOOT_RESEED_KP50) kp = 1.0f / (0.04f * span);  // 0.0195 per C on 1300 C: full duty at a 51 C error
    if (v == SFE_BOOT_WIDE_KP25) kp = 1.0f / 25.0f;
    if (v == SFE_BOOT_WIDE_RANGE || v == SFE_BOOT_WIDE_KP50 || v == SFE_BOOT_WIDE_KP25) range = 10.0f * span;          // integral never cleared by the range gate
    out->pid = (pid_cfg_t){ .kp = kp, .ki = kp / 3600.0f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                            .pid_range_c = range };
}

void sfe_bootstrap_zone(float max_temp_c, sfe_zone_t *out)
{
    sfe_bootstrap_zone_ex(max_temp_c, SFE_BOOT_DEFAULT, out);
}

// ---- the run -----------------------------------------------------------------------------------------------
typedef struct {
    float t_start, t_end;   // seconds
    bool  ramp;
    float rate_c_per_s;     // signed; 0 on a hold
    float sp0, target;
    int   seg;
} phase_t;

#define SFE_MAX_PHASES (2 * SFE_MAX_SEGS)

static void apply_zone_to_runtime(zone_runtime_t *z, const sfe_zone_t *cz)
{
    z->pid_cfg = cz->pid;
    z->ff_enabled = cz->ff_enabled;
    z->ff_k_dc = cz->ff_enabled ? cz->ff_k_dc : 0.0f;
    z->ff_tau_s = cz->ff_enabled ? cz->ff_tau_s : 0.0f;
    z->ff_dead_time_s = cz->ff_enabled ? cz->ff_dead_time_s : 0.0f;
}

// Applies the checkpoint switch: second gain set, then the callback, then every zone's runtime state and a
// bumpless re-seed through the firmware's own seed_bumpless_with_ff() at the zone's last duty.
static void cp_apply(sfe_cfg_t *cfg, sfe_result_t *out, int nz, float wall_s, float sp, const float *reading,
                     const sfe_trace_view_t *view)
{
    out->cp_triggered = true;
    out->cp_time_s = wall_s;
    sfe_cp_info_t info = { .t_s = wall_s, .setpoint_c = sp, .zone_count = nz, .trace = *view };
    for (int i = 0; i < nz; i++) { info.reading_c[i] = reading[i]; out->cp_reading_c[i] = reading[i]; }
    if (cfg->cp.have_after) memcpy(cfg->zone, cfg->cp.after, sizeof(cfg->zone));
    if (cfg->cp.cb) cfg->cp.cb(cfg->cp.ctx, &info, cfg->zone);
    for (int i = 0; i < nz; i++) {
        zone_runtime_t *z = &s_exec.zones[i];
        apply_zone_to_runtime(z, &cfg->zone[i]);
        seed_bumpless_with_ff(z, (uint8_t)i, z->duty);
    }
}

bool sfe_run(const sfe_cfg_t *cfg_in, sfe_result_t *out)
{
    if (g_cur != NULL) return false; // not re-entrant
    memset(out, 0, sizeof(*out));
    out->first_infeasible_tick = -1;
    out->time_to_peak_s = -1.0f;
    out->settle_s = -1.0f;
    if (cfg_in->plant.zone_count < 1 || cfg_in->plant.zone_count > SFE_MAX_ZONES) return false;
    if (cfg_in->n_seg < 1 || cfg_in->n_seg > SFE_MAX_SEGS) return false;
    const int NZ = cfg_in->plant.zone_count;
    out->zone_count = NZ;

    // Live copy: the checkpoint hook edits the zones, never the caller's cfg.
    sfe_cfg_t cfg = *cfg_in;
    g_cur = &cfg;
    const float dt_s = (cfg.dt_s > 0.0f) ? cfg.dt_s : 1.0f;
    const uint32_t dt_ms = (uint32_t)(dt_s * 1000.0f + 0.5f);
    heater_output_cfg_t hcfg = cfg.heater;
    if (hcfg.window_ms == 0) hcfg = (heater_output_cfg_t){ .window_ms = 60000, .min_on_ms = 10000, .min_off_ms = 2000 };

    const float ambient_c = cfg.plant.zone[0].plant.ambient_c;
    out->ambient_c = ambient_c;

    // ---- phases ----
    phase_t ph[SFE_MAX_PHASES];
    int nph = 0;
    float t_cursor = 0.0f, sp0 = ambient_c;
    for (int s = 0; s < cfg.n_seg; s++) {
        const sfe_seg_t *sg = &cfg.seg[s];
        if (!(sg->rate_c_per_hr > 0.0f)) { g_cur = NULL; return false; }
        float rate = sg->rate_c_per_hr / 3600.0f;
        if (sg->target_c < sp0) rate = -rate;
        float dur = (sg->target_c - sp0) / rate;
        if (dur > 0.0f) {
            ph[nph++] = (phase_t){ .t_start = t_cursor, .t_end = t_cursor + dur, .ramp = true, .rate_c_per_s = rate,
                                    .sp0 = sp0, .target = sg->target_c, .seg = s };
            t_cursor += dur;
        }
        if (sg->hold_s > 0.0f) {
            ph[nph++] = (phase_t){ .t_start = t_cursor, .t_end = t_cursor + sg->hold_s, .ramp = false, .rate_c_per_s = 0.0f,
                                    .sp0 = sg->target_c, .target = sg->target_c, .seg = s };
            t_cursor += sg->hold_s;
        }
        sp0 = sg->target_c;
        if (sg->target_c > out->peak_target_c) out->peak_target_c = sg->target_c;
    }
    if (nph == 0 || nph > (int)PROFILE_MAX_SEGMENTS) { g_cur = NULL; return false; }
    const long total_sched = (long)(t_cursor / dt_s); // schedule ticks; wall ticks exceed it only while ramp-locked
    const long max_ticks = (cfg.ramp_lock_band_c > 0.0f) ? 3 * total_sched + 1000 : total_sched;
    long sched_ticks = 0;
    bool timed_out = false;

    // ---- plant and controllers ----
    sim_kiln_cfg_t pcfg = cfg.plant;
    sim_kiln_state_t sim;
    sim_kiln_reset(&sim, &pcfg);
    sim_relay_lag_t lag[SFE_MAX_ZONES];
    heater_output_state_t hs[SFE_MAX_ZONES];
    memset(lag, 0, sizeof(lag));
    for (int i = 0; i < SFE_MAX_ZONES; i++) heater_output_reset(&hs[i]);

    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.ambient_c = ambient_c;
    for (int i = 0; i < NZ; i++) {
        zone_runtime_t *z = &s_exec.zones[i];
        z->active = true;
        z->actual_valid = true;
        z->actual_c = ambient_c;
        z->control_mode = ZONE_CONTROL_MODE_PID;
        z->faulted = false;
        z->heat_blocked = false;
        apply_zone_to_runtime(z, &cfg.zone[i]);
        pid_reset(&z->pid_state);
    }
    // zones past NZ stay inactive: they never qualify as FF neighbours.

    float last_reading[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) last_reading[i] = ambient_c;
    bool prev_cmd[SFE_MAX_ZONES] = { false, false, false };
    bool relay_state[SFE_MAX_ZONES] = { false, false, false };
    float duty_out[SFE_MAX_ZONES] = { 0, 0, 0 };
    float sp_arr[SFE_MAX_ZONES];

    // ---- metrics state ----
    double ramp_sumsq[SFE_MAX_ZONES] = { 0 };
    long ramp_n = 0;
    int cur_phase = -1;
    float hold_start_s = 0.0f, hold_len_s = 0.0f;
    float hold_entry_max[SFE_MAX_ZONES] = { 0 };
    float last_out_s = -1.0f; bool outside_at_end = false; bool hold_any_out = false;
    bool cp_done = false;
    float ema_read[SFE_MAX_ZONES], ema_err[SFE_MAX_ZONES];
    for (int i = 0; i < SFE_MAX_ZONES; i++) { ema_read[i] = ambient_c; ema_err[i] = 0.0f; }
    const float ema_a = dt_s / (SFE_SMOOTH_TAU_S + dt_s);

    firing_score_cfg_t fcfg = { .band_c = 10.0f };
    firing_score_seg_t fseg[SFE_MAX_ZONES];
    bool captured[SFE_MAX_ZONES] = { false, false, false };
    bool fseg_open = false;

    // whole-run trace for the checkpoint callback (and so a hold-end fit has the data)
    const size_t tr_cap = (size_t)max_ticks + 2;
    float *tr_t = (float *)malloc(tr_cap * sizeof(float));
    float *tr_sp = (float *)malloc(tr_cap * sizeof(float));
    float *tr_rd[SFE_MAX_ZONES], *tr_du[SFE_MAX_ZONES];
    bool tr_ok = (tr_t != NULL && tr_sp != NULL);
    for (int i = 0; i < SFE_MAX_ZONES; i++) {
        tr_rd[i] = (float *)malloc(tr_cap * sizeof(float));
        tr_du[i] = (float *)malloc(tr_cap * sizeof(float));
        if (tr_rd[i] == NULL || tr_du[i] == NULL) tr_ok = false;
    }
    bool locked_prev = false;
    bool was_out[SFE_MAX_ZONES] = { false, false, false };
    long cp_hold_begin = -1;
    if (!tr_ok) {
        free(tr_t); free(tr_sp);
        for (int i = 0; i < SFE_MAX_ZONES; i++) { free(tr_rd[i]); free(tr_du[i]); }
        g_cur = NULL;
        return false;
    }

    long t = 0;
    for (; ; t++) {
        if (sched_ticks >= total_sched) break;
        if (t >= max_ticks) { timed_out = true; break; }
        const float tt = (float)sched_ticks * dt_s;   // schedule time; == wall time unless ramp-locked
        const float wall_s = (float)(t + 1) * dt_s;
        int p = nph - 1;
        for (int k = 0; k < nph; k++) if (tt < ph[k].t_end) { p = k; break; }
        const phase_t *P = &ph[p];
        const bool in_ramp = P->ramp && (tt < P->t_end);

        // phase change: close/open the scoring segments and hold bookkeeping
        if (p != cur_phase) {
            if (fseg_open) {
                for (int i = 0; i < NZ; i++) firing_score_set_finish_segment(&out->score, &fseg[i]);
            }
            if (cur_phase >= 0 && !ph[cur_phase].ramp) {
                // finished a hold: record entry overshoot and the settle verdict for it (last hold wins)
                for (int i = 0; i < NZ; i++) {
                    if (hold_entry_max[i] > out->entry_overshoot_c[i]) out->entry_overshoot_c[i] = hold_entry_max[i];
                    out->final_entry_overshoot_c[i] = hold_entry_max[i];
                }
                out->settle_s = hold_any_out ? (outside_at_end ? -1.0f : (last_out_s - hold_start_s) + dt_s) : 0.0f;
            }
            if (cfg.cp.enabled && !cp_done && cfg.cp.trigger == SFE_CP_END_OF_HOLD && cur_phase >= 0 &&
                !ph[cur_phase].ramp && ph[cur_phase].seg == cfg.cp.hold_seg) {
                cp_done = true;
                sfe_trace_view_t view = { .n = t, .t_s = tr_t, .setpoint_c = tr_sp, .hold_begin = cp_hold_begin };
                for (int i = 0; i < SFE_MAX_ZONES; i++) { view.reading_c[i] = tr_rd[i]; view.duty[i] = tr_du[i]; }
                cp_apply(&cfg, out, NZ, (float)t * dt_s, s_exec.target_c, last_reading, &view);
            }
            cur_phase = p;
            if (!P->ramp && P->seg == cfg.cp.hold_seg) cp_hold_begin = t;
            s_exec.segment_index = (uint8_t)p;
            s_exec.profile.segments[p].target_c = P->target;
            for (int i = 0; i < NZ; i++) {
                float rate_hr = P->ramp ? fabsf(P->rate_c_per_s) * 3600.0f : 0.0f;
                float mean_target = P->ramp ? 0.5f * (P->sp0 + P->target) : P->target;
                firing_score_seg_begin(&fseg[i], &fcfg, (uint8_t)i, rate_hr, mean_target, cfg.score_dead_time_s, cfg.score_tau_s);
            }
            fseg_open = true;
            if (!P->ramp) {
                hold_start_s = P->t_start;
                hold_len_s = P->t_end - P->t_start;
                for (int i = 0; i < SFE_MAX_ZONES; i++) hold_entry_max[i] = -1.0e9f;
                last_out_s = -1.0f; outside_at_end = false; hold_any_out = false;
            }
        }

        float sp = in_ramp ? (P->sp0 + P->rate_c_per_s * (tt - P->t_start)) : P->target;
        // The firmware zeroes the FF rate on every tick the ramp lock holds the schedule (profile_executor.c).
        float rate_now = (in_ramp && !locked_prev) ? P->rate_c_per_s : 0.0f;
        s_exec.target_c = sp;
        s_exec.target_rate_c_per_s = rate_now;
        s_exec.dwelling = !in_ramp;
        for (int i = 0; i < NZ; i++) sp_arr[i] = sp;

        // Stage 1: publish every zone's reading (and the neighbour low-pass) before any zone's FF runs.
        for (int i = 0; i < NZ; i++) {
            s_exec.zones[i].actual_c = last_reading[i];
            s_exec.zones[i].actual_valid = true;
            if (cfg.use_phase3b) coupling_filter_tick(&s_exec.zones[i], true, dt_s);
        }

        // Stage 2: per-zone FF + PID + relay.
        bool infeasible_this_tick = false;
        bool relay_cmd[SFE_MAX_ZONES] = { false, false, false };
        for (int i = 0; i < NZ; i++) {
            zone_runtime_t *z = &s_exec.zones[i];
            float ff_rate = rate_now;
            if (cfg.use_taper && !s_exec.dwelling && ff_rate != 0.0f) {
                ff_rate = zone_taper_climb_rate(z, (uint8_t)i, sp, ff_rate, P->target);
                if (ff_rate != rate_now) out->taper_ticks++;
            }
            float ff_hold = 0.0f;
            float u_ff = zone_feedforward(z, (uint8_t)i, sp, ff_rate, &ff_hold);
            if (z->ff_hold_infeasible || z->ff_climb_infeasible) {
                infeasible_this_tick = true;
                if (out->first_infeasible_tick < 0) out->first_infeasible_tick = t;
            }
            if (z->ff_hold_used_matrix) out->matrix_ticks[i]++;
            out->ff_used_matrix[i] = z->ff_hold_used_matrix;
            out->ff_hold_reason[i] = z->ff_hold_reason;
            out->last_ff_hold[i] = ff_hold;
            out->last_ff_climb[i] = z->duty_breakdown.ff_climb;
            if (fabsf(z->duty_breakdown.coupling_correction) > 0.0f) out->phase3b_ticks++;
            if (locked_prev && fabsf(z->duty_breakdown.ff_climb) > 0.0f) out->locked_ff_climb_ticks++;
            {
                bool out_now = fabsf(sp - z->actual_c) > z->pid_cfg.pid_range_c;
                if (cfg.reseed_on_range_reentry && was_out[i] && !out_now) {
                    seed_bumpless_with_ff(z, (uint8_t)i, z->duty);
                    out->range_reseeds++;
                    u_ff = zone_feedforward(z, (uint8_t)i, sp, ff_rate, &ff_hold);
                }
                was_out[i] = out_now;
            }
            if (cfg.seed_on_membership && z->ff_membership_changed) {
                out->membership_reseeds++;
                pid_seed_bumpless(&z->pid_state, &z->pid_cfg, sp, z->actual_c, z->duty, u_ff, ff_hold);
            }
            float duty = pid_update_terms(&z->pid_state, &z->pid_cfg, sp, z->actual_c, dt_s, u_ff, ff_hold, NULL);
            z->duty = duty;
            duty_out[i] = duty;
            relay_cmd[i] = heater_output_duty(&hs[i], &hcfg, duty, dt_ms);
            if (relay_cmd[i] && !prev_cmd[i]) { out->relay_cycles++; out->relay_cycles_zone[i]++; }
            prev_cmd[i] = relay_cmd[i];
        }
        if (infeasible_this_tick) out->infeasible_ticks++;

        // Stage 3: relay lag, plant.
        float sim_duty[SFE_MAX_ZONES] = { 0, 0, 0 };
        for (int i = 0; i < NZ; i++) {
            relay_state[i] = sim_relay_lag_step(&lag[i], relay_cmd[i], cfg.relay_lag_s, dt_s);
            sim_duty[i] = relay_state[i] ? 1.0f : 0.0f;
            if (relay_state[i]) out->energy_kwh += (double)cfg.plant.zone[i].plant.heater_power_w * (double)dt_s / 3.6e6;
        }
        sim_kiln_step(&sim, &pcfg, sim_duty, dt_s);

        // Stage 4: readings (quantised) and every metric, all on the readings.
        float rmax = -1.0e9f, rmin = 1.0e9f;
        bool all_at_peak = true;
        for (int i = 0; i < NZ; i++) {
            float q = sim_max31856_quantize_tc(sim_kiln_reading_c(&sim, &pcfg, i));
            float rate_c_per_min = fabsf(q - last_reading[i]) / dt_s * 60.0f;
            if (rate_c_per_min > out->max_rate_c_per_min) out->max_rate_c_per_min = rate_c_per_min;
            last_reading[i] = q;
            float err = q - sp;
            if (q > out->max_reading_c[i] || t == 0) out->max_reading_c[i] = q;
            if (err > out->max_over_setpoint_c) out->max_over_setpoint_c = err;
            if (-err > out->max_under_setpoint_c) out->max_under_setpoint_c = -err;
            if (in_ramp) {
                if (fabsf(err) > out->ramp_max_err_c[i]) out->ramp_max_err_c[i] = fabsf(err);
                ramp_sumsq[i] += (double)err * (double)err;
            }
            if (sp < 150.0f && err > out->low_t_overshoot_c[i]) out->low_t_overshoot_c[i] = err;
            if (q > rmax) rmax = q;
            if (q < rmin) rmin = q;
            ema_read[i] += ema_a * (q - ema_read[i]);
            ema_err[i] += ema_a * (err - ema_err[i]);
            if (ema_err[i] > out->max_over_smoothed_c) out->max_over_smoothed_c = ema_err[i];
            if (-ema_err[i] > out->max_under_smoothed_c) out->max_under_smoothed_c = -ema_err[i];
            if (fabsf(ema_read[i] - out->peak_target_c) > SFE_SETTLE_BAND_C) all_at_peak = false;
            if (!P->ramp) {
                float tin = tt - hold_start_s;
                if (tin < fminf(hold_len_s, 1200.0f) && err > hold_entry_max[i]) hold_entry_max[i] = err;
                if (fabsf(err) > SFE_SETTLE_BAND_C) { last_out_s = tt; hold_any_out = true; }
            }
            firing_score_seg_tick(&fseg[i], &captured[i], sp, q, duty_out[i] >= 0.98f, dt_s);
            sp_arr[i] = sp;
        }
        if (in_ramp) ramp_n++;
        float spread = rmax - rmin;
        if (NZ > 1) {
            if (in_ramp && spread > out->ramp_spread_max_c) out->ramp_spread_max_c = spread;
            if (!P->ramp && (tt - hold_start_s) >= 0.5f * hold_len_s && spread > out->hold_spread_max_c) out->hold_spread_max_c = spread;
        }
        if (!P->ramp) {
            outside_at_end = false;
            for (int i = 0; i < NZ; i++) if (fabsf(last_reading[i] - sp) > SFE_SETTLE_BAND_C) outside_at_end = true;
        }
        if (all_at_peak && !out->reached_peak) { out->reached_peak = true; out->time_to_peak_s = wall_s; }

        // Trace of the run so far (appended before the checkpoint check so the hook sees this tick too).
        tr_t[t] = wall_s; tr_sp[t] = sp;
        for (int i = 0; i < SFE_MAX_ZONES; i++) { tr_rd[i][t] = (i < NZ) ? last_reading[i] : 0.0f; tr_du[i][t] = (i < NZ) ? duty_out[i] : 0.0f; }

        // Checkpoint gain switch, SFE_CP_ON_REACH: the first tick the mean reading reaches T_cp.
        if (cfg.cp.enabled && !cp_done && cfg.cp.trigger == SFE_CP_ON_REACH) {
            float mean = 0.0f;
            for (int i = 0; i < NZ; i++) mean += last_reading[i];
            mean /= (float)NZ;
            if (mean >= cfg.cp.t_cp_c) {
                cp_done = true;
                sfe_trace_view_t view = { .n = t + 1, .t_s = tr_t, .setpoint_c = tr_sp, .hold_begin = -1 };
                for (int i = 0; i < SFE_MAX_ZONES; i++) { view.reading_c[i] = tr_rd[i]; view.duty[i] = tr_du[i]; }
                cp_apply(&cfg, out, NZ, wall_s, sp, last_reading, &view);
            }
        }

        if (cfg.trace) cfg.trace(cfg.trace_ctx, wall_s, sp_arr, last_reading, duty_out, relay_state);

        // Ramp lock (profile_executor.c, ONE-SIDED): while any zone reads more than the band BELOW the setpoint,
        // the schedule does not advance this tick (the setpoint holds); dwells are never locked.
        bool locked = false;
        if (in_ramp && cfg.ramp_lock_band_c > 0.0f) {
            for (int i = 0; i < NZ; i++) if ((sp - last_reading[i]) > cfg.ramp_lock_band_c) locked = true;
        }
        locked_prev = locked;
        if (locked) out->ramp_lock_s += dt_s; else sched_ticks++;
    }
    free(tr_t); free(tr_sp);
    for (int i = 0; i < SFE_MAX_ZONES; i++) { free(tr_rd[i]); free(tr_du[i]); }
    out->ticks = t;
    out->total_s = (float)t * dt_s;
    out->timed_out = timed_out;

    // close the final segment and hold
    if (fseg_open) for (int i = 0; i < NZ; i++) firing_score_set_finish_segment(&out->score, &fseg[i]);
    if (cur_phase >= 0 && !ph[cur_phase].ramp) {
        for (int i = 0; i < NZ; i++) {
            if (hold_entry_max[i] > out->entry_overshoot_c[i]) out->entry_overshoot_c[i] = hold_entry_max[i];
            out->final_entry_overshoot_c[i] = hold_entry_max[i];
        }
        out->settle_s = hold_any_out ? (outside_at_end ? -1.0f : (last_out_s - hold_start_s) + dt_s) : 0.0f;
    }
    for (int i = 0; i < NZ; i++) {
        out->dwell_offset_c[i] = s_exec.target_c - last_reading[i];
        out->ramp_rms_c[i] = (ramp_n > 0) ? (float)sqrt(ramp_sumsq[i] / (double)ramp_n) : 0.0f;
    }
    for (int i = 0; i < NZ; i++) out->final_smoothed_err_c[i] = ema_err[i];
    out->plant_substep_capped = sim.substep_capped;
    g_cur = NULL;
    return true;
}
