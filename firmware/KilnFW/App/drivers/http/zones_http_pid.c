// POST /api/zones/pid narrow handler, split off zones_http_handlers.c
// (2026-09-04, ROADMAP.md M15's 1500-line item) -- see zones_http_internal.h
// for the full split map. MOVE-ONLY: zones_pid_post_handler(), unchanged,
// still declared non-static (as it already was) in zones_http_internal.h.
// See this handler's own header comment (below) for why it is a separate
// endpoint from POST /api/zones rather than a narrowed interlock inside it.

#include "zones_http_internal.h"

#include <string.h>
#include "esp_log.h"
#include "relay_authority.h"
#include "cfg_fs_refusal_http.h"
#include "kiln_cfg_swap.h"
#include "system_mode_gate.h"
#include "system_mode_gate_http.h"
#include "tc_suspect_store.h"
#include "witness_offsets_store.h"

/* ---- POST /api/zones/pid --------------------------------------------------
 * Narrow endpoint versus the whole-page POST /api/zones submit: PID gain
 * (kp/ki/kd) edits ONLY.
 *
 * Review fix, 2026-09-25 (docs/SYSTEM_MODE_GATE.md gate-slices-2/4/5
 * spec, owner decision Q2): this endpoint used to be a deliberate exception,
 * allowed even while a firing was RUNNING/PAUSED. That carve-out is REVOKED
 * -- owner decision Q2 is "refuse ALL zone/relay/guard config writes, not
 * scoped to which field changed, while a firing or autotune run is active."
 * This endpoint was a real gap: the UART bridge's identical write
 * (CONTROL_CMD_SET_ZONE_PID, uart_bridge_ext_control.c's
 * control_zones_write_refused()) was already gated, and that file's own
 * comment claimed "the exact same write from the HTTP page ... was already
 * refused" -- true of zones_http_post.c's whole-page submit, false of this
 * narrow endpoint. Gated below, same SYS_ACTION_WRITE_ZONES_CONFIG rule and
 * snapshot accessor as every other wired call site.
 *
 * WHY A SEPARATE ENDPOINT, NOT A DIFF AGAINST THE WHOLE-PAGE SUBMIT: this
 * handler's request body can name nothing but zone/kp/ki/kd -- there is no
 * relay_mask, no control_mode, no guard threshold, no coupling cell for it
 * to carry even by accident. A "narrowed interlock" living inside
 * zones_post_handler() instead would have to compare a freshly-parsed
 * zones_cfg_t against the live one field-by-field and prove every OTHER
 * field is byte-identical before allowing the submit through -- correct
 * only if that comparison names every field that exists today AND every
 * field this file grows later (this module has added a field practically
 * every week: fuzzy_strength_pct, coupling_coeff[], settings_source, the
 * plant model, the nine v8 guard overrides now living on timing profiles
 * ...). Forgetting one there is a silent hole in a safety interlock. This
 * endpoint cannot develop that hole: it has no field to forget, and
 * everything else this module owns keeps going through
 * ota_http_check_interlocks() exactly as it does today, completely
 * unmodified by this addition.
 *
 * WHAT STAYS REFUSED WHILE RUNNING, unconditionally, by construction (not by
 * a check that could be wrong): relay_mask/zone membership, control_mode,
 * max_temp_c/min_temp_c, max_ramp_c_per_hr, cal_offset_c, every guard
 * threshold (guard_wrong_dir_window_s, guard_wrong_dir_rate_c_per_min,
 * guard_off_settle_s, guard_runaway_rate_c_per_min, guard_runaway_margin_c,
 * guard_drift_period_s, guard_sensor_fault_debounce_ticks,
 * guard_frozen_window_s, cross_zone_max_delta_c), coupling_coeff[], the plant model
 * (model_k_dc/model_tau_s/model_dead_time_s), thermo_mask/ct_mask,
 * settings_source, timing_profile, and anything safety_link.c mirrors to
 * the RP2040 (safety_tc_type, the guard thresholds it reads back via
 * zones_config_get_*) -- none of those fields has an HTTP key this handler
 * even looks for, let alone writes.
 *
 * VALIDATION: parses kp/ki/kd with zones_config_json_parse_float_field(),
 * the EXACT function and EXACT bound (ZONE_PID_GAIN_MAX, zones_http.h) that
 * parse_zone_fields() uses for the identical fields on the whole-page path
 * -- not a second, hand-rolled range check. zones_config_set_pid() (the
 * single setter both paths end in) enforces the same bound again as a
 * second line of defense, so a future caller of that setter that isn't an
 * HTTP handler at all still cannot exceed it either.
 *
 * PERSISTENCE / BUMPLESS: zones_config_set_pid() bumps s_config_generation
 * before calling nvs_save() -- profile_executor.c's reload_config_if_changed()
 * (called once per control tick) compares that counter and, finding it
 * advanced, re-reads the gains via zones_config_get_pid() and re-seeds the
 * integral with seed_bumpless_with_ff() so the commanded duty does not step.
 * That reseed is skipped -- falling back to a COLD pid_reset() instead --
 * whenever the zone's last reading was invalid (z->actual_valid false) at
 * the moment the new gains are noticed; see reload_config_if_changed()'s own
 * comment. A PID edit landing during exactly that window is NOT bumpless: a
 * sensor fault at gain-reload time can still produce a duty step from this
 * endpoint, same as it would from the LCD UI's existing zones_config_set_pid()
 * caller. Not fixed here -- it is profile_executor.c, which this task does
 * not own -- but worth the dashboard surfacing a warning next to this
 * control, not just accepting the value silently.
 *
 * TASK/FLASH SAFETY: this handler runs on the httpd_worker task, the SAME
 * task POST /api/zones already runs zones_post_handler() -- and that
 * existing handler already calls nvs_save() directly, unwrapped by
 * uart_bridge_ext.c's bx_run_on_internal_stack() worker, with no reported
 * hazard. uart_bridge_ext.c's own HAZARD comment (~line 91) names exactly
 * which tasks the PSRAM-stack/flash-cache assert was reproduced on --
 * control_task, profiles_task, autotune_task, wifi_uart_bridge -- tasks THIS
 * file creates itself with xTaskCreatePinnedToCore(..., MALLOC_CAP_SPIRAM,
 * ...); httpd_worker is not among them, is not created by this codebase at
 * all (esp_http_server owns it, sized by wifi_provision_http.c's
 * config.stack_size = 8192, an ordinary xTaskCreate stack), and the
 * existing whole-page zones_post_handler() -- unwrapped -- is the strongest
 * evidence available that this task's stack is not PSRAM. Confirmed by
 * inspection of wifi_provision_http.c's httpd_start() call site (no
 * task_caps/PSRAM stack config passed) and by dashboard_http.c's own
 * "httpd_worker measured at 64 bytes free of 8192" comment discussing the
 * SAME task/stack for other handlers that also touch NVS on this path
 * (autotune_matrix, zones_get_handler, etc.). */
#define ZONES_PID_BODY_MAX 128

/* Decision 70 (a): "thermocouple repaired / checked OK" for one zone, carried on this narrow, ADMIN, mode-gated route as
 * `zone=N&tc_checked=1` (no kp/ki/kd; no new URI). Clears the zone's suspect latch and ALSO its WP8 learned offset (the offset was
 * learned from cones read against the suspect thermocouple; a repaired or replaced thermocouple makes it meaningless, and a wrong
 * learned offset only moves predictions, so resetting on "checked OK" too is the safe choice). The gate above already refused a
 * request while a firing or autotune run is active (409). */
#if defined(_MSC_VER)
#define ZONES_TC_NOINLINE static
#else
#define ZONES_TC_NOINLINE static __attribute__((noinline))
#endif
ZONES_TC_NOINLINE esp_err_t zones_tc_checked_apply(httpd_req_t *req, uint8_t zone_index)
{
    esp_err_t err = tc_suspect_clear(zone_index);
    const esp_err_t off_err = witness_offsets_set(zone_index, 0.0f, 0);
    httpd_resp_set_type(req, "application/json");
    if (err != ESP_OK) {
        ESP_LOGW(ZONES_HTTP_TAG, "POST /api/zones/pid tc_checked: zone %u latch not cleared: %s", (unsigned)zone_index,
                 esp_err_to_name(err));
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"could not save the cleared thermocouple latch\"}");
    }
    /* WP8b M3: a clear that did not happen (write failed, or the offset file is unreadable) is a failure, not ok:true. */
    if (off_err != ESP_OK) {
        ESP_LOGW(ZONES_HTTP_TAG, "POST /api/zones/pid tc_checked: zone %u learned offset not cleared: %s", (unsigned)zone_index,
                 esp_err_to_name(off_err));
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"could not save the cleared learned offset\"}");
    }
    ESP_LOGI(ZONES_HTTP_TAG, "zone %u thermocouple marked repaired / checked OK (learned offset reset)", (unsigned)zone_index);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t zones_pid_post_handler(httpd_req_t *req)
{
    {
        sys_mode_snapshot_t mode_snap = { 0 };
        relay_authority_heat_run_active(&mode_snap.profile_running, &mode_snap.autotune_running);
        mode_snap.restore_in_flight = zones_config_batch_refuses_writer(); /* CFGOWN: batch owner */
        char mode_reason[SYSTEM_MODE_GATE_REASON_MAX];
        mode_reason[0] = '\0';
        if (system_mode_gate_check(SYS_ACTION_WRITE_ZONES_CONFIG, &mode_snap, mode_reason, sizeof(mode_reason))) {
            ESP_LOGW(ZONES_HTTP_TAG, "POST /api/zones/pid refused by system mode gate: %s", mode_reason);
            return system_mode_gate_http_send_refusal(req, mode_reason);
        }
    }

    if (kiln_cfg_swap_zone_edits_at_risk()) {
        ESP_LOGW(ZONES_HTTP_TAG, "POST /api/zones/pid refused: rollback journal pending");
        return system_mode_gate_http_send_refusal(req, KILN_CFG_SWAP_ZONE_EDITS_RISK_TEXT);
    }

    if (req->content_len <= 0 || req->content_len > ZONES_PID_BODY_MAX) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body missing or too large");
        return ESP_OK;
    }
    char body[ZONES_PID_BODY_MAX + 1];
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            ESP_LOGW(ZONES_HTTP_TAG, "zones/pid body read failed/short: %d", ret);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
            return ESP_OK;
        }
        received += (size_t)ret;
    }
    body[received] = '\0';
    /* A raw NUL or a "%00" escape would truncate a value at the C-string layer
     * ("zone=1%002" reads as zone 1); refuse rather than guess (audit L3/A5). */
    if (memchr(body, '\0', received) != NULL || strstr(body, "%00") != NULL) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "embedded NUL not allowed");
        return ESP_OK;
    }

    uint8_t zone_index;
    if (!zones_config_json_parse_u8_field(body, "zone", 0, MAX31856_CHANNEL_COUNT - 1, &zone_index)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "zone missing or out of range");
        return ESP_OK;
    }
    zones_cfg_lock();
    const uint8_t thermo_count_now = s_zones.cfg.thermo_count;
    zones_cfg_unlock();
    if (zone_index >= thermo_count_now) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "zone is not configured");
        return ESP_OK;
    }
    {
        uint8_t chk = 0;
        if (zones_config_json_parse_u8_field(body, "tc_checked", 1, 1, &chk)) {
            return zones_tc_checked_apply(req, zone_index);
        }
    }
    /* Same parser, same bound (ZONE_PID_GAIN_MAX) as parse_zone_fields()'s
     * z%u_kp/z%u_ki/z%u_kd handling above -- see this handler's own header
     * comment. Ki in particular is routinely ~1e-4 on this hardware (a
     * measured autotune result, not a typo) -- zones_config_json_parse_float_field()
     * parses with strtof() into a float, so a small magnitude like that is
     * carried exactly, not rounded toward zero by this parse step. */
    float kp, ki, kd;
    if (!zones_config_json_parse_float_field(body, "kp", 0.0f, ZONE_PID_GAIN_MAX, &kp)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "kp missing or out of range");
        return ESP_OK;
    }
    if (!zones_config_json_parse_float_field(body, "ki", 0.0f, ZONE_PID_GAIN_MAX, &ki)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ki missing or out of range");
        return ESP_OK;
    }
    if (!zones_config_json_parse_float_field(body, "kd", 0.0f, ZONE_PID_GAIN_MAX, &kd)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "kd missing or out of range");
        return ESP_OK;
    }

    const zones_set_result_t set_result = zones_config_set_pid_checked(zone_index, kp, ki, kd);
    if (set_result == ZONES_SET_BUSY_RUNNING) {
        /* Dev review 9 L2: a run claimed heat after the entry gate above; the setter re-read the
         * claim inside its commit lock and wrote nothing. Same 409 as the entry gate. */
        ESP_LOGW(ZONES_HTTP_TAG, "POST /api/zones/pid refused: a run started during the request");
        return system_mode_gate_http_send_refusal(req, "a profile or autotune run is active");
    }
    if (set_result != ZONES_SET_OK) {
        if (zones_config_is_undecided()) {
            /* PROFILESFX10 LOW-3: the setter refused because the stored zones config was unreadable at boot. */
            cfg_fs_http_send_zones_undecided_409(req);
            return ESP_OK;
        }
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"failed to apply/persist PID gains\"}");
    }
    ESP_LOGI(ZONES_HTTP_TAG, "POST /api/zones/pid: zone %u gains -> kp=%.6g ki=%.6g kd=%.6g", zone_index, (double)kp,
             (double)ki, (double)kd);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

