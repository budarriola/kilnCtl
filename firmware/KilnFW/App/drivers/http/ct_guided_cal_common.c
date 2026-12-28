/* Shared plumbing of the single-channel guided CT cal and CT setup (see ct_guided_cal_http_internal.h). The relay
 * energize/de-energize path, the heat claim and the safety-config writer guard are the zones current sweep's own, so a
 * sweep, a profile, an autotune and a ct_gcal run exclude one another. */

#include "ct_guided_cal_http_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/task.h"

#include "backup_restore_state.h"
#include "ct_guided_cal_engine.h"
#include "danger_mode.h"
#include "ota_state.h" /* ota_http_heat_blocked_by_update() */
#include "heat_enable.h"
#include "kiln_io.h"
#include "kilnlink/kilnlink_param.h"
#include "hal_time.h"
#include "relay_authority.h"
#include "safety_cfg_writer_guard.h"
#include "stack_margin.h"
#include "system_mode_gate.h"
#include "system_mode_gate_http.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"
#include "zones_http_internal.h"

#define TAG "ct_gcal"
#define CGC_CT_INSTALLED_PARAM_ID 0x0109u

/* DRAM BSS is at its budget: everything here is zero-initialised and lives in PSRAM. Only the spinlock stays internal. */
EXT_RAM_BSS_ATTR static SafetyLinkClass *s_link;
EXT_RAM_BSS_ATTR static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
EXT_RAM_BSS_ATTR static volatile bool s_cmd_cancel;
EXT_RAM_BSS_ATTR static volatile bool s_busy; /* claims held: set at start, cleared after the task released them all */
EXT_RAM_BSS_ATTR static volatile uint32_t s_last_poll_ms;
EXT_RAM_BSS_ATTR static volatile uint32_t s_token;
EXT_RAM_BSS_ATTR static volatile ctg_mode_t s_mode;
EXT_RAM_BSS_ATTR static ctg_view_t s_view;
EXT_RAM_BSS_ATTR static cgcg_cfg_snap_t s_cfg_start;

void ctg_set_link(SafetyLinkClass *link) { s_link = link; }
SafetyLinkClass *ctg_link(void) { return s_link; }
portMUX_TYPE *ctg_mux(void) { return &s_mux; }
bool ctg_busy(void) { return s_busy; }
ctg_mode_t ctg_mode(void) { return s_mode; }
uint32_t ctg_token(void) { return s_token; }
uint32_t ctg_last_poll_ms(void) { return s_last_poll_ms; }
bool ctg_cancel_requested(void) { return s_cmd_cancel; }
void ctg_request_cancel(void) { s_cmd_cancel = true; }
void ctg_view_set(const ctg_view_t *v) { s_view = *v; }

uint32_t ctg_now_ms(void) { return (uint32_t)(hal_time_now_us() / 1000u); }
void ctg_stamp_poll(void) { s_last_poll_ms = ctg_now_ms(); }

bool ctg_poll_with_token_value(uint32_t supplied)
{
    if (cgcg_token_matches(s_token, supplied)) {
        ctg_stamp_poll();
        return true;
    }
    return false;
}

/* Only a poll that carries the run token is a heartbeat. The live-amps poller (zones page, wizard steps) sends no
 * token, so it can never keep a run alive after the page that started it is gone. */
bool ctg_poll_with_token_query(httpd_req_t *req)
{
    char q[40], tv[16];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "token", tv, sizeof(tv)) == ESP_OK) {
        return ctg_poll_with_token_value((uint32_t)strtoul(tv, NULL, 10));
    }
    return false;
}

float ctg_counts_to_mv(uint16_t counts, size_t ch)
{
    float gain = safety_cfg_store_ct_cal_channel_gain(ch);
    return ((float)counts * (3.3f / 4096.0f) / gain) * 1000.0f;
}

void ctg_sample(float out[3])
{
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    bool ok = s_link && safety_link_get_status(s_link, &st) == ESP_OK && st.link_up && st.power_counts_valid;
    for (size_t i = 0; i < 3; i++) {
        out[i] = ok ? ctg_counts_to_mv(st.power_channel_counts_avg[i], i) : NAN;
    }
}

/* ---- K4 closing: relay first, then the CT_CAL heat_enable claim, then wait for the Pico's SAFETY_FLAG_RELAY ---- */
typedef struct {
    uint8_t mask;
} energize_ctx_t;

static uint32_t k4_now(void *c)
{
    (void)c;
    return ctg_now_ms();
}
static void k4_delay(void *c, uint32_t ms)
{
    (void)c;
    vTaskDelay(pdMS_TO_TICKS(ms));
}
static bool k4_relay(void *c)
{
    const energize_ctx_t *e = c;
    return zone_sweep_hw_energize(NULL, e->mask, NULL) == KILN_IO_OWNER_RELAY_OK;
}
static bool k4_acquire(void *c)
{
    (void)c;
    return heat_enable_acquire(HEAT_ENABLE_CLAIMANT_CT_CAL);
}
static bool k4_closed(void *c)
{
    (void)c;
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    return s_link && safety_link_get_status(s_link, &st) == ESP_OK && st.link_up && (st.flags & SAFETY_FLAG_RELAY) != 0u;
}
static void k4_relays_off(void *c)
{
    (void)c;
    zone_sweep_force_relays_off();
}
static void k4_release(void *c)
{
    (void)c;
    heat_enable_release(HEAT_ENABLE_CLAIMANT_CT_CAL);
}

/* heat_enable claim-limit callback (safety_poll_task): runs only if the task wedged past the energized cap. Relays
 * first, claim second; the cancel flag lets a still-alive task unwind. */
static void claim_limit_expired(void)
{
    s_cmd_cancel = true;
    zone_sweep_force_relays_off();
    heat_enable_release(HEAT_ENABLE_CLAIMANT_CT_CAL);
}

bool ctg_energize(uint8_t mask)
{
    energize_ctx_t e = {mask};
    cgcg_k4_ops_t ops = {k4_now, k4_delay, k4_relay, k4_acquire, k4_closed, k4_relays_off, k4_release, &e};
    /* Armed BEFORE the relay closes: from here the claim can never outlive the cap, whatever happens to this task. */
    heat_enable_claim_limit_arm(HEAT_ENABLE_CLAIMANT_CT_CAL, k4_now(NULL), CTG_CLAIM_LIMIT_MS, claim_limit_expired);
    cgcg_k4_result_t r = cgcg_energize_with_k4(&ops);
    if (r == CGCG_K4_NOT_CLOSED) {
        ESP_LOGW(TAG, "safety relay K4 did not close within %u ms; run aborted", (unsigned)CGCG_K4_WAIT_MS);
    } else if (r == CGCG_K4_ACQUIRE_REFUSED) {
        ESP_LOGW(TAG, "heat request could not be sent to the safety processor; run aborted");
    }
    if (r != CGCG_K4_OK) {
        heat_enable_claim_limit_disarm(HEAT_ENABLE_CLAIMANT_CT_CAL);
    }
    return r == CGCG_K4_OK;
}

/* Relays off FIRST, claim released second (heat_enable.h). Safe to call with no claim held. */
void ctg_off(void)
{
    zone_sweep_force_relays_off();
    heat_enable_release(HEAT_ENABLE_CLAIMANT_CT_CAL);
    heat_enable_claim_limit_disarm(HEAT_ENABLE_CLAIMANT_CT_CAL);
}

bool ctg_committed_row(uint16_t id, safety_cfg_param_t *out)
{
    size_t n = safety_cfg_store_param_count();
    for (size_t i = 0; i < n; i++) {
        memset(out, 0, sizeof(*out));
        if (safety_cfg_store_get_by_index(i, out) && out->param_id == id) {
            return out->set;
        }
    }
    return false;
}

void ctg_cfg_snapshot(cgcg_cfg_snap_t *out)
{
    memset(out, 0, sizeof(*out));
    uint8_t zones = zones_config_get_thermo_count();
    out->thermo_count = zones;
    for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
        uint8_t m = 0;
        if (zones_config_get_relay_mask(zi, &m)) {
            out->relay_mask[zi] = m;
        }
        m = 0;
        if (zones_config_get_ct_mask(zi, &m)) {
            out->ct_mask[zi] = m;
        }
    }
}

const char *ctg_gate(void)
{
    if (backup_import_restore_in_flight()) {
        return "a backup restore is in progress";
    }
    if (relay_authority_reset_in_flight()) {
        return "a factory reset is in progress";
    }
    bool prof = false, tune = false;
    relay_authority_heat_run_active(&prof, &tune);
    if (prof) {
        return "a firing profile is running";
    }
    if (tune) {
        return "autotune is running";
    }
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    if (!s_link || safety_link_get_status(s_link, &st) != ESP_OK || !st.link_up) {
        return "safety processor link is down";
    }
    if (st.fault_asserted || (st.diag_ever_received && st.diag_state == SAFETY_LINK_DIAG_STATE_TRIPPED)) {
        return "a safety trip is latched";
    }
    safety_cfg_param_t row;
    if (ctg_committed_row(CGC_CT_INSTALLED_PARAM_ID, &row) && row.value.u8_val == 0u) {
        return "the current sensor was marked not installed";
    }
    /* Only the relays this run commanded may be on: a manual write or another owner getting in would put a
     * foreign load on a CT and make the measurement (and the wrong-channel check) meaningless. */
    if (s_hw_io) {
        uint8_t expected = s_view.relays_on ? s_view.relay_mask : 0u;
        if (cgcg_unexpected_relays(kiln_io_get_relay_shadow(s_hw_io), expected)) {
            return "a relay changed outside this calibration";
        }
        /* The other direction: a relay this run switched on was switched off again (danger mode, a stop, a
         * relays-off command). The measurement is then idle current, so it must end and store nothing. */
        if (cgcg_relays_dropped(kiln_io_get_relay_shadow(s_hw_io), expected)) {
            return "the relays were switched off during the measurement; nothing was saved";
        }
    }
    cgcg_cfg_snap_t now;
    ctg_cfg_snapshot(&now);
    if (!cgcg_cfg_snap_equal(&s_cfg_start, &now)) {
        return "zone, relay or CT configuration changed during the calibration";
    }
    return NULL;
}

bool ctg_pico_read_param(uint16_t id, uint8_t want_type, kilnlink_param_value_t *out)
{
    uint8_t reply[KILNLINK_PARAM_MAX_LEN];
    size_t got = 0;
    if (!s_link || safety_link_get_param(s_link, id, reply, sizeof(reply), &got) != ESP_OK) {
        return false;
    }
    kilnlink_param_t m;
    if (kilnlink_param_decode(reply, got, &m) != KILNLINK_PARAM_OK || !m.found || m.type != want_type) {
        return false;
    }
    *out = m.value;
    return true;
}

/* Old calibration as the Pico enforces it (committed k_ct / zero_counts), so the old-error figure matches the running
 * firmware; falls back to the ESP record when the Pico cannot be read. */
bool ctg_get_old(uint8_t ch, float *a_fs, float *zero_mv)
{
    static const uint16_t K_IDS[SAFETY_CT_CAL_CHANNELS] = {0x0308, 0x0309, 0x030A};
    static const uint16_t Z_IDS[SAFETY_CT_CAL_CHANNELS] = {0x0302, 0x0303, 0x0304};
    if (ch < SAFETY_CT_CAL_CHANNELS) {
        kilnlink_param_value_t kv, zv;
        float gain = safety_cfg_store_ct_cal_channel_gain(ch);
        if (ctg_pico_read_param(K_IDS[ch], KILNLINK_PARAM_TYPE_F32, &kv) &&
            ctg_pico_read_param(Z_IDS[ch], KILNLINK_PARAM_TYPE_U16, &zv) && isfinite(kv.f32_val) && kv.f32_val > 0.0f &&
            isfinite(gain) && gain > 0.0f) {
            *a_fs = 1.0f / kv.f32_val;
            *zero_mv = (float)zv.u16_val * 1000.0f * (3.3f / 4096.0f) / gain;
            return true;
        }
    }
    safety_ct_cal_source_t src;
    return safety_cfg_store_get_ct_cal_input(ch, a_fs, zero_mv, &src);
}

/* ---- supervision hooks (live hardware) ---- */
static uint32_t sh_now(void *c) { (void)c; return ctg_now_ms(); }
static bool sh_grant_lost(void *c)
{
    (void)c;
    return heat_enable_reboot_hold() || heat_enable_boot_id_unseen_blocked() || heat_enable_grant_unconfirmed();
}
static float sh_ceiling(void *c) { (void)c; return zone_sweep_effective_ceiling_c(); }
static uint8_t sh_count(void *c) { (void)c; return zones_config_get_thermo_count(); }
static bool sh_relay_mask(void *c, uint8_t zi, uint8_t *m) { (void)c; return zones_config_get_relay_mask(zi, m); }
static bool sh_is_onoff(void *c, uint8_t zi)
{
    (void)c;
    zone_type_t zt;
    return zones_config_get_zone_type(zi, &zt) && zt == ZONE_TYPE_ON_OFF;
}
static bool sh_tcless(void *c, uint8_t zi) { (void)c; return zones_config_zone_is_tc_less_onoff(zi); }
static void sh_read(void *c, uint8_t zi, float *t, bool *valid) { (void)c; zone_sweep_read_zone_temp(zi, t, valid); }

const char *ctg_supervise(ctg_supervise_t *sv)
{
    static const ctg_sup_hooks_t H = {sh_now, sh_grant_lost, sh_ceiling, sh_count, sh_relay_mask, sh_is_onoff, sh_tcless,
                                      sh_read, NULL};
    return ctg_supervise_step(sv, &s_view, &H, s_last_poll_ms);
}

/* ---- start gates + claims ---- */
esp_err_t ctg_send_json(httpd_req_t *req, const char *status, const char *json)
{
    if (status) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

size_t ctg_json_escape(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (const char *c = src; c && *c && o + 2 < cap; c++) {
        if (*c == '"' || *c == '\\') {
            dst[o++] = '\\';
        }
        dst[o++] = (unsigned char)*c < 0x20u ? ' ' : *c;
    }
    if (cap) {
        dst[o] = '\0';
    }
    return o;
}

esp_err_t ctg_refuse(httpd_req_t *req, const char *status, const char *why)
{
    char buf[280];
    char esc[120];
    ctg_json_escape(esc, sizeof(esc), why);
    /* `error` is what the setup page shows; `reason` is the older single-channel page's field. Same text. */
    snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\",\"reason\":\"%s\"}", esc, esc);
    return ctg_send_json(req, status, buf);
}

esp_err_t ctg_start_preflight(httpd_req_t *req, bool *refused)
{
    *refused = true;
    if (backup_import_restore_in_flight()) {
        return ctg_refuse(req, "409 Conflict", "a backup restore is in progress");
    }
    {
        sys_mode_snapshot_t snap = {0};
        relay_authority_heat_run_active(&snap.profile_running, &snap.autotune_running);
        char r[SYSTEM_MODE_GATE_REASON_MAX];
        r[0] = '\0';
        if (system_mode_gate_check(SYS_ACTION_WRITE_ZONES_CONFIG, &snap, r, sizeof(r))) {
            return system_mode_gate_http_send_refusal(req, r);
        }
    }
    {
        cgcg_start_in_t in;
        memset(&in, 0, sizeof(in));
        in.restore_in_flight = backup_import_restore_in_flight();
        in.reset_in_flight = relay_authority_reset_in_flight();
        relay_authority_heat_run_active(&in.profile_running, &in.autotune_running);
        in.sweep_active = zones_current_sweep_is_active();
        in.cal_active = s_busy || s_task;
        {
            /* Same live-conflict refusal as a run and a sweep start: a relay shared between zones could energize
             * a heater relay under a TC-less zone's empty watch. */
            char conflict[96];
            in.zone_live_conflict = zones_config_get_live_conflict(conflict, sizeof(conflict));
        }
        in.have_hw = s_hw_io && s_hw_thermo_bus;
        in.relays_on = s_hw_io && kiln_io_get_relay_shadow(s_hw_io) != 0u;
        safety_cfg_param_t row;
        in.ct_installed = !ctg_committed_row(CGC_CT_INSTALLED_PARAM_ID, &row) || row.value.u8_val != 0u;
        safety_link_status_t st;
        memset(&st, 0, sizeof(st));
        if (s_link && safety_link_get_status(s_link, &st) == ESP_OK) {
            in.link_up = st.link_up;
            in.power_counts_valid = st.power_counts_valid;
            in.trip_latched = st.fault_asserted ||
                              (st.diag_ever_received && st.diag_state == SAFETY_LINK_DIAG_STATE_TRIPPED);
            bool known = false;
            if (safety_link_get_peer_build_status(s_link, &known, NULL, NULL, NULL, NULL, NULL, NULL, NULL) == ESP_OK) {
                in.peer_known = known;
            }
        }
        const char *refusal = cgcg_start_refusal(&in);
        if (refusal) {
            return ctg_refuse(req, "409 Conflict", refusal);
        }
    }
    /* Same claims the sweep takes: no profile/autotune may start, no other Pico config writer may run. */
    if (relay_authority_heat_sweep_claim_begin() != RELAY_HEAT_SWEEP_CLAIM_OK) {
        return ctg_refuse(req, "409 Conflict", "a firing profile or autotune is running");
    }
    if (!safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_CT_GCAL)) {
        relay_authority_heat_sweep_claim_end();
        return ctg_refuse(req, "409 Conflict", "another commissioning operation is running");
    }
    /* Busy from the instant the claims are visible, BEFORE the restore/reset re-check: a second start (or the
     * leak-alarm activity read) must see this run, and every early return clears it again. */
    s_busy = true;
    if (backup_import_restore_in_flight() || relay_authority_reset_in_flight()) {
        ctg_start_abort();
        return ctg_refuse(req, "409 Conflict", "a restore or factory reset is in progress");
    }
    if (danger_mode_blocks_start()) {
        ctg_start_abort();
        return ctg_refuse(req, "409 Conflict", "danger mode is open on the diagnostics page; close it first");
    }
    if (ota_http_heat_blocked_by_update(NULL, 0)) {
        ctg_start_abort();
        return ctg_refuse(req, "409 Conflict", "a firmware update is running; wait for it to finish");
    }
    /* Snapshot BEFORE the engine start: its start runs the gate synchronously, which compares s_cfg_start against the
     * live config (kiln 2026-11-29: a snapshot taken after refused every start). The view starts relays-off. */
    memset(&s_view, 0, sizeof(s_view));
    ctg_cfg_snapshot(&s_cfg_start);
    *refused = false;
    return ESP_OK;
}

void ctg_start_abort(void)
{
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_CT_GCAL);
    relay_authority_heat_sweep_claim_end();
    s_busy = false;
}

bool ctg_launch(void (*task_fn)(void *), ctg_mode_t mode)
{
    ctg_stamp_poll();
    s_cmd_cancel = false;
    /* Non-zero, different every run: a stale browser tab from a previous run cannot keep this one alive. */
    uint32_t t = (uint32_t)(hal_time_now_us() & 0x7FFFFFFFu) ^ (s_token * 2654435761u);
    s_token = t ? t : 1u;
    s_mode = mode;
    BaseType_t ok = xTaskCreate(task_fn, "ct_gcal", CTG_TASK_STACK, NULL, tskIDLE_PRIORITY + 2, &s_task);
    stack_margin_register("ct_gcal", &s_task, CTG_TASK_STACK);
    if (ok != pdPASS) {
        ctg_start_abort();
        return false;
    }
    return true;
}

void ctg_task_exit(void)
{
    ctg_off(); /* belt and braces: the terminal state already forced off; also drops the K4 claim */
    /* Handle first, claims second: a start that wins a released claim must never see (or clobber) this task. */
    stack_margin_task_exit(&s_task);
    s_task = NULL;
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_CT_GCAL);
    relay_authority_heat_sweep_claim_end();
    s_busy = false;
    vTaskDelete(NULL);
    for (;;) {
    }
}
