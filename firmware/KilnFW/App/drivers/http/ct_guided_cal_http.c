/* Guided CT calibration: HTTP + task glue around the pure ct_guided_cal_engine.c state machine.
 *
 *   POST /api/safety/commissioning/ct_guided_cal   body: action=start&ch=<0-2>[&zone=<i>] | action=amps&amps=<A>
 *                                                         | action=cancel
 *   GET  /api/safety/commissioning/ct_guided_cal   status + live per-CT mV/amps (poll while running)
 *
 * Both ADMIN tier (route_tier_table.h). The relay energize/de-energize path, the heat claim and the
 * safety-config writer guard are the zones current sweep's own (zone_sweep_hw_energize(),
 * zone_sweep_force_relays_off(), relay_authority_heat_sweep_claim_*, SAFETY_CFG_WRITER_SWEEP), so a
 * sweep, a profile, an autotune and this run exclude one another. Only the relay the CT watches is
 * energized; heat goes through the normal owner path. The durable write happens strictly after the
 * relays are off and the Pico's write window has passed (engine: SETTLING -> COMMITTING). */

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
#include "ct_guided_cal_engine.h"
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
#define CGC_ZONE_NONE 0xFFu

static SafetyLinkClass *s_link;
EXT_RAM_BSS_ATTR static cgc_t s_cgc; /* owned by the task while it runs; the handler owns it while idle */
static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
EXT_RAM_BSS_ATTR static cgc_t s_snap;                  /* copy published by the task after every tick, read by GET */
static volatile bool s_cmd_cancel;
static volatile float s_cmd_amps;
static volatile bool s_cmd_amps_set;
static uint8_t s_zone = CGC_ZONE_NONE;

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

static bool h_energize(void *c, uint8_t mask)
{
    return zone_sweep_hw_energize(c, mask, NULL) == KILN_IO_OWNER_RELAY_OK;
}

static void h_off(void *c)
{
    (void)c;
    zone_sweep_force_relays_off();
}

static const char *h_gate(void *c)
{
    (void)c;
    if (backup_import_restore_in_flight()) {
        return "a backup restore is in progress";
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
    return NULL;
}

static bool h_get_old(void *c, uint8_t ch, float *a_fs, float *zero_mv)
{
    (void)c;
    safety_ct_cal_source_t src;
    return safety_cfg_store_get_ct_cal_input(ch, a_fs, zero_mv, &src);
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
    static const uint16_t K_IDS[SAFETY_CT_CAL_CHANNELS] = {0x0308, 0x0309, 0x030A};
    static const uint16_t Z_IDS[SAFETY_CT_CAL_CHANNELS] = {0x0302, 0x0303, 0x0304};
    safety_cfg_post_pair_t pairs[2];
    pairs[0].param_id = K_IDS[ch];
    snprintf(pairs[0].value_text, sizeof(pairs[0].value_text), "%.9g", (double)k);
    pairs[1].param_id = Z_IDS[ch];
    snprintf(pairs[1].value_text, sizeof(pairs[1].value_text), "%u", (unsigned)zc);
    char why[96] = {0};
    /* stage + COMMIT + forced read-back, the ct_cal endpoint's own path */
    if (!safety_cfg_write_apply_pairs(s_link, pairs, 2, true, why, sizeof(why), NULL)) {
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

static void cgc_task(void *arg)
{
    (void)arg;
    while (true) {
        if (s_cmd_cancel) {
            cgc_cancel(&s_cgc);
        }
        if (s_cmd_amps_set) {
            s_cmd_amps_set = false;
            (void)cgc_submit_amps(&s_cgc, s_cmd_amps);
        }
        bool active = cgc_tick(&s_cgc);
        publish_snapshot();
        if (!active) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    zone_sweep_force_relays_off(); /* belt and braces: the terminal state already forced off */
    stack_margin_task_exit(&s_task);
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_SWEEP);
    relay_authority_heat_sweep_claim_end();
    s_task = NULL;
    vTaskDelete(NULL);
}

/* ---- relay / channel resolution -------------------------------------- */
/* committed ct_topology (param 0x031F, 0=per_zone, 1=summed); unset reads as per_zone, as everywhere else. */
static bool topology_is_summed(void)
{
    size_t n = safety_cfg_store_param_count();
    for (size_t i = 0; i < n; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (safety_cfg_store_get_by_index(i, &row) && row.param_id == 0x031Fu) {
            return row.set && row.value.u8_val != 0u;
        }
    }
    return false;
}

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
        return "summed CT topology: calibrate from the zones page, per zone";
    }
    uint8_t rid = 0;
    if (!committed_map_relay(ch, &rid)) {
        return "this CT has no committed relay mapping (run the current sweep first)";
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
        if (!system_mode_gate_check(SYS_ACTION_WRITE_ZONES_CONFIG, &snap, r, sizeof(r))) {
            gate_err = system_mode_gate_http_send_refusal(req, r);
            return gate_err;
        }
    }
    if (s_task || cgc_is_active(&s_cgc) || zones_current_sweep_is_active()) {
        return refuse(req, "409 Conflict", "a calibration or current sweep is already running");
    }
    uint8_t mask = 0;
    const char *bad = resolve_relay(ch, zone, &mask);
    if (bad) {
        return refuse(req, "409 Conflict", bad);
    }
    if (h_gate(NULL) != NULL) {
        return refuse(req, "409 Conflict", h_gate(NULL));
    }
    /* Same claims the sweep takes: no profile/autotune may start, no other Pico config writer may run. */
    if (relay_authority_heat_sweep_claim_begin() != RELAY_HEAT_SWEEP_CLAIM_OK) {
        return refuse(req, "409 Conflict", "a firing profile or autotune is running");
    }
    if (!safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_SWEEP)) {
        relay_authority_heat_sweep_claim_end();
        return refuse(req, "409 Conflict", "another commissioning operation is running");
    }
    cgc_init(&s_cgc, &HOOKS);
    const char *why = cgc_start(&s_cgc, ch, mask);
    if (why) {
        (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_SWEEP);
        relay_authority_heat_sweep_claim_end();
        return refuse(req, "409 Conflict", why);
    }
    s_cmd_cancel = false;
    s_cmd_amps_set = false;
    s_zone = zone >= 0 ? (uint8_t)zone : CGC_ZONE_NONE;
    publish_snapshot();
    BaseType_t ok = xTaskCreate(cgc_task, "ct_gcal", CGC_TASK_STACK, NULL, tskIDLE_PRIORITY + 2, &s_task);
    stack_margin_register("ct_gcal", &s_task, CGC_TASK_STACK);
    if (ok != pdPASS) {
        (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_SWEEP);
        relay_authority_heat_sweep_claim_end();
        s_cgc.state = CGC_IDLE;
        return refuse(req, "500 Internal Server Error", "failed to start calibration task");
    }
    return send_json(req, NULL, "{\"ok\":true}");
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
        if (snap.state != CGC_AWAIT_AMPS) {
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
    portENTER_CRITICAL(&s_mux);
    s = s_snap;
    portEXIT_CRITICAL(&s_mux);
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    bool have = s_link && safety_link_get_status(s_link, &st) == ESP_OK && st.power_counts_valid;
    char buf[900];
    char a[3][16], b[3][16], c[3][16], d[16], e[16], f[16], g[16], h[16], i[16], j[16];
    int n = snprintf(buf, sizeof(buf),
                     "{\"ok\":true,\"state\":\"%s\",\"active\":%s,\"ch\":%u,\"zone\":%d,\"relay_mask\":%u,"
                     "\"energized\":%s,\"on_max_s\":%u,\"reason\":\"%s\",",
                     cgc_state_name(s.state), cgc_is_active(&s) ? "true" : "false", (unsigned)s.ch,
                     s_zone == CGC_ZONE_NONE ? -1 : (int)s_zone, (unsigned)s.relay_mask,
                     s.relays_on ? "true" : "false", (unsigned)(CGC_ON_MAX_MS / 1000u), s.reason);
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
                  "\"old_zero_mv\":%s,\"old_err_pct\":%s,\"on_mv\":%s}",
                  s.dominant_ch == 0xFFu ? -1 : (int)s.dominant_ch, json_f(d, 16, s.have_result ? s.i_ref_a : NAN, 3),
                  json_f(e, 16, s.have_result ? s.a_fs_new : NAN, 3), json_f(f, 16, s.have_result ? s.zero_mv_new : NAN, 2),
                  json_f(g, 16, s.have_old ? s.a_fs_old : NAN, 3), json_f(h, 16, s.have_old ? s.zero_mv_old : NAN, 2),
                  json_f(i, 16, s.have_old ? s.old_err_pct : NAN, 1),
                  json_f(j, 16, s.have_result ? s.on_mv[s.ch] : NAN, 2));
    (void)n;
    return send_json(req, NULL, buf);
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
