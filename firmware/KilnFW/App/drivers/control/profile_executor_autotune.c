/* E3g: executor autotune run entry points (AUTOTUNE_ALL_ZONES_PLAN.md "E3 split"). The start body is
 * profile_executor_run() itself (reserved id PROFILE_EXEC_AT_PROFILE_ID plus a request posted here), so every refusal
 * and claim is the same code; this file owns the autotune-specific API and the board-wide lock accessors. */

#include "profile_executor_internal.h"

#include <string.h>

/* ~136 years in minutes: dwell_min * 60 stays inside uint32_t and no run reaches it. */
#define AT_HOLD_OPEN_DWELL_MIN (0xFFFFFFFFu / 60u)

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
    xSemaphoreGive(s_exec.lock);
}

/* ---- E3h: engine-facing API. Each call takes s_exec.lock briefly and does no slow work under it. ---- */

/* An autotune run is active: the current run is one, and its board lock is still set (run or hand-over gap). */
static bool at_active_locked(void)
{
    return s_exec.at_run && s_exec.at_board_lock;
}

bool profile_executor_at_hold_now(float t_c, const float *seed_u)
{
    (void)seed_u; /* reserved for the E3d bumpless seed; nothing computes or consumes one here */
    if (s_exec.lock == NULL || !isfinite(t_c)) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool ok = at_active_locked() && s_exec.state == PROFILE_EXEC_RUNNING &&
              s_exec.segment_index < s_exec.profile.segment_count &&
              s_exec.profile.segments[s_exec.segment_index].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP;
    if (ok) {
        /* The rest of the schedule becomes this one segment: a step to t_c (ramp 0) with a dwell no tick count
         * reaches. The 16 h timeout and the dwell end belong to the engine. */
        profile_segment_t *seg = &s_exec.profile.segments[s_exec.segment_index];
        memset(seg, 0, sizeof(*seg));
        seg->seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        seg->target_c = t_c;
        seg->ramp_c_per_hr = 0.0f;
        seg->dwell_min = AT_HOLD_OPEN_DWELL_MIN;
        s_exec.profile.segment_count = (uint8_t)(s_exec.segment_index + 1u);
        s_exec.dwelling = false; /* re-enters the dwell through the step on the next tick */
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
        out->dwelling = s_exec.dwelling;
        out->ramp_lock_held = s_exec.ramp_lock_held;
        out->stretching = s_exec.at_stretching;
        out->segment_index = s_exec.segment_index;
        out->segment_kind = (s_exec.segment_index < s_exec.profile.segment_count)
                                ? s_exec.profile.segments[s_exec.segment_index].seg_kind
                                : (uint8_t)PROFILE_SEG_KIND_ZONE_RAMP;
        out->ticks = s_exec.at_ticks;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const zone_runtime_t *z = &s_exec.zones[zi];
            out->zone[zi].active = z->active;
            out->zone[zi].faulted = z->faulted;
            out->zone[zi].reading_valid = z->actual_valid;
            out->zone[zi].lagging = (s_exec.ramp_lock_lagging_mask & (1u << zi)) != 0;
            out->zone[zi].lag_sustained = z->lag_sustained;
            out->zone[zi].setpoint_c = s_exec.target_c;
            out->zone[zi].reading_c = z->actual_c;
            out->zone[zi].duty = z->duty;
            out->zone[zi].on_ticks = s_exec.at_on_ticks[zi];
        }
        memset(s_exec.at_on_ticks, 0, sizeof(s_exec.at_on_ticks));
        s_exec.at_ticks = 0;
    }
    xSemaphoreGive(s_exec.lock);
    return ok;
}

bool profile_executor_at_stop_for_handover(void)
{
    if (s_exec.lock == NULL) return false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    bool ok = at_active_locked();
    xSemaphoreGive(s_exec.lock);
    if (!ok) return false;
    /* One halt body, board lock kept: no other profile can start between the relays-off and the engine's own end. */
    exec_halt_impl(true);
    return true;
}
