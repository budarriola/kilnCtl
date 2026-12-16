#include "autotune_engine_internal.h"
#include "backup_restore_state.h" /* backup_import_restore_in_flight() */
#include "danger_mode.h"          /* danger_mode_blocks_start() */

/* All-zones (M1) hand-over and relay drive, E3o (docs/AUTOTUNE_ALL_ZONES_PLAN.md "E3 split", plan section 2.1 step 4).
 *
 * After the dwell the executor is stopped (profile_executor_at_stop_for_handover: relays off, no fault, the board lock stays set) and the engine
 * claims every tuned zone within AZ_HANDOVER_MAX_S, the same claims a single-zone run takes (per-zone and whole-board heat claims, the relay
 * owner, K4) minus the rested check, which does not apply (the kiln is at T_test and has been held there). A zone that cannot be claimed in time
 * ends the run with the Quick result (the dwell's K_i, w_i): flag RELAY_BLOCKED.
 *
 * The relay is a bang-bang on the common input u_c = u_hold +- d (aaz_relay_levels, centred on the MEASURED hold, zone i drives w_i u_c), switching
 * on the MEAN reading against T_test +- h (h >= 3 sigma of that reading in the dwell). Every zone renders its duty through its own heater_output
 * window, the windows offset by the CUMULATIVE duty of the zones before it (heater_output_seed_phase, Q14), so with a max_simultaneous_relays cap
 * the on-intervals never overlap past the cap; d is limited so that the sum of the high-level duties fits the cap and the relay is skipped below 0.1.
 * All tuned relays are written in ONE relay-mask command per 1 Hz tick; an excluded zone's relay is never in the mask. Per tick, per zone: the
 * relay_authority block, then the zone's own thermal_guard state (s_at.zr[zone]). Every exit goes through az_finish (which releases here). The
 * relay's 10 s samples (mean reading, common delivered duty, zone readings, zone delivered duties) are kept in w->rl_store for the E3p fit.
 * Runs on the engine task with no lock held; every helper is its own noinline frame (the engine task's stack ceiling). */

#ifndef AZ_NOINLINE
#if defined(_MSC_VER)
#define AZ_NOINLINE
#else
#define AZ_NOINLINE __attribute__((noinline))
#endif
#endif

/* ---- eligibility and sizing ---------------------------------------------------------------------------------- */

/* The levels at half amplitude d (already clamped to rl_dmax by the caller) into the float stores. */
static AZ_NOINLINE bool az_rl_levels(az_ws_t *w, double d)
{
    double wd[AAZ_MAX_ZONES];
    for (uint8_t k = 0; k < w->nz; k++) wd[k] = (double)w->rl_w[k];
    if (!aaz_relay_levels((double)w->rl_uhold, wd, (int)w->nz, d, &w->rl_lv)) return false;
    w->rl_d = (float)w->rl_lv.d;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->rl_hi_u[k] = (float)w->rl_lv.u_hi[k];
        w->rl_lo_u[k] = (float)w->rl_lv.u_lo[k];
    }
    return true;
}

/* d_max: the plan's d_max (every branch in [0,1]) limited by the load cap (Q14): the sum of the high-level duties must fit under
 * max_simultaneous_relays, so d <= cap / sum(w) - u_hold. Below AAZ_RELAY_MIN_D the relay is skipped. */
static AZ_NOINLINE bool az_rl_size(az_ws_t *w)
{
    double sum = 0.0, wsum = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!w->dz_ok[k] || !(w->dz_uinf[k] > 0.0) || !isfinite(w->dz_uinf[k]) || !(w->dw_w[k] > 0.0) || !isfinite(w->dw_w[k])) return false;
        sum += w->dz_uinf[k];
        w->rl_w[k] = (float)w->dw_w[k];
        wsum += w->dw_w[k];
    }
    w->rl_uhold = (float)(sum / (double)w->nz);
    if (!az_rl_levels(w, (double)AAZ_RELAY_MIN_D)) return false;
    double dmax = w->rl_lv.d_max;
    const uint8_t cap = zones_config_get_max_simultaneous_relays();
    if (cap > 0u) {
        const double dcap = (double)cap / wsum - (double)w->rl_uhold;
        if (dcap < dmax) dmax = dcap;
    }
    if (!(dmax >= (double)AAZ_RELAY_MIN_D)) return false;
    w->rl_dmax = (float)dmax;
    return az_rl_levels(w, (double)AAZ_RELAY_MIN_D);
}

/* h = 3 sigma of the mean reading over the last 10 min of the dwell (robust first-difference sigma), floored. False when it cannot be measured. */
static AZ_NOINLINE bool az_rl_noise(az_ws_t *w)
{
    if (w->cw_n < AZ_WIN_N) return false;
    for (uint16_t j = 0; j < AZ_WIN_N; j++) {
        const uint16_t src = (uint16_t)((w->cw_pos + j) % AZ_WIN_N); /* oldest first */
        double m = 0.0;
        for (uint8_t k = 0; k < w->nz; k++) m += (double)w->cw_t[k][src];
        w->dwd[j] = m / (double)w->nz;
    }
    const double s = aaz_robust_sigma(w->dwd, (int)AZ_WIN_N, w->dwd + AZ_WIN_N);
    if (!isfinite(s)) return false;
    const float h = 3.0f * (float)s;
    w->rl_h = h > AZ_RELAY_H_FLOOR_C ? h : AZ_RELAY_H_FLOOR_C;
    return true;
}

bool az_relay_begin(az_ws_t *w)
{
    if (!AZ_RELAY_ENABLED()) return false;
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    if (w->cap_fin || !(w->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) || !w->dwell_valid) return false; /* no dwell result to centre the relay on */
    const float span = w->kiln_max_c - w->t_amb_c;
    float margin = AZ_RELAY_MARGIN_C;
    if (AZ_RELAY_MARGIN_SPAN_FRAC * span < margin) margin = AZ_RELAY_MARGIN_SPAN_FRAC * span; /* small spans: 0.25 of the span */
    if (!(w->kiln_max_c > 0.0f) || !(w->t_test_c <= w->kiln_max_c - margin)) return false;
    if (!az_rl_size(w) || !az_rl_noise(w)) return false;
    w->flags &= ~AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    w->rl_margin_c = margin;
    w->rl_a = 0.0f;
    w->rl_k4 = false;
    w->rl_fin = false;
    /* guard 1's climb window is floored at dead time + tau like the executor's (dead time is not measured here: 0) */
    w->rl_climb_floor_s = thermal_guard_derive_climb_window_floor_s(w->tau_climb_s, 0.0f, w->tau_climb_s > 0.0f);
    w->ph = AZ_P_RELAY;
    w->rl_st = AZ_RL_STOP;
    w->hold_refused = 0u; /* counts the refused executor stops from here */
    w->rl_hi = true;
    w->rl_edges = 1u; /* the relay start is the first rising edge */
    w->rl_pmin = w->rl_pmax = w->t_test_c;
    return true;
}

/* ---- claims -------------------------------------------------------------------------------------------------- */

/* One zone's claim, the same checks a single-zone run makes at its commit (autotune_begin_run_locked) apart from the rested check. */
/* 0 = claimed, 1 = refused (retried until the hand-over limit), 2 = the zone is latched (a guard trip survived the stop: the run is ABORTED). */
static AZ_NOINLINE int az_rl_claim_one(az_ws_t *w, uint8_t k, const char **why)
{
    const uint8_t zi = w->zi[k];
    const uint8_t bit = (uint8_t)(1u << zi);
    uint8_t rmask = 0u;
    if (!zones_config_get_relay_mask(zi, &rmask) || rmask == 0u) {
        *why = "no relay assigned";
        return 1;
    }
    if (relay_authority_zone_latched_blocked(zi)) {
        *why = "blocked by a guard trip";
        return 2;
    }
    if (!relay_authority_zone_claim_begin(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE, bit, NULL)) {
        *why = "another claimant holds it";
        return 1;
    }
    relay_authority_claim_mask(rmask, RELAY_OWNER_AUTOTUNE);
    return 0;
}

/* The whole-board claim and the second looks (update, restore, danger mode, factory reset, config change), then K4. */
static AZ_NOINLINE bool az_rl_claim_board(az_ws_t *w, const char **why)
{
    if (!relay_authority_heat_zone_claim_begin(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE)) {
        *why = "a zone current sweep is running";
        return false;
    }
    w->rl_heat = true;
    if (ota_http_heat_blocked_by_update(w->rl_scratch, sizeof(w->rl_scratch))) {
        *why = "an update is in progress";
        return false;
    }
    if (backup_import_restore_in_flight()) {
        *why = "a backup restore started";
        return false;
    }
    if (danger_mode_blocks_start()) {
        *why = "danger mode opened";
        return false;
    }
    if (relay_authority_reset_in_flight()) {
        *why = "a factory reset is in progress";
        return false;
    }
    if (zones_config_changed_since(w->rl_gen)) {
        *why = "the zones configuration changed";
        return false;
    }
    return true; /* K4 was taken before the stop (az_rl_stop): a down link is relay_authority_on_blocked's refusal, per tick */
}

/* The zone's guard configuration and heater window, built like a single-zone relay run builds them (autotune_begin_run_locked), the window
 * seeded at the CUMULATIVE duty offset: zone k's on-interval starts where the previous zones' high-level on-times end (Q14). */
static AZ_NOINLINE void az_rl_zone_setup(az_ws_t *w, uint8_t k, double cum_before)
{
    const uint8_t zi = w->zi[k];
    at_zone_rt_t *zr = &s_at.zr[zi];
    float window_ms = 0.0f, min_on_ms = 0.0f, min_off_ms = 0.0f;
    zones_config_get_heater_cfg(zi, &window_ms, &min_on_ms, &min_off_ms);
    zr->heater_cfg.window_ms = (window_ms > 0.0f) ? (uint32_t)window_ms : HEATER_WINDOW_MS;
    zr->heater_cfg.min_on_ms = (min_on_ms > 0.0f) ? (uint32_t)min_on_ms : HEATER_MIN_ON_MS;
    zr->heater_cfg.min_off_ms = (min_off_ms > 0.0f) ? (uint32_t)min_off_ms : HEATER_MIN_OFF_MS;
    heater_output_reset(&zr->heater_state);
    {
        /* k' of the dwell, else of the checkpoint, else the bootstrap's; 0 = unknown (the observed per-window swing is used then) */
        double kp = (isfinite(w->dw_kp[k]) && w->dw_kp[k] > 0.0) ? w->dw_kp[k] : 0.0;
        if (!(kp > 0.0) && isfinite(w->kp_use[k]) && w->kp_use[k] > 0.0) kp = w->kp_use[k];
        if (!(kp > 0.0) && isfinite(w->snap.zone[zi].kprime_c_per_s) && w->snap.zone[zi].kprime_c_per_s > 0.0f) kp = (double)w->snap.zone[zi].kprime_c_per_s;
        w->rl_zmin[k] = 1e9f;
        w->rl_zmax[k] = -1e9f;
        w->rl_obs[k] = 0.0f;
        w->rl_ext[k] = (float)(kp * (double)w->rl_w[k] * ((double)w->rl_uhold + (double)w->rl_dmax) * (double)zr->heater_cfg.window_ms / 1000.0);
    }
    const double frac = cum_before - floor(cum_before);
    const uint32_t wms = zr->heater_cfg.window_ms;
    const uint32_t start_ms = (uint32_t)(frac * (double)wms + 0.5);
    heater_output_seed_phase(&zr->heater_state, wms, (wms - start_ms % wms) % wms); /* the first window is cut so the on-time starts at start_ms */

    float max_temp_c = 0.0f, min_temp_c = -20.0f, sanity_rate = 0.0f;
    zones_config_get_temp_limits(zi, &max_temp_c, &min_temp_c);
    zones_config_get_sanity_rate(zi, &sanity_rate);
    float wd_window_s = 0.0f, wd_rate = 0.0f, off_settle_s = 0.0f, runaway_rate = 0.0f;
    float runaway_margin = 0.0f, drift_period_s = 0.0f, debounce_ticks = 0.0f, frozen_window_s = 0.0f;
    zones_config_get_guard_thresholds(zi, &wd_window_s, &wd_rate, &off_settle_s, &runaway_rate, &runaway_margin, &drift_period_s,
                                      &debounce_ticks, &frozen_window_s);
    float progress_band_c = 0.0f;
    zones_config_get_progress_band_c(zi, &progress_band_c);
    memset(&zr->guard_cfg, 0, sizeof(zr->guard_cfg));
    thermal_guard_cfg_t *gc = &zr->guard_cfg;
    gc->max_temp_c = max_temp_c;
    gc->min_temp_c = min_temp_c;
    gc->sanity_rate_c_per_min = (sanity_rate > 0.0f) ? sanity_rate : PROFILE_EXECUTOR_DEFAULT_SANITY_RATE_C_PER_MIN;
    gc->wrong_dir_window_s = wd_window_s;
    gc->wrong_dir_rate_c_per_min = wd_rate;
    gc->off_settle_s = off_settle_s;
    gc->runaway_rate_c_per_min = runaway_rate;
    gc->runaway_margin_c = runaway_margin;
    gc->drift_period_s = drift_period_s;
    gc->sensor_fault_debounce_ticks = debounce_ticks;
    gc->frozen_window_s = frozen_window_s;
    gc->progress_band_c = progress_band_c;
    gc->climb_window_floor_s = w->rl_climb_floor_s;
    zr->guard_cfg.progress_duty_min = AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST; /* the low branch sits under the stock 0.5 (single-zone relay: same override) */
    thermal_guard_reset(&zr->guard_state);
}

static AZ_NOINLINE void az_rl_init_drive(az_ws_t *w)
{
    /* Offsets from the high-level duties at d_max, the most any later d can reach: the on-intervals laid end to end stay disjoint past the cap. */
    double cum = 0.0;
    for (uint8_t k = 0; k < w->nz; k++) {
        az_rl_zone_setup(w, k, cum);
        cum += (double)w->rl_w[k] * ((double)w->rl_uhold + (double)w->rl_dmax);
    }
    {
        uint8_t zm = 0u;
        for (uint8_t k = 0; k < w->nz; k++) zm = (uint8_t)(zm | (1u << w->zi[k]));
        profile_executor_at_set_relay_zones(zm, w->t_test_c); /* the Pico's S2 covers the relay's zones: ACTIVE at T_test */
    }
    w->rl_st = AZ_RL_DRIVE;
    w->rl_s = 0u;
    w->rl_n = 0u;
    w->rl_acc_n = 0u;
    w->rl_raw_n = w->rl_raw_pos = 0u;
    w->rl_cyc_ok = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->rl_inv[k] = 0u;
        w->rl_acc_t[k] = w->rl_acc_on[k] = 0.0f;
    }
}

/* ---- releasing ----------------------------------------------------------------------------------------------- */

void az_relay_release(az_ws_t *w)
{
    if (w->rl_claimed == 0u && !w->rl_heat && !w->rl_k4) return;
    uint8_t all = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        uint8_t m = 0u;
        if ((w->rl_claimed & (1u << k)) && zones_config_get_relay_mask(w->zi[k], &m)) all = (uint8_t)(all | m);
    }
    if (all != 0u) { /* relays off first, never gated on the releases below; only the claimed tuned zones' relays are in the mask */
        for (uint8_t k = 0; k < w->nz; k++) heater_output_force_off(&s_at.zr[w->zi[k]].heater_state);
        const uint32_t since = kiln_io_relay_off_epoch();
        esp_err_t err = ESP_FAIL;
        for (uint8_t t = 0; t < 3u && err != ESP_OK; t++) err = kiln_io_owner_command_set_relay_mask_authorized_since(all, 0u, since);
        if (err != ESP_OK) { /* the OFF write failed three times: latch the zones blocked (the guards' own latch) and keep K4 released below */
            ESP_LOGE(AT_TAG, "all-zones relay release: the OFF write failed: %s -- zones latched blocked", esp_err_to_name(err));
            for (uint8_t k = 0; k < w->nz; k++) {
                if (w->rl_claimed & (1u << k)) relay_authority_set_zone_blocked(w->zi[k], true);
            }
        }
        for (uint8_t k = 0; k < w->nz; k++) sim_backend_note_zone_relay(w->zi[k], false);
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        if (!(w->rl_claimed & (1u << k))) continue;
        uint8_t m = 0u;
        if (zones_config_get_relay_mask(w->zi[k], &m) && m != 0u) relay_authority_release_mask(m);
        relay_authority_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE, (uint8_t)(1u << w->zi[k]));
    }
    if (w->rl_heat) relay_authority_heat_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE);
    heat_enable_release(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
    profile_executor_at_set_relay_zones(0u, 0.0f);
    w->rl_claimed = 0u;
    w->rl_heat = false;
    w->rl_k4 = false;
}

/* ---- hand-over ------------------------------------------------------------------------------------------------ */

/* Helpers never call az_finish: they set the verdict (rl_fin) and the text, and az_relay_tick ends the run once. */
static AZ_NOINLINE void az_rl_end_run(az_ws_t *w, bool ok)
{
    w->rl_fin = true;
    w->rl_fin_ok = ok;
}

/* zone 0xFF = the claim as a whole or the board claim. */
static AZ_NOINLINE void az_rl_quick(az_ws_t *w, uint8_t zone, const char *why)
{
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_BLOCKED;
    if (zone == 0xFFu) snprintf(w->msg, sizeof(w->msg), "hand-over: claim blocked (%.40s): Quick result", why);
    else snprintf(w->msg, sizeof(w->msg), "hand-over: zone %u blocked (%.40s): Quick result", (unsigned)zone, why);
    az_rl_end_run(w, true);
}

/* The executor stop. False while it is refused (retried, 10 tries) or once the run ended. */
static AZ_NOINLINE bool az_rl_stop(az_ws_t *w)
{
    AZ_OUTSIDE_LOCK("hand-over stop");
    if (!w->rl_k4) { /* K4 first, so the executor's own release at the stop never drops it */
        const uint32_t he_epoch = heat_enable_claim_epoch(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
        (void)heat_enable_acquire_since(HEAT_ENABLE_CLAIMANT_AUTOTUNE, he_epoch);
        w->rl_k4 = true;
    }
    if (!profile_executor_at_stop_for_handover()) {
        if (++w->hold_refused >= 10u) {
            snprintf(w->msg, sizeof(w->msg), "the executor refused the hand-over stop 10 times in a row");
            az_rl_end_run(w, false);
        }
        return false;
    }
    w->rl_stop_tick = xTaskGetTickCount();
    w->rl_gen = zones_config_generation();
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_phase = AUTOTUNE_AZ_RELAY; /* from here is_active_on_zone is true for the tuned zones (the claim is the engine's) */
    xSemaphoreGive(s_at.lock);
    w->rl_st = AZ_RL_CLAIM;
    return true;
}

/* Claims every tuned zone; the whole thing must land within AZ_HANDOVER_MAX_S of the stop. False while claiming or once the run ended. */
static AZ_NOINLINE bool az_rl_claim(az_ws_t *w)
{
    const uint32_t el_s = at_ticks_to_s(xTaskGetTickCount() - w->rl_stop_tick);
    const char *why = "";
    uint8_t bad = 0xFFu;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->rl_claimed & (1u << k)) continue;
        const int rc = az_rl_claim_one(w, k, &why);
        if (rc == 2) { /* a latched zone is a guard trip that survived the stop, not a busy claimant: ABORTED, no Quick result */
            snprintf(w->msg, sizeof(w->msg), "zone %u: blocked by a guard trip at the hand-over", (unsigned)w->zi[k]);
            az_rl_end_run(w, false);
            return false;
        }
        if (rc != 0) {
            bad = w->zi[k];
            break;
        }
        w->rl_claimed = (uint8_t)(w->rl_claimed | (1u << k));
    }
    if (bad != 0xFFu) {
        if (el_s >= AZ_HANDOVER_MAX_S) az_rl_quick(w, bad, why);
        return false;
    }
    if (el_s > AZ_HANDOVER_MAX_S) {
        az_rl_quick(w, 0xFFu, "took over the hand-over limit");
        return false;
    }
    if (!w->rl_heat && !az_rl_claim_board(w, &why)) {
        az_rl_quick(w, 0xFFu, why);
        return false;
    }
    az_rl_init_drive(w);
    return true;
}

/* ---- the drive ------------------------------------------------------------------------------------------------ */

/* Reads every tuned zone's thermocouple (calibrated into last_good_c; a bad reading repeats the last good one and counts). False once the run ended. */
static AZ_NOINLINE bool az_rl_read(az_ws_t *w)
{
    thermo_channels_read(s_at.thermo_bus, &w->rl_snap);
    for (uint8_t k = 0; k < w->nz; k++) {
        uint8_t tmask = 0u;
        bool ok = false;
        float c = NAN;
        if (zones_config_get_thermo_mask(w->zi[k], &tmask)) c = thermo_combine(w->rl_snap.raw_c, w->rl_snap.ok, THERMO_SNAPSHOT_CHANNELS, tmask, &ok);
        w->rl_peer_ok[k] = ok && isfinite(c);
        if (ok && isfinite(c)) {
            w->rl_raw_c[k] = c;
            w->last_good_c[k] = zones_config_apply_cal(w->zi[k], c);
            w->rl_inv[k] = 0u;
        } else if (++w->rl_inv[k] >= AZ_SENSOR_INVALID_TICKS) {
            snprintf(w->msg, sizeof(w->msg), "zone %u: thermocouple reading invalid", (unsigned)w->zi[k]);
            az_rl_end_run(w, false);
            return false;
        }
    }
    return true;
}

/* A zone's thermal guard tripped: global trips raise the board-wide fault source, the rest block the zone (the single-zone escalation). */
static AZ_NOINLINE void az_rl_trip(az_ws_t *w, uint8_t k)
{
    const uint8_t zi = w->zi[k];
    const thermal_guard_state_t *gs = &s_at.zr[zi].guard_state;
    const thermal_guard_trip_t reason = gs->reason;
    const bool global = (reason == THERMAL_GUARD_TRIP_RUNAWAY || reason == THERMAL_GUARD_TRIP_MAX_TEMP || reason == THERMAL_GUARD_TRIP_MIN_TEMP ||
                         reason == THERMAL_GUARD_TRIP_SENSOR_INVALID);
    if (global) {
        const uint32_t source = (reason == THERMAL_GUARD_TRIP_SENSOR_INVALID) ? SAFETY_FAULT_SRC_THERMO : SAFETY_FAULT_SRC_THERMAL_SANITY;
        if (s_at.safety) (void)safety_link_set_fault_source(s_at.safety, source, true);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_at.global_fault_source = source;
        xSemaphoreGive(s_at.lock);
    } else {
        relay_authority_set_zone_blocked(zi, true);
    }
    snprintf(w->msg, sizeof(w->msg), "zone %u: relay guard tripped: %.60s", (unsigned)zi, gs->detail);
    az_rl_end_run(w, false);
}

/* M4: a zone far above the relay's own band, or near the kiln's limit, ends the relay at once: everything goes to its low level (the release
 * switches every relay off) and the run ends with the Quick result, flagged RELAY_LIMIT. True when a zone is over. */
static AZ_NOINLINE bool az_rl_limit(az_ws_t *w)
{
    /* each zone's band: the relay's own (3 a, at least 10 C) or what a staggered window lets the zone rise on its own, whichever is more */
    float bmax = 0.0f;
    uint8_t hot = 0u, cold = 0u;
    bool over = false;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (w->last_good_c[k] < w->rl_zmin[k]) w->rl_zmin[k] = w->last_good_c[k];
        if (w->last_good_c[k] > w->rl_zmax[k]) w->rl_zmax[k] = w->last_good_c[k];
        const float swing = fmaxf(w->rl_ext[k] * (2.0f / 3.0f), w->rl_obs[k]); /* the known-k' allowance keeps its earlier 2 x ext */
        /* no k' and no full window observed yet: the band cannot be judged, only the kiln limit below stands (the zone guards run regardless) */
        const float band = (swing > 0.0f) ? fmaxf(fmaxf(3.0f * w->rl_a, 10.0f), 3.0f * swing) : 1e9f;
        if (band > bmax) bmax = band;
        if (w->last_good_c[k] > w->t_test_c + band) over = true;
        if (w->last_good_c[k] > w->last_good_c[hot]) hot = k;
        if (w->last_good_c[k] < w->last_good_c[cold]) cold = k;
    }
    if (++w->rl_wtick >= (uint32_t)(s_at.zr[w->zi[0]].heater_cfg.window_ms / 1000u > 0u ? s_at.zr[w->zi[0]].heater_cfg.window_ms / 1000u : 1u)) {
        w->rl_wtick = 0u; /* one heater window done: each zone's observed swing over it */
        for (uint8_t k = 0; k < w->nz; k++) {
            if (w->rl_zmax[k] >= w->rl_zmin[k] && w->rl_zmax[k] - w->rl_zmin[k] > w->rl_obs[k]) w->rl_obs[k] = w->rl_zmax[k] - w->rl_zmin[k]; /* the largest so far */
            w->rl_zmin[k] = 1e9f;
            w->rl_zmax[k] = -1e9f;
        }
    }
    const float c = w->last_good_c[hot];
    if (!over && !(c > w->kiln_max_c - 0.5f * w->rl_margin_c)) return false;
    if (w->last_good_c[hot] - w->last_good_c[cold] > 1.5f * bmax) { /* one zone far below the others: its element is weak or dead (the others carry the common input) */
        snprintf(w->msg, sizeof(w->msg), "zone %u: element weak or dead during the relay (zone %u is %.0fC over)", (unsigned)w->zi[cold], (unsigned)w->zi[hot],
                 (double)(c - w->t_test_c));
        az_rl_end_run(w, false);
        return true;
    }
    w->flags |= AUTOTUNE_AZ_FLAG_RELAY_LIMIT;
    snprintf(w->msg, sizeof(w->msg), "zone %u: %.1fC is over the relay limit: Quick result", (unsigned)w->zi[hot], (double)c);
    az_rl_end_run(w, true);
    return true;
}

/* The guard input for slot k (the raw reading, the peers, the held-off relay), then the zone's own guard state. True when it tripped. */
static AZ_NOINLINE bool az_rl_guard_zone(az_ws_t *w, uint8_t k, bool hi)
{
    const uint8_t zi = w->zi[k];
    at_zone_rt_t *zr = &s_at.zr[zi];
    const bool ok = w->rl_inv[k] == 0u;
    thermal_guard_input_t *g = &w->rl_gin;
    memset(g, 0, sizeof(*g));
    g->sensor_ok = ok;
    g->measurement_c = ok ? w->rl_raw_c[k] : w->last_good_c[k]; /* guards see RAW readings (a calibration offset may never hide a sensor) */
    g->cal_offset_c = ok ? w->last_good_c[k] - w->rl_raw_c[k] : 0.0f;
    g->setpoint_c = w->t_test_c;
    g->commanded_duty = ok ? (hi ? w->rl_hi_u[k] : w->rl_lo_u[k]) : 0.0f; /* the intended duty, not the PWM state (single-zone relay: same) */
    g->relay_held_off = g->commanded_duty > 0.0f && zr->heater_state.on_ms_this_window == 0u; /* SR-10: guard 3 arms while the window renders OFF */
    g->lead_c = 0.0f;                                                                          /* no sheath-lag state in the engine */
    g->peer_c = w->rl_raw_c;
    g->peer_ok = w->rl_peer_ok;
    g->peer_count = w->nz;
    g->peer_index_self = k;
    g->dt_s = 1.0f;
    g->relay_min_swing_c = 2.0f * w->rl_h;
    return thermal_guard_tick(&zr->guard_state, &zr->guard_cfg, g);
}

/* Per zone: the relay_authority block (the per-zone gate), the limits, then the zone's own guard state. False once the run is to end. */
static AZ_NOINLINE bool az_rl_guards(az_ws_t *w, bool hi)
{
    uint32_t src = 0u;
    if (relay_authority_on_blocked(s_at.safety, &src)) {
        snprintf(w->msg, sizeof(w->msg), "heat is blocked (safety trip, link loss or update), fault sources 0x%02X", (unsigned)src);
        az_rl_end_run(w, false);
        return false;
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        const uint8_t zi = w->zi[k];
        src = 0u;
        if (relay_authority_zone_blocked(s_at.safety, zi, &src)) {
            snprintf(w->msg, sizeof(w->msg), "zone %u: blocked during the relay (guard trip or heat block), sources 0x%02X", (unsigned)zi, (unsigned)src);
            az_rl_end_run(w, false);
            return false;
        }
    }
    if (az_rl_limit(w)) return false;
    for (uint8_t k = 0; k < w->nz; k++) {
        if (az_rl_guard_zone(w, k, hi)) {
            az_rl_trip(w, k);
            return false;
        }
    }
    return true;
}

/* The mean reading drives the branch; true when it flipped. */
static AZ_NOINLINE bool az_rl_branch(az_ws_t *w, float mean_c)
{
    if (w->rl_hi && mean_c > w->t_test_c + w->rl_h) {
        w->rl_hi = false;
        return true;
    }
    if (!w->rl_hi && mean_c < w->t_test_c - w->rl_h) {
        w->rl_hi = true;
        return true;
    }
    return false;
}

/* One relay-mask command for every tuned zone. The cap is the safety net: the offsets keep the count under it, so a suppression means they failed.
 * off_epoch was read at the top of the tick, before the guards: an all-off that lands in between refuses an ON write. */
static AZ_NOINLINE void az_rl_write(az_ws_t *w, uint32_t off_epoch)
{
    uint8_t all = 0u, on_mask = 0u;
    uint8_t want[AAZ_MAX_ZONES] = {0};
    bool before_on[AAZ_MAX_ZONES] = {false};
    uint32_t cc_before[AAZ_MAX_ZONES] = {0};
    uint8_t n_on = 0u;
    for (uint8_t k = 0; k < w->nz; k++) {
        const uint8_t zi = w->zi[k];
        at_zone_rt_t *zr = &s_at.zr[zi];
        const float duty = (w->rl_inv[k] != 0u) ? 0.0f : (w->rl_hi ? w->rl_hi_u[k] : w->rl_lo_u[k]); /* an invalid sensor: off at once */
        before_on[k] = zr->heater_state.relay_on;
        cc_before[k] = zr->heater_state.cycle_count;
        /* a level change waits for the window's own boundary, so the phase offsets survive every edge */
        want[k] = heater_output_duty(&zr->heater_state, &zr->heater_cfg, duty, 1000u) ? 1u : 0u;
        n_on = (uint8_t)(n_on + want[k]);
    }
    const uint8_t cap = zones_config_get_max_simultaneous_relays();
    for (uint8_t k = w->nz; cap > 0u && n_on > cap && k > 0u; k--) { /* highest slot first */
        if (want[k - 1u]) {
            want[k - 1u] = 0u;
            n_on--;
            w->rl_cap_sup++;
            heater_output_note_denied(&s_at.zr[w->zi[k - 1u]].heater_state, before_on[k - 1u], cc_before[k - 1u]);
        }
    }
    for (uint8_t k = 0; k < w->nz; k++) {
        uint8_t m = 0u;
        (void)zones_config_get_relay_mask(w->zi[k], &m);
        all = (uint8_t)(all | m);
        if (want[k]) on_mask = (uint8_t)(on_mask | m);
        w->rl_acc_on[k] += want[k] ? 1.0f : 0.0f;
    }
    const esp_err_t err = kiln_io_owner_command_set_relay_mask_authorized_since(all, on_mask, off_epoch);
    if (err != ESP_OK) ESP_LOGW(AT_TAG, "all-zones relay write failed: %s", esp_err_to_name(err));
    for (uint8_t k = 0; k < w->nz; k++) sim_backend_note_zone_relay(w->zi[k], want[k] != 0u);
}

/* One completed 10 s sample into the relay store: the means of the readings and the 60 s boxcar of the on-ticks (the delivered duty, like the
 * rest of the run), the common delivered duty u_c = mean_i(u_i / w_i). */
static AZ_NOINLINE void az_rl_sample(az_ws_t *w)
{
    const float inv = 1.0f / (float)w->rl_acc_n;
    float mean_t = 0.0f, uc = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) {
        w->s_t[k] = w->rl_acc_t[k] * inv;
        w->rl_raw[k][w->rl_raw_pos] = w->rl_acc_on[k] * inv;
        float m = 0.0f;
        const uint8_t n = (uint8_t)(w->rl_raw_n + 1u > AZ_DELIVERED_WIN_SAMPLES ? AZ_DELIVERED_WIN_SAMPLES : w->rl_raw_n + 1u);
        for (uint8_t j = 0; j < n; j++) m += w->rl_raw[k][j];
        w->s_d[k] = m / (float)n;
        w->s_c[k] = w->rl_hi ? w->rl_hi_u[k] : w->rl_lo_u[k];
        mean_t += w->s_t[k];
        uc += w->s_d[k] / w->rl_w[k];
        w->rl_acc_t[k] = w->rl_acc_on[k] = 0.0f;
    }
    w->rl_raw_pos = (uint8_t)((w->rl_raw_pos + 1u) % AZ_DELIVERED_WIN_SAMPLES);
    if (w->rl_raw_n < AZ_DELIVERED_WIN_SAMPLES) w->rl_raw_n++;
    w->rl_acc_n = 0u;
    if (w->rl_n < AZ_RELAY_N) {
        float *row = w->rl_store[w->rl_n];
        row[0] = mean_t / (float)w->nz;
        row[1] = uc / (float)w->nz;
        for (uint8_t k = 0; k < AAZ_MAX_ZONES; k++) {
            row[2 + k] = k < w->nz ? w->s_t[k] : NAN;
            row[5 + k] = k < w->nz ? w->s_d[k] : NAN;
        }
        w->rl_n++;
    }
    az_trace_sample(w, 7u); /* phase RELAY (the trace's phase-change marker), segment 7 = none */
}

/* A rising edge ends a cycle: the amplitude of the mean reading over it decides whether d grows (aaz_relay_next_d); four settled cycles end the relay. */
static AZ_NOINLINE bool az_rl_edge(az_ws_t *w)
{
    const double a = 0.5 * (double)(w->rl_pmax - w->rl_pmin); /* the cycle's amplitude of the mean reading */
    w->rl_a = (float)a;
    const double nd = aaz_relay_next_d((double)w->rl_d, a, (double)w->rl_h, (double)w->rl_dmax);
    w->rl_pmin = w->rl_pmax = w->t_test_c;
    if (nd > (double)w->rl_d + 1e-9) { /* too small a swing: grow d, the settled-cycle count starts over from this edge */
        (void)az_rl_levels(w, nd);
        w->rl_cyc_ok = 0u;
        w->rl_edges = 1u;
        return false;
    }
    w->rl_cyc_ok++;
    w->rl_edges++;
    if (w->rl_cyc_ok >= AZ_RELAY_CYCLES) {
        w->flags |= AUTOTUNE_AZ_FLAG_RELAY_DONE;
        if (w->rl_cap_sup > 0u) ESP_LOGW(AT_TAG, "all-zones relay: the load-cap safety net suppressed %u zone-ticks", (unsigned)w->rl_cap_sup);
        snprintf(w->msg, sizeof(w->msg), "relay measured: four settled cycles (cap suppressed %u); the gains are not built yet", (unsigned)w->rl_cap_sup);
        az_rl_end_run(w, true);
        return true;
    }
    return false;
}

static AZ_NOINLINE void az_rl_status(az_ws_t *w)
{
    float mean_c = 0.0f, mean_u = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) {
        mean_c += w->last_good_c[k];
        mean_u += w->rl_hi ? w->rl_hi_u[k] : w->rl_lo_u[k];
    }
    mean_c /= (float)w->nz;
    mean_u /= (float)w->nz;
    const uint32_t el = at_ticks_to_s(xTaskGetTickCount() - w->start_tick);
    const float left = (float)(AZ_RELAY_N * AAZ_GB_SAMPLE_S) - (float)w->rl_s;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.az_phase = AUTOTUNE_AZ_RELAY;
    s_at.est_remaining_s = left > 0.0f ? left : 0.0f;
    s_at.az_flags = w->flags;
    s_at.actual_c = mean_c;
    s_at.actual_valid = true;
    s_at.duty = mean_u;
    s_at.elapsed_s = el;
    xSemaphoreGive(s_at.lock);
}

static AZ_NOINLINE void az_rl_drive(az_ws_t *w)
{
    const uint32_t off_epoch = kiln_io_relay_off_epoch(); /* M2: before the guards, so an all-off that lands during them refuses the write */
    if (at_ticks_to_s(xTaskGetTickCount() - w->start_tick) >= (uint32_t)AUTOTUNE_AZ_RUN_CAP_S) {
        w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SHORT;
        snprintf(w->msg, sizeof(w->msg), "whole-run limit of 16 h reached in the relay: Quick result");
        az_rl_end_run(w, true);
        return;
    }
    if (!az_rl_read(w)) return;
    float mean_c = 0.0f;
    for (uint8_t k = 0; k < w->nz; k++) mean_c += w->last_good_c[k];
    mean_c /= (float)w->nz;
    if (mean_c > w->rl_pmax) w->rl_pmax = mean_c;
    if (mean_c < w->rl_pmin) w->rl_pmin = mean_c;
    const bool changed = az_rl_branch(w, mean_c);
    if (!az_rl_guards(w, w->rl_hi)) return;
    az_rl_write(w, off_epoch);
    for (uint8_t k = 0; k < w->nz; k++) w->rl_acc_t[k] += w->last_good_c[k];
    w->rl_acc_n++;
    w->rl_s++;
    if (changed && w->rl_hi && az_rl_edge(w)) return; /* a rising edge: the cycle just ended */
    if (w->rl_acc_n >= (uint8_t)AZ_SAMPLE_TICKS) {
        az_rl_sample(w);
        if (w->rl_n >= AZ_RELAY_N) {
            w->flags |= AUTOTUNE_AZ_FLAG_RELAY_SHORT;
            snprintf(w->msg, sizeof(w->msg), "the relay did not settle in 2 h (store full): Quick result");
            az_rl_end_run(w, true);
            return;
        }
    }
    az_rl_status(w);
}

/* Ends the run once, from the tick: a helper only sets the verdict and the text. */
static AZ_NOINLINE void az_rl_finish(az_ws_t *w)
{
    if (!w->rl_fin) return;
    w->rl_fin = false;
    az_finish(w, w->rl_fin_ok, w->msg);
}

void az_relay_tick(az_ws_t *w)
{
    profile_executor_at_engine_heartbeat(); /* M1: the executor's idle branch forces the relays off when this stops for 120 s */
    if (!profile_executor_at_board_lock()) { /* H1: an operator Stop cleared the board lock (halt() also asks the engine to end) */
        az_finish(w, false, "stopped by the operator");
        return;
    }
    if (w->rl_st == AZ_RL_STOP && !az_rl_stop(w)) {
        az_rl_finish(w);
        return;
    }
    if (w->rl_st == AZ_RL_CLAIM && !az_rl_claim(w)) {
        az_rl_finish(w);
        return;
    }
    if (w->rl_st == AZ_RL_DRIVE) az_rl_drive(w);
    az_rl_finish(w);
}
