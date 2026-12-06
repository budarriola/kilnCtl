/* Guided CT calibration: HTTP + task glue around the pure ct_guided_cal_engine.c state machine.
 *
 *   POST /api/safety/commissioning/ct_guided_cal   body: action=start&ch=<0-2>[&zone=<i>] | action=amps&amps=<A>
 *                                                         | action=cancel
 *   GET  /api/safety/commissioning/ct_guided_cal   status + live per-CT mV/amps (poll while running)
 *
 * Both ADMIN tier (route_tier_table.h). The relay energize/de-energize path, the heat claim and the
 * safety-config writer guard are the zones current sweep's own (zone_sweep_hw_energize(),
 * zone_sweep_force_relays_off(), relay_authority_heat_sweep_claim_*; the writer guard id is its own, SAFETY_CFG_WRITER_CT_GCAL), so a
 * sweep, a profile, an autotune and this run exclude one another. Only the relay the CT watches is
 * energized; heat goes through the normal owner path. The durable write happens strictly after the
 * relays are off and the Pico's write window has passed (engine: SETTLING -> COMMITTING). */

#include "zones_thermo_mask.h"
#include "ct_guided_cal_http.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "backup_restore_state.h"
#include "ct_gain_write.h"
#include "ct_guided_cal_engine.h"
#include "ct_guided_cal_glue.h"
#include "heat_enable.h"
#include "kiln_io.h"
#include "kilnlink/kilnlink_param.h"
#include "hal_time.h"
#include "http_auth_http.h"
#include "http_form.h"
#include "relay_authority.h"
#include "safety_cfg_store.h"
#include "safety_cfg_write.h"
#include "safety_cfg_writer_guard.h"
#include "safety_link.h"
#include "stack_margin.h"
#include "system_mode_gate.h"
#include "system_mode_gate_http.h"
#include "zones_config_accessors.h"
#include "zones_config_query.h"
#include "zones_http_internal.h"

#include "wifi_provision_http.h"

#define TAG "ct_gcal"
#define CGC_TASK_STACK 6144
#define CGC_CT_MAP_PARAM_ID(ch) ((uint16_t)(0x0106u + (ch)))
#define CGC_CT_INSTALLED_PARAM_ID 0x0109u

/* DRAM BSS is at its budget: everything here is zero-initialised and lives in PSRAM. Only the spinlock stays internal. */
EXT_RAM_BSS_ATTR static SafetyLinkClass *s_link;
EXT_RAM_BSS_ATTR static cgc_t s_cgc; /* owned by the task while it runs; the handler owns it while idle */
EXT_RAM_BSS_ATTR static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
EXT_RAM_BSS_ATTR static cgc_t s_snap; /* copy published by the task after every tick, read by GET */
EXT_RAM_BSS_ATTR static volatile bool s_cmd_cancel;
EXT_RAM_BSS_ATTR static volatile float s_cmd_amps;
EXT_RAM_BSS_ATTR static volatile bool s_cmd_amps_set;
EXT_RAM_BSS_ATTR static volatile bool s_busy; /* claims held: set at start, cleared after the task released them all */
EXT_RAM_BSS_ATTR static volatile uint32_t s_last_poll_ms; /* last GET status poll (dead-man heartbeat) */
#define CGC_POLL_DEADMAN_MS 15000u
EXT_RAM_BSS_ATTR static uint8_t s_zone_p1;    /* zone index + 1; 0 = wizard run (no zone) */
EXT_RAM_BSS_ATTR static volatile uint32_t s_token; /* run token returned by start; only polls carrying it stamp the dead-man */
EXT_RAM_BSS_ATTR static volatile bool s_cmd_confirm;
EXT_RAM_BSS_ATTR static cgcg_cfg_snap_t s_cfg_start; /* zone/relay/CT config the run started against */
/* Independent claim expiry: the longest the CT_CAL claim may legitimately live is the energized cap plus the
 * 2 s off baseline, the amps entry and a margin. A wedged cgc_task cannot hold K4 past it. */
#define CGC_CLAIM_LIMIT_MS (CGC_ON_MAX_MS + 25000u)

/* ---- hooks ----------------------------------------------------------- */
static uint32_t h_now(void *c)
{
    (void)c;
    return (uint32_t)(hal_time_now_us() / 1000u);
}

static float counts_to_mv(uint16_t counts, size_t ch)
{
    float gain = safety_cfg_store_ct_cal_channel_gain(ch);
    return ((float)counts * (3.3f / 4096.0f) / gain) * 1000.0f;
}

static void h_sample(void *c, float out[3])
{
    (void)c;
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    bool ok = s_link && safety_link_get_status(s_link, &st) == ESP_OK && st.link_up && st.power_counts_valid;
    for (size_t i = 0; i < 3; i++) {
        out[i] = ok ? counts_to_mv(st.power_channel_counts_avg[i], i) : NAN;
    }
}

/* ---- K4 closing: relay first, then the CT_CAL heat_enable claim, then wait for the Pico's SAFETY_FLAG_RELAY ---- */
typedef struct {
    uint8_t mask;
    void *ctx;
} energize_ctx_t;

static uint32_t k4_now(void *c)
{
    (void)c;
    return (uint32_t)(hal_time_now_us() / 1000u);
}
static void k4_delay(void *c, uint32_t ms)
{
    (void)c;
    vTaskDelay(pdMS_TO_TICKS(ms));
}
static bool k4_relay(void *c)
{
    const energize_ctx_t *e = c;
    return zone_sweep_hw_energize(e->ctx, e->mask, NULL) == KILN_IO_OWNER_RELAY_OK;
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

/* heat_enable claim-limit callback (safety_poll_task): runs only if cgc_task wedged past the energized cap. Relays
 * first, claim second; the cancel flag lets a still-alive task unwind. */
static void claim_limit_expired(void)
{
    s_cmd_cancel = true;
    zone_sweep_force_relays_off();
    heat_enable_release(HEAT_ENABLE_CLAIMANT_CT_CAL);
}

static bool h_energize(void *c, uint8_t mask)
{
    energize_ctx_t e = {mask, c};
    cgcg_k4_ops_t ops = {k4_now, k4_delay, k4_relay, k4_acquire, k4_closed, k4_relays_off, k4_release, &e};
    /* Armed BEFORE the relay closes: from here the claim can never outlive the cap, whatever happens to this task. */
    heat_enable_claim_limit_arm(HEAT_ENABLE_CLAIMANT_CT_CAL, k4_now(NULL), CGC_CLAIM_LIMIT_MS, claim_limit_expired);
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

/* Relays off FIRST, claim released second (heat_enable.h). Safe to call with no claim held. The engine's SETTLING
 * window (5 s) keeps the durable write more than 2 s after this release. */
static void h_off(void *c)
{
    (void)c;
    zone_sweep_force_relays_off();
    heat_enable_release(HEAT_ENABLE_CLAIMANT_CT_CAL);
    heat_enable_claim_limit_disarm(HEAT_ENABLE_CLAIMANT_CT_CAL);
}

static bool committed_row(uint16_t id, safety_cfg_param_t *out);

static void cfg_snapshot(cgcg_cfg_snap_t *out)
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

static const char *h_gate(void *c)
{
    (void)c;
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
    if (committed_row(CGC_CT_INSTALLED_PARAM_ID, &row) && row.value.u8_val == 0u) {
        return "the current sensor was marked not installed";
    }
    /* Only the relays this run commanded may be on: a manual write or another owner getting in would put a
     * foreign load on a CT and make the measurement (and the wrong-channel check) meaningless. */
    if (s_hw_io) {
        uint8_t expected = s_cgc.relays_on ? s_cgc.relay_mask : 0u;
        if (cgcg_unexpected_relays(kiln_io_get_relay_shadow(s_hw_io), expected)) {
            return "a relay changed outside this calibration";
        }
    }
    cgcg_cfg_snap_t now;
    cfg_snapshot(&now);
    if (!cgcg_cfg_snap_equal(&s_cfg_start, &now)) {
        return "zone, relay or CT configuration changed during the calibration";
    }
    return NULL;
}

/* Blocking read of one committed Pico param. false = link error / unknown id / wrong type. */
static bool pico_read_param(uint16_t id, uint8_t want_type, kilnlink_param_value_t *out)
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

/* Old calibration as the Pico enforces it (committed k_ct / zero_counts), so the old-error figure matches the
 * running firmware; falls back to the ESP record when the Pico cannot be read. */
static bool h_get_old(void *c, uint8_t ch, float *a_fs, float *zero_mv)
{
    (void)c;
    static const uint16_t K_IDS[SAFETY_CT_CAL_CHANNELS] = {0x0308, 0x0309, 0x030A};
    static const uint16_t Z_IDS[SAFETY_CT_CAL_CHANNELS] = {0x0302, 0x0303, 0x0304};
    if (ch < SAFETY_CT_CAL_CHANNELS) {
        kilnlink_param_value_t kv, zv;
        float gain = safety_cfg_store_ct_cal_channel_gain(ch);
        if (pico_read_param(K_IDS[ch], KILNLINK_PARAM_TYPE_F32, &kv) &&
            pico_read_param(Z_IDS[ch], KILNLINK_PARAM_TYPE_U16, &zv) && isfinite(kv.f32_val) && kv.f32_val > 0.0f &&
            isfinite(gain) && gain > 0.0f) {
            *a_fs = 1.0f / kv.f32_val;
            *zero_mv = (float)zv.u16_val * 1000.0f * (3.3f / 4096.0f) / gain;
            return true;
        }
    }
    safety_ct_cal_source_t src;
    return safety_cfg_store_get_ct_cal_input(ch, a_fs, zero_mv, &src);
}

static bool committed_row(uint16_t id, safety_cfg_param_t *out)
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

/* committed ct_topology (param 0x031F, 0=per_zone, 1=summed); unset reads as per_zone, as everywhere else. */
static bool topology_is_summed(void)
{
    safety_cfg_param_t row;
    return committed_row(0x031Fu, &row) && row.value.u8_val != 0u;
}

static bool h_commit(void *c, uint8_t ch, float a_fs, float zero_mv, char *reason, unsigned cap)
{
    (void)c;
    float gain = safety_cfg_store_ct_cal_channel_gain(ch);
    float k = 0.0f;
    uint16_t zc = 0;
    if (!safety_ct_cal_convert(a_fs, zero_mv, gain, &k, &zc)) {
        snprintf(reason, cap, "calibration rejected by the safety range check");
        return false;
    }
    /* stage + COMMIT + forced read-back; i_normal_a is rescaled into the same transaction (ct_gain_write.h) */
    float k_old_pico = 0.0f;
    {
        kilnlink_param_value_t kv;
        if (pico_read_param((uint16_t)(0x0308u + ch), KILNLINK_PARAM_TYPE_F32, &kv) && isfinite(kv.f32_val)) {
            k_old_pico = kv.f32_val;
        }
    }
    char why[96] = {0};
    if (!ct_gain_write_apply(s_link, ch, k, zc, true, k_old_pico, why, sizeof(why))) {
        snprintf(reason, cap, "%s", why[0] ? why : "write to safety processor failed");
        return false;
    }
    esp_err_t nvs_err = ESP_OK;
    if (!safety_cfg_store_set_ct_cal_input(ch, a_fs, zero_mv, SAFETY_CT_CAL_SOURCE_MANUAL, NULL, NULL, &nvs_err) ||
        nvs_err != ESP_OK) {
        ESP_LOGW(TAG, "CT cal applied on the Pico but the ESP record did not persist (%s)", esp_err_to_name(nvs_err));
    }
    return true;
}

static const cgc_hooks_t HOOKS = {h_now, h_sample, h_energize, h_off, h_gate, h_get_old, h_commit, NULL};

/* ---- task ------------------------------------------------------------ */
static void publish_snapshot(void)
{
    portENTER_CRITICAL(&s_mux);
    s_snap = s_cgc;
    portEXIT_CRITICAL(&s_mux);
}

/* Energized-window supervision, same cadence and rules as a sweep zone: a zone at its ceiling or with a lost
 * thermocouple, or a heat_enable hold, ends the run and drops the relays (the engine's cancel path forces off). */
typedef struct {
    cgcg_temp_watch_t w[CGCG_ZONES];
    uint32_t last_ms;
    bool armed;
} supervise_t;

static uint8_t watch_mask(void)
{
    uint8_t zones = zones_config_get_thermo_count();
    uint8_t all = 0;
    for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
        all |= (uint8_t)(1u << zi);
    }
    if (s_zone_p1 != 0u) {
        /* The chosen zone plus every HEATER zone sharing a relay being energized: a heater must always be watched. */
        uint8_t sel = (uint8_t)(1u << (s_zone_p1 - 1u));
        for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
            uint8_t rm = 0;
            zone_type_t zt;
            if (zones_config_get_zone_type(zi, &zt) && zt == ZONE_TYPE_ON_OFF) {
                continue;
            }
            if (!zones_config_get_relay_mask(zi, &rm) || (rm & s_cgc.relay_mask)) {
                sel |= (uint8_t)(1u << zi);
            }
        }
        return sel;
    }
    uint8_t hit = 0;
    for (uint8_t zi = 0; zi < zones && zi < CGCG_ZONES; zi++) {
        uint8_t rm = 0;
        if (zones_config_get_relay_mask(zi, &rm) && (rm & s_cgc.relay_mask)) {
            hit |= (uint8_t)(1u << zi);
        }
    }
    return hit ? hit : all;
}

/* Returns an abort reason, or NULL. Call each task iteration. */
static const char *supervise_step(supervise_t *sv)
{
    if (!s_cgc.relays_on) {
        sv->armed = false;
        return NULL;
    }
    uint32_t now = k4_now(NULL);
    if (sv->armed && (uint32_t)(now - sv->last_ms) < CGCG_TEMP_POLL_MS) {
        return NULL;
    }
    if (!sv->armed) {
        for (size_t i = 0; i < CGCG_ZONES; i++) {
            cgcg_temp_watch_reset(&sv->w[i]);
        }
        sv->armed = true;
    }
    sv->last_ms = now;
    if (heat_enable_reboot_hold() || heat_enable_boot_id_unseen_blocked() || heat_enable_grant_unconfirmed()) {
        return "safety processor lost the heat grant; relays dropped";
    }
    if (cgcg_poll_stale(now, s_last_poll_ms, CGC_POLL_DEADMAN_MS)) {
        return "browser stopped polling; relays dropped";
    }
    float ceiling = zone_sweep_effective_ceiling_c();
    uint8_t mask = watch_mask();
    for (uint8_t zi = 0; zi < CGCG_ZONES; zi++) {
        if (!(mask & (1u << zi))) {
            continue;
        }
        /* A TC-less ON/OFF zone (thermo_mask 0) has no temperature to watch; it would read as
         * CGCG_TEMP_LOST. Calibrating only such a zone's relay runs with an empty watch set: no heater. */
        if (zones_config_zone_is_tc_less_onoff(zi)) {
            continue;
        }
        float t = NAN;
        bool valid = false;
        zone_sweep_read_zone_temp(zi, &t, &valid);
        cgcg_temp_verdict_t v = cgcg_temp_watch_step(&sv->w[zi], t, valid, ceiling);
        if (v == CGCG_TEMP_CEILING) {
            return "zone temperature reached its ceiling; relays dropped";
        }
        if (v == CGCG_TEMP_LOST) {
            return "zone thermocouple lost; relays dropped";
        }
    }
    return NULL;
}

static void cgc_task(void *arg)
{
    (void)arg;
    supervise_t sv;
    memset(&sv, 0, sizeof(sv));
    char abort_reason[sizeof(s_cgc.reason)];
    abort_reason[0] = '\0';
    while (true) {
        const char *ar = supervise_step(&sv);
        if (ar && !abort_reason[0]) {
            snprintf(abort_reason, sizeof(abort_reason), "%s", ar);
            s_cmd_cancel = true;
        }
        if (s_cmd_cancel) {
            cgc_cancel(&s_cgc);
        }
        if (s_cmd_confirm) {
            s_cmd_confirm = false;
            (void)cgc_confirm(&s_cgc);
        }
        if (s_cmd_amps_set) {
            s_cmd_amps_set = false;
            (void)cgc_submit_amps(&s_cgc, s_cmd_amps);
        }
        bool active = cgc_tick(&s_cgc);
        if (abort_reason[0] && s_cgc.state == CGC_CANCELLED) {
            snprintf(s_cgc.reason, sizeof(s_cgc.reason), "%s", abort_reason);
        }
        publish_snapshot();
        if (!active) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    h_off(NULL); /* belt and braces: the terminal state already forced off; also drops the K4 claim */
    /* Handle first, claims second: a start that wins a released claim must never see (or clobber) this task. */
    stack_margin_task_exit(&s_task);
    s_task = NULL;
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_CT_GCAL);
    relay_authority_heat_sweep_claim_end();
    s_busy = false;
    vTaskDelete(NULL);
}

/* ---- relay / channel resolution -------------------------------------- */
static bool committed_map_relay(uint8_t ch, uint8_t *relay_id)
{
    size_t n = safety_cfg_store_param_count();
    for (size_t i = 0; i < n; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || row.param_id != CGC_CT_MAP_PARAM_ID(ch)) {
            continue;
        }
        if (!row.set || row.value.u8_val > 3u) {
            return false;
        }
        *relay_id = row.value.u8_val;
        return true;
    }
    return false;
}

/* Returns NULL and fills (relay_mask) or a refusal text. zone < 0: wizard mode (committed map). */
static const char *resolve_relay(uint8_t ch, int zone, uint8_t *relay_mask)
{
    if (zone >= 0) {
        uint8_t rm = 0, cm = 0;
        if (zone >= (int)zones_config_get_thermo_count() || !zones_config_get_relay_mask((uint8_t)zone, &rm) ||
            !zones_config_get_ct_mask((uint8_t)zone, &cm)) {
            return "unknown zone";
        }
        if (rm == 0u) {
            return "zone has no relay";
        }
        if (!(cm & (1u << ch))) {
            return "that CT is not assigned to this zone";
        }
        if ((rm & (rm - 1u)) != 0u) {
            return "zone has several relays; calibrate from the setup wizard instead";
        }
        *relay_mask = rm;
        return NULL;
    }
    if (topology_is_summed()) {
        return "summed CT topology is not supported by guided calibration";
    }
    uint8_t rid = 0;
    if (!committed_map_relay(ch, &rid)) {
        return "set and commit the per-relay CT channel mapping in setup step 8 first";
    }
    *relay_mask = (uint8_t)(1u << rid);
    return NULL;
}

/* ---- handlers -------------------------------------------------------- */
static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json)
{
    if (status) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t refuse(httpd_req_t *req, const char *status, const char *why)
{
    char buf[200];
    char esc[120];
    size_t o = 0;
    for (const char *c = why; *c && o + 2 < sizeof(esc); c++) {
        if (*c == '"' || *c == '\\') {
            esc[o++] = '\\';
        }
        esc[o++] = *c;
    }
    esc[o] = '\0';
    snprintf(buf, sizeof(buf), "{\"ok\":false,\"reason\":\"%s\"}", esc);
    return send_json(req, status, buf);
}

static esp_err_t start_locked(httpd_req_t *req, uint8_t ch, int zone)
{
    esp_err_t gate_err;
    if (backup_import_restore_in_flight()) {
        return refuse(req, "409 Conflict", "a backup restore is in progress");
    }
    {
        sys_mode_snapshot_t snap = {0};
        relay_authority_heat_run_active(&snap.profile_running, &snap.autotune_running);
        char r[SYSTEM_MODE_GATE_REASON_MAX];
        r[0] = '\0';
        if (system_mode_gate_check(SYS_ACTION_WRITE_ZONES_CONFIG, &snap, r, sizeof(r))) {
            gate_err = system_mode_gate_http_send_refusal(req, r);
            return gate_err;
        }
    }
    uint8_t mask = 0;
    const char *bad = resolve_relay(ch, zone, &mask);
    if (bad) {
        return refuse(req, "409 Conflict", bad);
    }
    {
        cgcg_start_in_t in;
        memset(&in, 0, sizeof(in));
        in.restore_in_flight = backup_import_restore_in_flight();
        in.reset_in_flight = relay_authority_reset_in_flight();
        relay_authority_heat_run_active(&in.profile_running, &in.autotune_running);
        in.sweep_active = zones_current_sweep_is_active();
        in.cal_active = s_busy || s_task || cgc_is_active(&s_cgc);
        {
            /* Same live-conflict refusal as a run and a sweep start: a relay shared between zones could energize
             * a heater relay under a TC-less zone's empty watch. */
            char conflict[96];
            in.zone_live_conflict = zones_config_get_live_conflict(conflict, sizeof(conflict));
        }
        in.have_hw = s_hw_io && s_hw_thermo_bus;
        in.relays_on = s_hw_io && kiln_io_get_relay_shadow(s_hw_io) != 0u;
        safety_cfg_param_t row;
        in.ct_installed = !committed_row(CGC_CT_INSTALLED_PARAM_ID, &row) || row.value.u8_val != 0u;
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
            return refuse(req, "409 Conflict", refusal);
        }
    }
    /* Same claims the sweep takes: no profile/autotune may start, no other Pico config writer may run. */
    if (relay_authority_heat_sweep_claim_begin() != RELAY_HEAT_SWEEP_CLAIM_OK) {
        return refuse(req, "409 Conflict", "a firing profile or autotune is running");
    }
    if (!safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_CT_GCAL)) {
        relay_authority_heat_sweep_claim_end();
        return refuse(req, "409 Conflict", "another commissioning operation is running");
    }
    /* Busy from the instant the claims are visible, BEFORE the restore/reset re-check: a second start (or the
     * leak-alarm activity read) must see this run, and every early return below clears it again. */
    s_busy = true;
    /* Publish-then-check, as the sweep does: a restore or factory reset that began before the claims were visible
     * must see us, and we must see it. */
    if (backup_import_restore_in_flight() || relay_authority_reset_in_flight()) {
        (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_CT_GCAL);
        relay_authority_heat_sweep_claim_end();
        s_busy = false;
        return refuse(req, "409 Conflict", "a restore or factory reset is in progress");
    }
    /* Snapshot BEFORE cgc_start: cgc_start runs h_gate synchronously, and h_gate compares s_cfg_start against the
     * live config. Taken after, the first gate compared a zeroed (or previous run's) snapshot and refused every
     * start with "zone, relay or CT configuration changed during the calibration" (kiln 2026-11-29). */
    cfg_snapshot(&s_cfg_start);
    cgc_init(&s_cgc, &HOOKS);
    const char *why = cgc_start(&s_cgc, ch, mask);
    if (why) {
        (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_CT_GCAL);
        relay_authority_heat_sweep_claim_end();
        s_busy = false;
        return refuse(req, "409 Conflict", why);
    }
    s_last_poll_ms = k4_now(NULL);
    s_cmd_cancel = false;
    s_cmd_amps_set = false;
    s_cmd_confirm = false;
    {
        /* Non-zero, different every run: a stale browser tab from a previous run cannot keep this one alive. */
        uint32_t t = (uint32_t)(hal_time_now_us() & 0x7FFFFFFFu) ^ (s_token * 2654435761u);
        s_token = t ? t : 1u;
    }
    s_zone_p1 = zone >= 0 ? (uint8_t)(zone + 1) : 0u;
    publish_snapshot();
    BaseType_t ok = xTaskCreate(cgc_task, "ct_gcal", CGC_TASK_STACK, NULL, tskIDLE_PRIORITY + 2, &s_task);
    stack_margin_register("ct_gcal", &s_task, CGC_TASK_STACK);
    if (ok != pdPASS) {
        (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_CT_GCAL);
        relay_authority_heat_sweep_claim_end();
        s_busy = false;
        s_cgc.state = CGC_IDLE;
        publish_snapshot(); /* the poll must read idle, not the stale "sampling_off" published above */
        return refuse(req, "500 Internal Server Error", "failed to start calibration task");
    }
    char tok[48];
    snprintf(tok, sizeof(tok), "{\"ok\":true,\"token\":%lu}", (unsigned long)s_token);
    return send_json(req, NULL, tok);
}

static esp_err_t post_handler(httpd_req_t *req)
{
    char body[96];
    if (req->content_len <= 0 || (size_t)req->content_len >= sizeof(body)) {
        return refuse(req, "400 Bad Request", "missing or oversized body");
    }
    int got = httpd_req_recv(req, body, req->content_len);
    if (got != req->content_len) {
        return refuse(req, "400 Bad Request", "short body");
    }
    body[got] = '\0';
    char act[12] = {0}, t[16] = {0};
    if (http_form_find_field(body, "action", act, sizeof(act)) < 0) {
        return refuse(req, "400 Bad Request", "expected action=start|amps|cancel");
    }
    if (strcmp(act, "cancel") == 0) {
        s_cmd_cancel = true;
        return send_json(req, NULL, "{\"ok\":true}");
    }
    if (strcmp(act, "confirm") == 0) {
        cgc_t csnap;
        portENTER_CRITICAL(&s_mux);
        csnap = s_snap;
        portEXIT_CRITICAL(&s_mux);
        if (csnap.state != CGC_CONFIRM) {
            return refuse(req, "409 Conflict", "no result is waiting for confirmation");
        }
        s_cmd_confirm = true;
        return send_json(req, NULL, "{\"ok\":true}");
    }
    if (strcmp(act, "amps") == 0) {
        char *end = NULL;
        if (http_form_find_field(body, "amps", t, sizeof(t)) < 0) {
            return refuse(req, "400 Bad Request", "amps missing");
        }
        float a = strtof(t, &end);
        if (end == t || *end != '\0' || !isfinite(a) || a < CGC_I_REF_MIN_A || a > CGC_I_REF_MAX_A) {
            return refuse(req, "400 Bad Request", "amps must be a number between 0.05 and 2000");
        }
        cgc_t snap;
        portENTER_CRITICAL(&s_mux);
        snap = s_snap;
        portEXIT_CRITICAL(&s_mux);
        if (snap.state != CGC_SAMPLING_OFF && snap.state != CGC_ENERGIZED && snap.state != CGC_SAMPLING_ON &&
            snap.state != CGC_AWAIT_AMPS && snap.state != CGC_CONFIRM) {
            return refuse(req, "409 Conflict", "not waiting for a current reading");
        }
        s_cmd_amps = a;
        s_cmd_amps_set = true;
        return send_json(req, NULL, "{\"ok\":true}");
    }
    if (strcmp(act, "start") == 0) {
        char *end = NULL;
        if (http_form_find_field(body, "ch", t, sizeof(t)) < 0) {
            return refuse(req, "400 Bad Request", "ch missing");
        }
        long ch = strtol(t, &end, 10);
        if (end == t || *end != '\0' || ch < 0 || ch >= (long)CGC_CHANNELS) {
            return refuse(req, "400 Bad Request", "ch must be 0, 1 or 2");
        }
        int zone = -1;
        char zt[8] = {0};
        if (http_form_find_field(body, "zone", zt, sizeof(zt)) >= 0) {
            zone = (int)strtol(zt, NULL, 10);
            if (zone < 0 || zone > 7) {
                return refuse(req, "400 Bad Request", "zone out of range");
            }
        }
        return start_locked(req, (uint8_t)ch, zone);
    }
    return refuse(req, "400 Bad Request", "unknown action");
}

static const char *json_f(char *b, size_t n, float v, int dec)
{
    if (!isfinite(v)) {
        snprintf(b, n, "null");
    } else {
        snprintf(b, n, "%.*f", dec, (double)v);
    }
    return b;
}

static esp_err_t get_handler(httpd_req_t *req)
{
    cgc_t s;
    {
        /* Only a poll that carries the run token is a heartbeat. The live-amps poller (zones page, wizard steps)
         * sends no token, so it can never keep a run alive after the page that started it is gone. */
        char q[40], tv[16];
        if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
            httpd_query_key_value(q, "token", tv, sizeof(tv)) == ESP_OK) {
            if (cgcg_token_matches(s_token, (uint32_t)strtoul(tv, NULL, 10))) {
                s_last_poll_ms = k4_now(NULL);
            }
        }
    }
    portENTER_CRITICAL(&s_mux);
    s = s_snap;
    portEXIT_CRITICAL(&s_mux);
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    bool have = s_link && safety_link_get_status(s_link, &st) == ESP_OK && st.power_counts_valid;
    char buf[960];
    char rs[2 * sizeof(s.reason) + 1];
    {
        size_t o = 0;
        for (const char *q = s.reason; *q && o + 2 < sizeof(rs); q++) {
            if (*q == '"' || *q == '\\') {
                rs[o++] = '\\';
            }
            rs[o++] = (unsigned char)*q < 0x20u ? ' ' : *q;
        }
        rs[o] = '\0';
    }
    char a[3][16], b[3][16], c[3][16], d[16], e[16], f[16], g[16], h[16], i[16], j[16], k[16];
    int n = snprintf(buf, sizeof(buf),
                     "{\"ok\":true,\"state\":\"%s\",\"active\":%s,\"ch\":%u,\"zone\":%d,\"relay_mask\":%u,"
                     "\"energized\":%s,\"on_max_s\":%u,\"reason\":\"%s\",",
                     cgc_state_name(s.state), cgc_is_active(&s) ? "true" : "false", (unsigned)s.ch,
                     s_zone_p1 == 0u ? -1 : (int)s_zone_p1 - 1, (unsigned)s.relay_mask,
                     s.relays_on ? "true" : "false", (unsigned)(CGC_ON_MAX_MS / 1000u), rs);
    n += snprintf(buf + n, sizeof(buf) - (size_t)n, "\"off_mv\":[%s,%s,%s],\"live_mv\":[%s,%s,%s],\"live_a\":[%s,%s,%s],",
                  json_f(a[0], 16, cgc_is_active(&s) || s.have_result ? s.off_mv[0] : NAN, 2),
                  json_f(a[1], 16, cgc_is_active(&s) || s.have_result ? s.off_mv[1] : NAN, 2),
                  json_f(a[2], 16, cgc_is_active(&s) || s.have_result ? s.off_mv[2] : NAN, 2),
                  json_f(b[0], 16, have ? counts_to_mv(st.power_channel_counts_avg[0], 0) : NAN, 2),
                  json_f(b[1], 16, have ? counts_to_mv(st.power_channel_counts_avg[1], 1) : NAN, 2),
                  json_f(b[2], 16, have ? counts_to_mv(st.power_channel_counts_avg[2], 2) : NAN, 2),
                  json_f(c[0], 16, st.current_a[0], 3), json_f(c[1], 16, st.current_a[1], 3),
                  json_f(c[2], 16, st.current_a[2], 3));
    n += snprintf(buf + n, sizeof(buf) - (size_t)n,
                  "\"dominant_ch\":%d,\"i_ref_a\":%s,\"new_a_fs\":%s,\"new_zero_mv\":%s,\"old_a_fs\":%s,"
                  "\"old_zero_mv\":%s,\"old_err_pct\":%s,\"change_pct\":%s,\"confirm_max_s\":%u,\"on_mv\":%s}",
                  s.dominant_ch == 0xFFu ? -1 : (int)s.dominant_ch, json_f(d, 16, s.have_result ? s.i_ref_a : NAN, 3),
                  json_f(e, 16, s.have_result ? s.a_fs_new : NAN, 3), json_f(f, 16, s.have_result ? s.zero_mv_new : NAN, 2),
                  json_f(g, 16, s.have_old ? s.a_fs_old : NAN, 3), json_f(h, 16, s.have_old ? s.zero_mv_old : NAN, 2),
                  json_f(i, 16, s.have_old ? s.old_err_pct : NAN, 1),
                  json_f(k, 16, s.have_old && s.have_result ? s.change_pct : NAN, 1),
                  (unsigned)(CGC_CONFIRM_MAX_MS / 1000u), json_f(j, 16, s.have_result ? s.on_mv[s.ch] : NAN, 2));
    (void)n;
    return send_json(req, NULL, buf);
}

bool ct_guided_cal_http_is_active(void)
{
    return s_busy;
}

esp_err_t ct_guided_cal_http_start(SafetyLinkClass *link_or_null)
{
    s_link = link_or_null;
    httpd_handle_t server = wifi_provision_http_get_server();
    if (!server) {
        return ESP_ERR_INVALID_STATE;
    }
    static const httpd_uri_t get_uri = {
        .uri = "/api/safety/commissioning/ct_guided_cal", .method = HTTP_GET, .handler = get_handler};
    static const httpd_uri_t post_uri = {
        .uri = "/api/safety/commissioning/ct_guided_cal", .method = HTTP_POST, .handler = post_handler};
    esp_err_t err = kiln_http_register(server, &get_uri);
    if (err == ESP_OK) {
        err = kiln_http_register(server, &post_uri);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "route registration failed: %s", esp_err_to_name(err));
    }
    return err;
}
