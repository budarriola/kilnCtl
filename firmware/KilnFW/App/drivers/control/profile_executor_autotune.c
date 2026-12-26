/* E3g: executor autotune run entry points (AUTOTUNE_ALL_ZONES.md "E3 split"). The start body is
 * profile_executor_run() itself (reserved id PROFILE_EXEC_AT_PROFILE_ID plus a request posted here), so every refusal
 * and claim is the same code; this file owns the autotune-specific API and the board-wide lock accessors. */

#include "profile_executor_internal.h"
#include "heat_enable.h"
#include "kiln_io_owner.h"
#include "relay_authority.h"

#include <string.h>

bool profile_executor_run_autotune(const profile_t *prof, const profile_exec_at_cfg_t *cfg, char *err_msg,
                                   size_t err_cap)
{
    if (prof == NULL || cfg == NULL) {
        if (err_msg) snprintf(err_msg, err_cap, "autotune run: no schedule or gains");
        return false;
    }
    if (s_exec.lock == NULL) {
        if (err_msg) snprintf(err_msg, err_cap, "profile executor not started");
        return false;
    }
    /* The start body is profile_executor_run() (one copy, no wrapper frame on the httpd start path): post the
     * request bound to this task, start with the reserved id, then clear it on every path. */
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    if (s_exec.at_req_prof != NULL) {
        xSemaphoreGive(s_exec.lock);
        if (err_msg) snprintf(err_msg, err_cap, "another autotune start is in progress");
        return false;
    }
    s_exec.at_req_prof = prof;
    s_exec.at_req_cfg = cfg;
    s_exec.at_req_task = xTaskGetCurrentTaskHandle();
    xSemaphoreGive(s_exec.lock);
    bool ok = profile_executor_run((uint8_t)PROFILE_EXEC_AT_PROFILE_ID, err_msg, err_cap);
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.at_req_prof = NULL;
    s_exec.at_req_cfg = NULL;
    s_exec.at_req_task = NULL;
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_at_board_lock(void)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool on = s_exec.at_board_lock;
    xSemaphoreGive(s_exec.lock);
    return on;
}

void profile_executor_at_board_lock_set(bool on)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.at_board_lock = on;
    if (!on) s_exec.at_stop_off = false; /* M1: the Stop's OFF retry ends with the lock (a later run's relays are never touched by it) */
    xSemaphoreGive(s_exec.lock);
}

/* ---- E3h: engine-facing API. Each call takes s_exec.lock briefly and does no slow work under it. ---- */

/* An autotune run is active: the current run is one, and its board lock is still set (run or hand-over gap). */
static bool at_active_locked(void)
{
    return s_exec.at_run && s_exec.at_board_lock;
}

bool profile_executor_at_hold_now(float t_c)
{
    if (s_exec.lock == NULL || !isfinite(t_c)) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool ok = at_active_locked() && s_exec.state == PROFILE_EXEC_RUNNING &&
              s_exec.segment_index < s_exec.profile.segment_count &&
              s_exec.profile.segments[s_exec.segment_index].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP;
    if (ok) {
        /* Same ceiling rule as profile_executor_run(): a target above a driving zone's max_temp_c is refused. */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && ok; zi++) {
            if (!(s_exec.profile.zone_mask & (1u << zi)) || zone_is_monitor_only(zi)) continue;
            float zone_max_c = 0.0f, zone_min_c = 0.0f;
            zones_config_get_temp_limits(zi, &zone_max_c, &zone_min_c);
            if (zone_max_c > 0.0f && t_c > zone_max_c) ok = false;
        }
    }
    if (ok) {
        /* The rest of the schedule becomes this one segment: a step to t_c (ramp 0) with a dwell no tick count
         * reaches. The 16 h timeout and the dwell end belong to the engine. The dwell is entered HERE, not by the
         * stepping branch: that branch is gated on the ramp lock, which can hold for ever (a zone lagging 25 C). */
        profile_segment_t *seg = &s_exec.profile.segments[s_exec.segment_index];
        memset(seg, 0, sizeof(*seg));
        seg->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        seg->target_c = t_c;
        seg->ramp_c_per_hr = 0.0f;
        seg->dwell_min = AT_HOLD_OPEN_DWELL_MIN;
        s_exec.profile.segment_count = (uint8_t)(s_exec.segment_index + 1u);
        s_exec.target_c = t_c;
        s_exec.target_rate_c_per_s = 0.0f;
        s_exec.dwelling = true;
        s_exec.hold_clock_started = false;
        s_exec.dwell_arrived_hot = ramp_assist_zones_above_band(&s_exec);
        s_exec.dwell_credit_applied_s = 0.0f;
        s_exec.dwell_credit_cap_s = 0.0f;
        s_exec.arrival_gate_seg = -1; /* the per-dwell arrival/stall windows restart */
        arrival_finish_short_clear_all(&s_exec); /* a finish_short latch of the old segment must not carry into the hold */
        s_exec.segment_elapsed_s = 0;
        s_exec.segment_elapsed_rem_ms = 0;
        s_exec.at_end_hold_req = false;
    }
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_at_end_hold(void)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool ok = at_active_locked() && s_exec.state == PROFILE_EXEC_RUNNING && s_exec.dwelling;
    if (ok) s_exec.at_end_hold_req = true;
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_at_set_rate(float r_c_per_hr)
{
    if (s_exec.lock == NULL || !(isfinite(r_c_per_hr) && r_c_per_hr > 0.0f)) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool ok = at_active_locked() && s_exec.state == PROFILE_EXEC_RUNNING;
    if (ok) { /* same ceiling rule as profile_executor_run(): no driving zone may be asked for more than its max ramp */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && ok; zi++) {
            if (!(s_exec.profile.zone_mask & (1u << zi)) || zone_is_monitor_only(zi)) continue;
            float ceiling = 0.0f;
            zones_config_get_max_ramp(zi, &ceiling);
            if (r_c_per_hr > ceiling) ok = false;
        }
    }
    if (ok) {
        for (uint8_t i = s_exec.segment_index; i < s_exec.profile.segment_count; i++) {
            profile_segment_t *seg = &s_exec.profile.segments[i];
            if (seg->seg_kind == PROFILE_SEG_KIND_ZONE_RAMP && seg->ramp_c_per_hr > 0.0f) {
                seg->ramp_c_per_hr = r_c_per_hr;
            }
        }
    }
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_at_snapshot(profile_exec_at_snapshot_t *out)
{
    if (out == NULL) return false;
    memset(out, 0, sizeof(*out));
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool ok = at_active_locked();
    if (ok) {
        out->valid = true;
        out->running = (s_exec.state == PROFILE_EXEC_RUNNING);
        out->state = (uint8_t)s_exec.state;
        out->dwelling = s_exec.dwelling;
        out->ramp_lock_held = s_exec.ramp_lock_held;
        out->stretching = s_exec.at_stretching;
        out->segment_index = s_exec.segment_index;
        out->segment_kind = (s_exec.segment_index < s_exec.profile.segment_count)
                                ? s_exec.profile.segments[s_exec.segment_index].seg_kind
                                : (uint8_t)PROFILE_SEG_KIND_ZONE_RAMP;
        out->ticks = s_exec.at_ticks;
        out->fault_zone = -1;
        out->tc_noise_mask = tcnoise_latched_mask();
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            float ceil_hr = 0.0f, cap_s = 0.0f;
            if (zones_config_get_max_ramp(zi, &ceil_hr) && isfinite(ceil_hr) && ceil_hr > 0.0f) cap_s = ceil_hr / 3600.0f;
            out->tc_rise_c_s[zi] = tcn_rise_bounded(&s_exec.zones[zi].tcn, cap_s); /* the same bounded value the executor's own limit uses; seeded into the relay phase */
        }
        if (s_exec.state == PROFILE_EXEC_FAULTED) {
            snprintf(out->fault_reason, sizeof(out->fault_reason), "%s", s_exec.fault_reason);
            out->fault_zone = s_exec.fault_zone;
        }
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const zone_runtime_t *z = &s_exec.zones[zi];
            out->zone[zi].active = z->active;
            out->zone[zi].faulted = z->faulted;
            out->zone[zi].reading_valid = z->actual_valid;
            out->zone[zi].reading_held = (s_exec.at_held_mask & (1u << zi)) != 0u;
            out->zone[zi].lagging = (s_exec.ramp_lock_lagging_mask & (1u << zi)) != 0;
            out->zone[zi].lag_sustained = z->lag_sustained;
            out->zone[zi].setpoint_c = zone_commanded_setpoint_c(z, zi);
            out->zone[zi].reading_c = isnan(z->actual_c) ? z->actual_c : z->actual_cal_c; /* A1: identification reads the measured (offset-corrected, not lag-compensated) temperature */
            out->zone[zi].duty = z->duty;
            out->zone[zi].on_ticks = s_exec.at_on_ticks[zi];
            out->zone[zi].kprime_c_per_s = s_exec.at_bp[zi].enabled ? s_exec.at_bp[zi].bp.k_est : 0.0f;
            out->zone[zi].l_meas_s = s_exec.at_bp[zi].enabled ? s_exec.at_bp[zi].bp.resp.l_meas_s : 0.0f;
        }
        memset(s_exec.at_on_ticks, 0, sizeof(s_exec.at_on_ticks));
        s_exec.at_held_mask = 0;
        s_exec.at_ticks = 0;
        s_exec.at_last_snap_tick = xTaskGetTickCount();
    }
    xSemaphoreGive(s_exec.lock);
    return ok;
}

void profile_executor_at_set_relay_zones(uint8_t zone_mask, float t_test_c)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.at_relay_mask = zone_mask;
    s_exec.at_relay_c = t_test_c;
    xSemaphoreGive(s_exec.lock);
}

void profile_executor_at_engine_heartbeat(void)
{
    if (s_exec.lock == NULL) return;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    s_exec.at_hb_tick = xTaskGetTickCount();
    xSemaphoreGive(s_exec.lock);
}

/* Every relay RELAY_OWNER_AUTOTUNE holds goes OFF (3 tries); a failed OFF is left on the pending-OFF list and latches the zones on it blocked. Claims, K4 and
 * every other owner's relays (manual, aux, profile) are untouched. No lock held. Returns the mask. */
static uint8_t at_owned_mask(void)
{
    uint8_t m = 0u;
    for (uint8_t b = 0; b < 8u; b++) {
        if (relay_authority_get_owner((uint8_t)(b + 1u)) == RELAY_OWNER_AUTOTUNE) m = (uint8_t)(m | (1u << b));
    }
    return m;
}

static uint8_t at_owned_relays_off(void)
{
    uint8_t m = at_owned_mask();
    if (m != 0u) {
        esp_err_t off_err = ESP_FAIL;
        /* L2: the mask is rebuilt from the current owners on every try (and again below), so a relay that got a new owner meanwhile is not switched off */
        for (uint8_t t = 0; t < 3u && off_err != ESP_OK; t++) {
            m = at_owned_mask();
            if (m == 0u) { off_err = ESP_OK; break; }
            off_err = kiln_io_owner_command_set_relay_mask_authorized(m, 0u);
        }
        if (off_err != ESP_OK) m = at_owned_mask(); /* L2: only what the engine still owns goes on the pending list and blocks its zones */
        if (off_err != ESP_OK && m != 0u) {
            /* Fail-safe (same pattern as the zone force-off paths): the mask goes on the pending-OFF list so zone_off_pending_retry() re-drives the OFF
             * every tick in any state. */
            ESP_LOGE(PE_TAG, "autotune relay OFF (mask 0x%02X) failed: %s -- retrying every tick", (unsigned)m, esp_err_to_name(off_err));
            xSemaphoreTake(s_exec.lock, portMAX_DELAY);
            s_exec.zone_off_pending_mask |= m;
            xSemaphoreGive(s_exec.lock);
            /* Latch every zone whose relays overlap the failed mask blocked (the guards' own latch), as the all-zones release does. */
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
                uint8_t zm = 0u;
                if (zones_config_get_relay_mask(zi, &zm) && (zm & m) != 0u) relay_authority_set_zone_blocked(zi, true);
            }
        }
    }
    return m;
}

/* HIGH-1: an operator Stop or fault halt in the relay phase: the autotune-owned relays go off now, nothing is released (the engine's exit funnel or the
 * 120 s heartbeat backstop does that). The off epoch is NOT bumped (it would turn every other owner's queued ON into an OFF); a tick of the engine already
 * past its checks can close a relay once more, and the abort it consumes at the start of its next tick (at most 1 s) ends the run through az_finish, which
 * writes OFF again. No lock held. */
void exec_at_relay_off_now(void)
{
    (void)at_owned_relays_off();
}

/* E3o (M1): called with no lock held. Every relay the autotune owner holds goes off, then its claims and K4 are released. */
void exec_at_engine_dead_off(void)
{
    profile_executor_at_set_relay_zones(0u, 0.0f);
    const uint8_t m = at_owned_relays_off();
    if (m != 0u) relay_authority_release_mask(m);
    relay_authority_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE, 0xFFu);
    relay_authority_heat_zone_claim_end(RELAY_HEAT_ZONE_CLAIM_AUTOTUNE);
    heat_enable_release(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
}

bool profile_executor_at_stop_for_handover(void)
{
    if (s_exec.lock == NULL) return false;
    /* One lock hold inside exec_halt_impl(true): refused with nothing changed unless the autotune run is active, the
     * state is RUNNING/DONE (IDLE = no-op true) and no run-level fault source is asserted. It never clears a fault
     * or a per-zone latch; relays go off. */
    return exec_halt_impl(true);
}
