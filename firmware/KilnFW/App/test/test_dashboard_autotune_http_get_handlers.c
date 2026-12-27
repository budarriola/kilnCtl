// Host-test coverage (c78b): GET /api/autotune, /api/autotune/matrix, /api/autotune/trace.csv
// from the REAL dashboard_autotune_http.c, with the REAL dashboard_json.c formatter. The engine
// (status/matrix/RGA/trace), zone count and the httpd transport are fakes. The route tier
// (auth) is enforced by the route table, not in this module, so it is not asserted here;
// the handlers take no query string, so request extras must not change the reply.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"
#include "unit_pref.h"
void unit_pref_fake_set(unit_pref_t pref);

#define __attribute__(x)
#include "../drivers/http/dashboard_autotune_http.c"

/* ---- engine fakes ---- */
static autotune_engine_status_t f_status;
void autotune_engine_get_status(autotune_engine_status_t *out) { *out = f_status; }
void autotune_engine_abort_operator(const char *reason) { (void)reason; }
/* The POST handlers in the included source reference these; the GET tests never refuse a start. */
const char *profile_executor_start_refusal_item(void) { return NULL; }
void profile_executor_start_refusal_clear(void) { }
bool autotune_engine_is_active(void) { return false; }
az_dismiss_op_t autotune_engine_az_dismiss_op(bool nr) { (void)nr; return AZ_DISMISS_OK; }
static autotune_coupling_matrix_t f_matrix;
void autotune_engine_get_coupling_matrix(autotune_coupling_matrix_t *out) { *out = f_matrix; }
static autotune_rga_t f_rga;
void autotune_engine_compute_rga(const autotune_coupling_matrix_t *m, autotune_rga_t *out) { (void)m; *out = f_rga; }
static bool f_bounds_ok = true;
static float f_bounds_def = 910.0f, f_bounds_lim = 1280.0f;
bool autotune_az_t_test_bounds(float *d, float *l) { if (!f_bounds_ok) return false; *d = f_bounds_def; *l = f_bounds_lim; return true; }
static uint8_t f_az_mask = 0x03u;
static az_result_t f_az_res[3];
bool autotune_engine_get_az_result(uint8_t z, az_result_t *out) { if (!out || z >= 3u) return false; *out = f_az_res[z]; return true; }
static int f_live_set_calls; /* E6b MED-3: the handlers must never read the LIVE zones config for a run's status, CSV or accept */
void autotune_az_tuned_set(autotune_az_set_t *out) { memset(out, 0, sizeof(*out)); out->tuned_mask = f_az_mask; f_live_set_calls++; }
static size_t f_az_total;
static int f_az_calls;
static uint32_t f_gen_now;     /* E6b: the engine's run generation as the CSV reader sees it per batch */
static int f_gen_bump_on_call; /* bump it during this getter call (1-based), 0 = never */
static int f_az_event_only_from = -1; /* rows from this index are event-only markers */
uint32_t autotune_engine_az_run_gen(void) { return f_gen_now; }
size_t autotune_engine_get_az_trace(autotune_az_trace_row_t *out, size_t start, size_t max)
{
    f_az_calls++;
    if (f_gen_bump_on_call != 0 && f_az_calls == f_gen_bump_on_call) f_gen_now++;
    size_t n = 0;
    while (n < max && start + n < f_az_total) {
        const size_t i = start + n;
        memset(&out[n], 0, sizeof(out[n]));
        out[n].reading_dc[0] = (int16_t)(200 + 10 * i); /* 20.0 C + 1.0 C per sample */
        out[n].reading_dc[1] = (int16_t)(AUTOTUNE_TRACE_TEMP_INVALID);
        out[n].reading_dc[2] = 0;
        out[n].duty[0] = 255; out[n].duty[1] = 51; /* 1.000, 0.200 */
        if (f_az_event_only_from >= 0 && (int)i >= f_az_event_only_from) out[n].q = AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY;
        out[n].seg = (uint8_t)(i == 0 ? (AUTOTUNE_AZ_TRACE_SEG_CHANGE | 0u) : (i == 1 ? (AUTOTUNE_AZ_TRACE_SEG_CHANGE | AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW | 3u | (2u << 3)) : (4u | (1u << 3))));
        n++;
    }
    return n;
}
static uint8_t f_zone_count;
uint8_t zones_config_get_thermo_count(void) { return f_zone_count; }
static size_t f_trace_total;
static int f_trace_calls;
size_t autotune_engine_get_trace(autotune_sample_t *out, size_t start, size_t max)
{
    f_trace_calls++;
    size_t n = 0;
    while (n < max && start + n < f_trace_total) {
        out[n].t_s = (float)(start + n);
        out[n].measurement_c = 20.0f + (float)(start + n) * 0.5f;
        n++;
    }
    return n;
}

/* ---- transport ---- */
static int s_status;
static char s_type[32], s_hdr[96];
static char s_reply[16384];
static size_t s_reply_len;
static int s_chunks, s_chunk_terminators, s_fail_chunk_at;
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { (void)r; s_status = atoi(s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; snprintf(s_type, sizeof(s_type), "%s", t); return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v) { (void)r; (void)f; snprintf(s_hdr, sizeof(s_hdr), "%s", v); return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, ssize_t n)
{
    (void)r;
    s_reply_len = (size_t)snprintf(s_reply, sizeof(s_reply), "%.*s", (int)n, b);
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { return httpd_resp_send(r, s, (ssize_t)strlen(s)); }
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t e, const char *m)
{
    (void)r;
    s_status = (int)e;
    snprintf(s_reply, sizeof(s_reply), "%s", m ? m : "");
    return ESP_OK;
}
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *b, size_t n)
{
    (void)r;
    s_chunks++;
    if (s_fail_chunk_at > 0 && s_chunks == s_fail_chunk_at) return ESP_FAIL;
    if (b == NULL || n == 0) { s_chunk_terminators++; return ESP_OK; }
    if (s_reply_len + n < sizeof(s_reply)) {
        memcpy(s_reply + s_reply_len, b, n);
        s_reply_len += n;
        s_reply[s_reply_len] = 0;
    }
    return ESP_OK;
}

static void get(esp_err_t (*h)(httpd_req_t *))
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_status = 200; s_reply[0] = 0; s_reply_len = 0; s_type[0] = 0; s_hdr[0] = 0;
    s_chunks = s_chunk_terminators = 0;
    (void)h(&req);
}
static void reset(void)
{
    memset(&f_status, 0, sizeof(f_status));
    f_status.az_tuned_mask = 0x03u; /* the run's own set (the engine status carries it) */
    f_live_set_calls = 0;
    memset(&f_matrix, 0, sizeof(f_matrix));
    memset(&f_rga, 0, sizeof(f_rga));
    f_zone_count = 3; f_trace_total = 0; f_trace_calls = 0; s_fail_chunk_at = 0;
    f_az_total = 0; f_az_calls = 0; f_az_mask = 0x03u; f_gen_now = 7u; f_gen_bump_on_call = 0; f_az_event_only_from = -1;
    f_status.az_run_gen = 7u;
    unit_pref_fake_set(UNIT_PREF_CELSIUS);
    heap_caps_malloc_test_set_fail(false);
}

static void test_status(void)
{
    TEST_SECTION("GET /api/autotune: idle, active, aborted, OOM");
    reset();
    f_status.state = AUTOTUNE_ENGINE_IDLE;
    get(autotune_status_get_handler);
    TEST_CHECK(s_status == 200 && strstr(s_type, "json") != NULL, "idle: 200 JSON");
    TEST_CHECK(strstr(s_reply, "\"state\":\"idle\"") != NULL, "idle state named");
    TEST_CHECK(strstr(s_reply, "\"refusal\":\"ok\"") != NULL && strstr(s_reply, "\"refusal_reason\":\"\"") != NULL,
               "idle: no stale refusal");
    TEST_CHECK(s_reply[0] == '{' && s_reply[s_reply_len - 1] == '}', "reply is one JSON object, not truncated");
    reset();
    f_status.state = AUTOTUNE_ENGINE_STEPPING;
    f_status.zone_index = 2;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"state\":\"stepping\"") != NULL && strstr(s_reply, "\"zone\":2") != NULL,
               "stepping on zone 2 reported");
    reset();
    f_status.state = AUTOTUNE_ENGINE_ABORTED;
    snprintf(f_status.abort_reason, sizeof(f_status.abort_reason), "sensor \"lost\"");
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"state\":\"aborted\"") != NULL, "aborted state");
    TEST_CHECK(strstr(s_reply, "sensor \\\"lost\\\"") != NULL, "abort reason is JSON-escaped");
    reset();
    f_status.state = AUTOTUNE_ENGINE_DONE;
    f_status.model.valid = true;
    f_status.proposed_gains.refusal = AUTOTUNE_REFUSAL_DEAD_TIME_TOO_SMALL;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"state\":\"done\"") != NULL && strstr(s_reply, "\"model_valid\":true") != NULL &&
                   strstr(s_reply, "dead_time_too_small") != NULL,
               "done: model flag and refusal name present");
    reset();
    heap_caps_malloc_test_set_fail(true);
    get(autotune_status_get_handler);
    TEST_CHECK(s_status == 500 && strstr(s_reply, "\"ok\":false") != NULL, "response-buffer OOM -> 500 JSON, no crash");
}

static void test_matrix(void)
{
    TEST_SECTION("GET /api/autotune/matrix");
    reset();
    f_zone_count = 3;
    f_matrix.cell[0][0].valid = true;
    f_matrix.cell[0][0].model.k_gain_c_per_duty = 12.5f;
    f_matrix.cell[0][0].model.tau_s = 300.0f;
    f_matrix.cell[0][0].model.dead_time_s = 20.0f;
    f_rga.valid = false;
    f_rga.status = (autotune_rga_status_t)1;
    snprintf(f_rga.invalid_reason, sizeof(f_rga.invalid_reason), "no 2 zones measured");
    get(autotune_matrix_get_handler);
    TEST_CHECK(s_status == 200 && strstr(s_reply, "\"zone_count\":3") != NULL, "200, zone_count 3");
    TEST_CHECK(strstr(s_reply, "{\"i\":0,\"j\":0,\"valid\":true,\"k\":12.500,\"tau_s\":300.0,\"dead_time_s\":20.0}") != NULL,
               "valid cell printed with model");
    TEST_CHECK(strstr(s_reply, "{\"i\":2,\"j\":2,\"valid\":false}") != NULL, "unmeasured cell valid:false");
    TEST_CHECK(strstr(s_reply, "\"available\":false") != NULL && strstr(s_reply, "no 2 zones measured") != NULL,
               "RGA unavailable with the engine's reason");
    reset();
    f_zone_count = 1;
    get(autotune_matrix_get_handler);
    TEST_CHECK(strstr(s_reply, "\"zone_count\":1") != NULL && strstr(s_reply, "{\"i\":0,\"j\":1") == NULL,
               "one declared zone: only a 1x1 grid, not the hardware channel count");
    TEST_CHECK(strstr(s_reply, "fewer than 2 zones") != NULL, "one zone: RGA reason says fewer than 2 zones");
    reset();
    f_zone_count = 2;
    f_rga.valid = true; f_rga.n = 2; f_rga.determinant = 4.0f;
    f_rga.zone_index[0] = 0; f_rga.zone_index[1] = 1;
    f_rga.lambda[0][0] = 1.25f; f_rga.lambda[0][1] = -0.25f; f_rga.lambda[1][0] = -0.25f; f_rga.lambda[1][1] = 1.25f;
    get(autotune_matrix_get_handler);
    TEST_CHECK(strstr(s_reply, "\"available\":true,\"n\":2") != NULL && strstr(s_reply, "\"zones\":[0,1]") != NULL &&
                   strstr(s_reply, "[1.2500,-0.2500]") != NULL,
               "available RGA: n, zone map and lambda rows");
    TEST_CHECK(s_reply[s_reply_len - 1] == '}', "matrix reply closed");
    reset();
    heap_caps_malloc_test_set_fail(true);
    get(autotune_matrix_get_handler);
    TEST_CHECK(s_status == 500 && strstr(s_reply, "\"ok\":false") != NULL, "matrix OOM -> 500 JSON");
}

static int count_lines(void)
{
    int lines = 0;
    for (const char *p = s_reply; *p; p++) if (*p == '\n') lines++;
    return lines;
}

static void test_trace(void)
{
    TEST_SECTION("GET /api/autotune/trace.csv");
    reset();
    f_trace_total = 0;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strstr(s_type, "csv") != NULL && strstr(s_hdr, "autotune_trace.csv") != NULL, "CSV type + filename header");
    TEST_CHECK(strcmp(s_reply, "elapsed_s,measurement_c\n") == 0 && s_chunk_terminators == 1,
               "idle/empty: header only, stream terminated");
    reset();
    f_trace_total = 3;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strcmp(s_reply, "elapsed_s,measurement_c\n0.0,20.00\n1.0,20.50\n2.0,21.00\n") == 0, "three rows in order");
    reset();
    f_trace_total = 300; /* 2 full batches of 128 + 44 */
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(count_lines() == 301 && f_trace_calls == 3, "300 samples across batch boundaries: no row lost or repeated");
    TEST_CHECK(strstr(s_reply, "299.0,169.50\n") != NULL, "last row present");
    reset();
    f_trace_total = 128; /* exact batch multiple */
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(count_lines() == 129 && s_chunk_terminators == 1, "exact 128: all rows, single terminator");
    reset();
    f_trace_total = 10;
    s_fail_chunk_at = 3;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(s_chunk_terminators == 0 && f_trace_calls == 1, "client drop mid-stream: stops, no terminator");
    reset();
    f_trace_total = 1;
    {
        httpd_req_t req;
        memset(&req, 0, sizeof(req));
        req.content_len = 50;
        s_status = 200; s_reply[0] = 0; s_reply_len = 0; s_chunks = s_chunk_terminators = 0;
        (void)autotune_trace_csv_get_handler(&req);
    }
    TEST_CHECK(s_status == 200 && count_lines() == 2, "unexpected request body ignored (no query parsing here)");
}

static void test_az_status(void)
{
    TEST_SECTION("E6 GET /api/autotune: all-zones block (flags, NaN as null, units, period)");
    reset();
    f_status.state = AUTOTUNE_ENGINE_ALLZONES;
    f_status.method = AUTOTUNE_METHOD_ALLZONES;
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"state\":\"allzones\"") != NULL && strstr(s_reply, "\"method\":\"allzones\"") != NULL,
               "state and method report allzones (method was reported as step)");
    reset();
    f_status.state = AUTOTUNE_ENGINE_DONE;
    f_status.method = AUTOTUNE_METHOD_ALLZONES;
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.az_phase = AUTOTUNE_AZ_DWELL;
    f_status.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_MISMATCH | 0x4000u;
    f_status.trace_period_s = 40;
    f_status.est_remaining_s = 3600.0f;
    f_status.az_t_test_c = 1000.0f;
    f_status.az_k_i[0] = 100.0f; f_status.az_k_i[1] = NAN;
    f_status.az_w_i[0] = 1.25f;  f_status.az_w_i[1] = 0.75f;
    f_status.az_kprime_dwell[0] = 0.01f; f_status.az_kprime_dwell[1] = NAN;
    f_status.az_l_meas_s[0] = 183.5f; f_status.az_l_meas_s[1] = NAN;
    f_status.az_dwell_s = 5400;
    f_status.az_dwell_max_left_s = 9000;
    f_status.az_relay_need_s = 4500;
    get(autotune_status_get_handler);
    TEST_CHECK(s_reply[0] == '{' && s_reply[s_reply_len - 1] == '}', "one closed JSON object");
    TEST_CHECK(strstr(s_reply, "\"az_phase\":3,\"az_phase_name\":\"dwell\",\"az_flags\":17664") != NULL, "az_phase and az_flags (0x4500)");
    TEST_CHECK(strstr(s_reply, "\"az_flag_names\":[\"mismatch\",\"dwell_done\",\"reach_stop\"]") != NULL ||
                   strstr(s_reply, "\"az_flag_names\":[\"dwell_done\",\"mismatch\",\"reach_stop\"]") != NULL, "set flags named, unset ones absent");
    TEST_CHECK(strstr(s_reply, "\"trace_period_s\":40") != NULL, "trace_period_s 40");
    TEST_CHECK(strstr(s_reply, "\"est_remaining_s\":3600") != NULL, "est_remaining_s");
    TEST_CHECK(strstr(s_reply, "\"az_dwell_max_left_s\":9000,\"az_relay_need_s\":4500,") != NULL, "ATDWELL-A: the latest end of the hold and the testing time are separate numbers");
    TEST_CHECK(strstr(s_reply, "az_warmup_hold") == NULL, "ATCANDLE-L5: no warm-up flag unless the run is in the warm-up hold");
    f_status.az_warmup_hold = true;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"az_relay_need_s\":4500,\"az_warmup_hold\":true,\"az_restored\"") != NULL, "ATCANDLE-L5: in the warm-up hold the card is told the time may end early");
    f_status.az_warmup_hold = false;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"az_tuned_zones\":[0,1]") != NULL, "tuned zones listed (slot k = k-th tuned zone)");
    TEST_CHECK(f_live_set_calls == 0, "E6b MED-3: the status never reads the live zones config");
    TEST_CHECK(strstr(s_reply, "\"az_k_i\":[100.000,null]") != NULL, "K_i with NaN as null, only the tuned slots");
    TEST_CHECK(strstr(s_reply, "\"az_w_i\":[1.2500,0.7500]") != NULL, "w_i");
    TEST_CHECK(strstr(s_reply, "\"az_kprime_dwell\":[0.010000,null]") != NULL, "k' with NaN as null");
    TEST_CHECK(strstr(s_reply, "\"az_l_meas_s\":[183.5,null]") != NULL, "E3z: the bring-up's measured L, NaN as null");
    TEST_CHECK(strstr(s_reply, "\"t_test_c\":1000.0") != NULL && strstr(s_reply, "\"temp_unit\":\"C\"") != NULL, "T_test in C");
    {   /* ATDWELL-A: the flag of the second chance on the last 60 min is named on the wire */
        const uint32_t keep = f_status.az_flags;
        f_status.az_flags = keep | AUTOTUNE_AZ_FLAG_DWELL_LAST_HOUR;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"dwell_last_hour\"") != NULL, "ATDWELL-A: the flag 0x8000000 is named dwell_last_hour in az_flag_names");
        f_status.az_flags = keep;
    }
    {   /* ATLOWLVL (L5): the flag 0x10000000 is named low_level, and with a soaked dwell it alone makes the result saveable on request (the flag is in neither the blocking nor the request list) */
        const uint32_t keep = f_status.az_flags;
        f_status.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_LOW_LEVEL;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"low_level\"") != NULL, "ATLOWLVL: the flag 0x10000000 is named low_level in az_flag_names");
        TEST_CHECK(strstr(s_reply, "\"az_save_on_request\":true,\"az_flag_names\"") != NULL, "ATLOWLVL: low_level with a soaked dwell: az_save_on_request is true");
        f_status.az_flags = AUTOTUNE_AZ_FLAG_LOW_LEVEL;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_save_on_request\":false,\"az_flag_names\"") != NULL, "ATLOWLVL: low_level without a dwell: az_save_on_request is false");
        f_status.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_LOW_LEVEL | AUTOTUNE_AZ_FLAG_RELAY_LIMIT;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_save_on_request\":false,\"az_flag_names\"") != NULL, "ATLOWLVL: low_level never overrides a real blocker: az_save_on_request is false");
        f_status.az_flags = keep;
    }
    f_status.az_t_stated_c = NAN;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_stated_c\":null") != NULL, "atpage: no stated value (NaN) reads null");
    TEST_CHECK(strstr(s_reply, "\"t_test_default_c\":910.0,\"t_test_max_c\":1280.0}") != NULL, "atpage: the start form's default and highest allowed value, last in the document");
    TEST_CHECK(strstr(s_reply, "\"cones\":[[\"022\",586.1],[\"021\",600.0]") != NULL && strstr(s_reply, "[\"6\",1222.2]") != NULL && strstr(s_reply, "[\"14\",1365.0]],\"t_test_default_c\"") != NULL,
               "WEBAT: the status carries the firmware's own cone table (label, C) for the start form's drop-down, before the default and maximum");
    {
        int n_cones = 0;
        const char *c = strstr(s_reply, "\"cones\":[");
        const char *end = strstr(s_reply, "],\"t_test_default_c\"");
        for (; c != NULL && end != NULL && c < end; c++) if (*c == '[' && c[1] == '"') n_cones++;
        TEST_CHECK(n_cones == CONE_TABLE_COUNT && CONE_TABLE_COUNT == 38, "WEBAT: every one of the 38 cones is listed");
    }
    f_status.az_t_stated_c = 1220.0f;
    f_status.az_t_defaulted = true;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_stated_c\":1220.0,\"t_test_defaulted\":true,\"long_warmup\":false,\"az_tuned_zones\"") != NULL, "atpage: the status says the stated value was the default");
    f_status.az_long_warmup = true;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_defaulted\":true,\"long_warmup\":true,\"az_tuned_zones\"") != NULL, "ATCANDLE1: the status reports the long warm-up choice");
    f_status.az_long_warmup = false;
    f_status.az_t_defaulted = false;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_defaulted\":false,") != NULL, "atpage: and false when it was stated");
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_c\":1000.0,\"t_test_stated_c\":1220.0,\"t_test_defaulted\":false,\"long_warmup\":false,\"az_tuned_zones\"") != NULL, "atpage: stated T_test reported beside the taken one");
    f_bounds_ok = false;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_default_c\":null,\"t_test_max_c\":null}") != NULL && s_reply[s_reply_len - 1] == '}', "atpage: no tunable zone gives null bounds, document still closed");
    f_bounds_ok = true;
    f_status.az_t_stated_c = NAN;
    {
        const autotune_scope_t keep = f_status.scope;
        f_status.scope = AUTOTUNE_SCOPE_ZONE;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"t_test_default_c\":910.0,\"t_test_max_c\":1280.0}") != NULL && strstr(s_reply, "\"scope\":\"all\"") == NULL,
                   "atpage: the start form's default and maximum are in the status of an idle (non all-zones) engine too");
        f_status.scope = keep;
    }
    TEST_CHECK(strstr(s_reply, "nan") == NULL && strstr(s_reply, "NaN") == NULL, "no bare NaN token anywhere");
    /* E3p: the per-zone result block, zone-indexed, only the tuned zones, NaN as null, K and k' in Celsius per duty */
    memset(f_az_res, 0, sizeof(f_az_res));
    for (int z = 0; z < 3; z++) {
        f_az_res[z].zone = (uint8_t)z;
        f_az_res[z].k = f_az_res[z].kprime = f_az_res[z].tau_s = f_az_res[z].l_s = f_az_res[z].alpha = f_az_res[z].beta = NAN;
        f_az_res[z].w = f_az_res[z].ku = f_az_res[z].tu_s = f_az_res[z].kp = f_az_res[z].ti_s = f_az_res[z].pid_range_c = NAN;
        f_az_res[z].ff_k = f_az_res[z].ff_tau_s = f_az_res[z].ff_l_s = f_az_res[z].l_use_s = f_az_res[z].l_meas_s = NAN;
    }
    f_az_res[0].kind = AUTOTUNE_AZ_RES_FULL;
    f_az_res[0].flags = AUTOTUNE_AZ_RF_SECANT_K;
    f_az_res[0].k = 100.0f; f_az_res[0].kprime = 0.01f; f_az_res[0].tau_s = 10000.0f; f_az_res[0].l_s = 90.0f; f_az_res[0].kp = 0.0042f; f_az_res[0].ti_s = 1500.0f;
    f_az_res[0].pid_range_c = 25.0f; f_az_res[0].w = 1.25f; f_az_res[0].ff_k = 100.0f; f_az_res[0].ff_tau_s = 10000.0f; f_az_res[0].ff_l_s = 150.0f; f_az_res[0].l_use_s = 90.0f; f_az_res[0].l_meas_s = 183.5f;
    f_az_res[1].kind = AUTOTUNE_AZ_RES_REFUSED;
    f_az_res[1].flags = AUTOTUNE_AZ_RF_REF_REACH;
    f_az_res[2].kind = AUTOTUNE_AZ_RES_FULL; /* an untuned zone is never listed */
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"az_result\":[{\"zone\":0,\"kind\":\"full\",\"flags\":1,\"flag_names\":[\"secant_k\"],\"k\":100.000,\"kprime\":0.010000,\"tau_s\":10000") != NULL,
               "az_result zone 0: kind, flags and K / k' in C per duty");
    TEST_CHECK(strstr(s_reply, "\"kp\":0.0042,\"ti_s\":1500.0,\"pid_range_c\":25.0") != NULL, "gains and range");
    TEST_CHECK(strstr(s_reply, "\"l_s\":90.0,\"l_use_s\":90.0,") != NULL, "l_use_s (the L the SIMC rule used) follows l_s");
    TEST_CHECK(strstr(s_reply, "\"l_use_s\":90.0,\"l_meas_s\":183.5,") != NULL && strstr(s_reply, "\"l_meas_s\":null") != NULL, "E3z: l_meas_s in the result (zone 0 measured, zone 1 null)");
    TEST_CHECK(strstr(s_reply, "{\"zone\":1,\"kind\":\"refused\",\"flags\":256,\"flag_names\":[\"refused_reach_stop\"],\"k\":null") != NULL, "a refused zone: no numbers");
    TEST_CHECK(strstr(s_reply, "\"zone\":2") == NULL, "an untuned zone is not listed");
    TEST_CHECK(s_reply[0] == '{' && s_reply[s_reply_len - 1] == '}' && strstr(s_reply, "nan") == NULL, "still one closed JSON object, no NaN token");
    {   /* E3p MED-C: the relay-window skip is named in the run flags and in the zone's result flags */
        const uint32_t save_flags = f_status.az_flags;
        f_status.az_flags |= AUTOTUNE_AZ_FLAG_RELAY_WINDOW;
        f_az_res[0].flags = AUTOTUNE_AZ_RF_RELAY_WINDOW;
        get(autotune_status_get_handler);
        int nrw = 0;
        for (const char *q = strstr(s_reply, "\"relay_window\""); q != NULL; q = strstr(q + 1, "\"relay_window\"")) nrw++;
        TEST_CHECK(nrw == 2 && strstr(s_reply, "\"flags\":262144,\"flag_names\":[\"relay_window\"]") != NULL,
                   "relay_window named in az_flag_names and in the result's flag_names (twice)");
        f_status.az_flags = save_flags;
        f_az_res[0].flags = AUTOTUNE_AZ_RF_SECANT_K;
    }
    {   /* MIDCURVE-3: the offer follows Accept's store bounds (one function): a result Accept would refuse names the reason and is never offered on request; one Accept stores scaled is offered */
        const uint32_t keep = f_status.az_flags;
        const float tau_keep = f_az_res[0].tau_s, k_keep = f_az_res[0].k;
        f_az_res[0].kp = 0.0042f; f_az_res[0].ti_s = 1500.0f;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_store_refusal\":\"\"") != NULL, "MIDCURVE-3: a result inside every store bound has no refusal text");
        f_status.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_LOW_LEVEL;
        f_az_res[0].tau_s = 200000.0f;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_store_refusal\":\"zone 1: the measured heat-up time is far outside what this board can store, so it cannot be saved\",\"az_save_on_request\":false") != NULL,
                   "MIDCURVE-3: a garbage-sized tau: the refusal names the zone and the quantity and the save-on-request offer is false");
        f_az_res[0].tau_s = tau_keep; f_az_res[0].k = 25000.0f;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_store_refusal\":\"zone 1: the measured heater gain is far outside") != NULL && strstr(s_reply, "\"az_save_on_request\":false") != NULL, "MIDCURVE-3: a garbage-sized K is refused in the offer too");
        f_az_res[0].k = 8285.0f; f_az_res[0].tau_s = 100000.0f;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_store_refusal\":\"\",\"az_save_on_request\":true") != NULL, "MIDCURVE-3: K 8285 / tau 100000 s (over the saved bounds, stored scaled) is offered");
        f_az_res[0].tau_s = tau_keep; f_az_res[0].k = k_keep;
        f_status.az_flags = keep;
    }
    {   /* atplan: the planned-lower-level flag is named in the status, spelled as the pages read it */
        const uint32_t save_flags = f_status.az_flags;
        f_status.az_flags |= AUTOTUNE_AZ_FLAG_T_TEST_PLANNED;
        get(autotune_status_get_handler);
        const char *nm = strstr(s_reply, "\"az_flag_names\":[");
        const char *nm_end = nm ? strchr(nm, ']') : NULL;
        const char *hit = nm ? strstr(nm, "\"t_test_planned\"") : NULL;
        TEST_CHECK(hit != NULL && nm_end != NULL && hit < nm_end, "atplan: t_test_planned is named in az_flag_names");
        f_status.az_flags = save_flags;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "t_test_planned") == NULL, "atplan: a run without the flag does not name it");
    }
    {   /* atrelay: az_save_on_request is the engine's own rule: relay-skipped / relay-time alone with a soaked dwell is true; any other blocker, no dwell, or not soaked is false */
        const uint32_t save_flags = f_status.az_flags;
        const uint32_t cases[8] = {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED,
                                   AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME,
                                   AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_LIMIT,
                                   AUTOTUNE_AZ_FLAG_RELAY_SKIPPED,
                                   AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_NOT_SOAKED,
                                   AUTOTUNE_AZ_FLAG_DWELL_DONE,
                                   AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET,
                                   AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET | AUTOTUNE_AZ_FLAG_REACH_STOP};
        const bool want[8] = {true, true, false, false, false, false, true, false};
        for (int i = 0; i < 8; i++) {
            char m[96];
            f_status.az_flags = cases[i];
            get(autotune_status_get_handler);
            snprintf(m, sizeof(m), "atrelay: az_save_on_request case %d is %s", i, want[i] ? "true" : "false");
            TEST_CHECK(strstr(s_reply, want[i] ? "\"az_save_on_request\":true,\"az_flag_names\"" : "\"az_save_on_request\":false,\"az_flag_names\"") != NULL, m);
        }
        f_status.az_flags = save_flags;
    }
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "\"t_test_c\":1000.0") != NULL && strstr(s_reply, "\"temp_unit\":\"F\"") != NULL, "unit F selected: JSON stays Celsius, temp_unit says F");
    TEST_CHECK(strstr(s_reply, "\"az_k_i\":[100.000,null]") != NULL, "K_i stays Celsius per duty in F too");
    TEST_CHECK(strstr(s_reply, "\"az_w_i\":[1.2500,0.7500]") != NULL, "w_i unchanged in F");
    {   /* E6b MED-2/MED-3: the engine stores K_i / w / k' BY ZONE NUMBER; a run that tuned zones {1,2} prints those two zones' own values, compacted in
         * zone order, and a live zones config that has since changed (mask 0x01) changes nothing. Slot 0 holds poison that must never be printed. */
        reset();
        f_az_mask = 0x01u;
        f_status.state = AUTOTUNE_ENGINE_DONE; f_status.method = AUTOTUNE_METHOD_ALLZONES; f_status.scope = AUTOTUNE_SCOPE_ALL;
        f_status.az_tuned_mask = 0x06u;
        f_status.az_k_i[0] = 777.0f;  f_status.az_k_i[1] = 2.5f;  f_status.az_k_i[2] = 3.5f;
        f_status.az_w_i[0] = 7.7f;    f_status.az_w_i[1] = 1.1f;  f_status.az_w_i[2] = NAN;
        f_status.az_kprime_dwell[0] = 0.7f; f_status.az_kprime_dwell[1] = 0.01f; f_status.az_kprime_dwell[2] = 0.02f;
        memset(f_az_res, 0, sizeof(f_az_res));
        f_az_res[1].kind = AUTOTUNE_AZ_RES_FULL; f_az_res[2].kind = AUTOTUNE_AZ_RES_FULL;
        get(autotune_status_get_handler);
        TEST_CHECK(strstr(s_reply, "\"az_tuned_zones\":[1,2]") != NULL, "tuned set {1,2}: the run's zones are listed");
        TEST_CHECK(strstr(s_reply, "\"az_k_i\":[2.500,3.500]") != NULL, "K_i of zones 1 and 2 (v[z]), not the first two slots");
        TEST_CHECK(strstr(s_reply, "\"az_w_i\":[1.1000,null]") != NULL, "w_i of zones 1 and 2");
        TEST_CHECK(strstr(s_reply, "\"az_kprime_dwell\":[0.010000,0.020000]") != NULL, "k' of zones 1 and 2");
        TEST_CHECK(strstr(s_reply, "777") == NULL && strstr(s_reply, "7.7") == NULL, "the untuned zone 0 slot is never printed");
        TEST_CHECK(strstr(s_reply, "{\"zone\":1,") != NULL && strstr(s_reply, "{\"zone\":2,") != NULL && strstr(s_reply, "{\"zone\":0,") == NULL, "the result block lists the run's zones");
        TEST_CHECK(f_live_set_calls == 0, "E6b MED-3: status never asked the live zones config (a changed config cannot change a finished run's report)");
    }
    reset();
    f_status.state = AUTOTUNE_ENGINE_IDLE;
    get(autotune_status_get_handler);
    TEST_CHECK(strstr(s_reply, "az_phase") == NULL && strstr(s_reply, "\"scope\"") == NULL, "single-zone document is unchanged");
    {   /* LOW-5: the worst case in the 5120 B buffer: three zones, every flag set (status and result), the widest numbers, the longest strings */
        reset();
        f_status.az_tuned_mask = 0x07u;
        f_status.state = AUTOTUNE_ENGINE_DONE;
        f_status.method = AUTOTUNE_METHOD_ALLZONES;
        f_status.scope = AUTOTUNE_SCOPE_ALL;
        f_status.az_phase = AUTOTUNE_AZ_DWELL;
        f_status.az_flags = 0xFFFFFFFFu;
        f_status.trace_period_s = 40;
        f_status.est_remaining_s = -99999.0f;
        f_status.az_t_test_c = -999.9f;
        for (int z = 0; z < 3; z++) {
            f_status.az_k_i[z] = -99999.999f; f_status.az_w_i[z] = -9.9999f; f_status.az_kprime_dwell[z] = -9.999999f; f_status.az_l_meas_s[z] = -99999.9f;
            az_result_t *r = &f_az_res[z];
            memset(r, 0, sizeof(*r));
            r->zone = (uint8_t)z;
            r->kind = AUTOTUNE_AZ_RES_REFUSED; /* the longest kind name */
            r->flags = 0xFFFFFFFFu;
            r->k = r->ff_k = -99999.999f; r->kprime = -9.999999f; r->tau_s = r->ff_tau_s = -999999.0f; r->l_s = r->tu_s = r->ti_s = r->pid_range_c = r->ff_l_s = r->l_use_s = r->l_meas_s = -99999.9f;
            r->alpha = r->beta = r->ku = r->kp = -1.23456e-30f; r->w = -9.9999f;
        }
        get(autotune_status_get_handler);
        TEST_CHECK(s_reply_len > 3000 && s_reply_len < (size_t)DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE - 512u, "the worst case fits the status buffer with at least 512 B of margin (printed below)");
        printf("  worst-case status JSON: %d of %d B\n", (int)s_reply_len, (int)DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE);
        TEST_CHECK(s_reply[0] == '{' && s_reply[s_reply_len - 1] == '}' && strstr(s_reply, "\"az_result\":[") != NULL, "still one closed JSON object with the result block");
        TEST_CHECK(strstr(s_reply, "{\"zone\":2,") != NULL && strstr(s_reply, "\"ff_l_s\":-99999.9}]") != NULL, "all three zones are complete: the last field of the last zone is there");
        TEST_CHECK(strstr(s_reply, "\"tangent_l_s\":") != NULL && strstr(s_reply, "\"tangent_ratio\":") != NULL && strstr(s_reply, "\"shadow_kp\":") != NULL && strstr(s_reply, "\"shadow_ti_s\":") != NULL, "E3u: the first-kiln diagnostic fields (raw tangent L, tangent / relay L, shadow no-relay kp and Ti) are in every result");
        {   /* L3: the cone table survives the worst case, complete and in a valid document */
            int n_cones = 0;
            const char *c = strstr(s_reply, "\"cones\":[");
            const char *end = strstr(s_reply, "],\"t_test_default_c\"");
            for (; c != NULL && end != NULL && c < end; c++) if (*c == '[' && c[1] == '"') n_cones++;
            TEST_CHECK(strstr(s_reply, "\"cones\":[[\"022\",586.1]") != NULL && n_cones == 38 && strstr(s_reply, "[\"14\",1365.0]],\"t_test_default_c\"") != NULL,
                       "WEBAT L3: the worst-case body still carries all 38 cone pairs, the last pair intact, before the default and maximum");
            int depth = 0, in_str = 0, ok = 1;
            for (size_t k = 0; k < s_reply_len; k++) {
                char ch = s_reply[k];
                if (in_str) { if (ch == '\\') k++; else if (ch == '"') in_str = 0; continue; }
                if (ch == '"') in_str = 1; else if (ch == '{' || ch == '[') depth++; else if (ch == '}' || ch == ']') { if (--depth < 0) ok = 0; }
            }
            TEST_CHECK(ok && depth == 0 && !in_str && s_reply[0] == '{' && s_reply[s_reply_len - 1] == '}', "WEBAT L3: the worst-case body is balanced JSON (brackets and strings)");
        }
    }
}

/* L3: what az_cones_append does when the table would not fit: the body is left exactly as it was (valid JSON, no "cones" key, never a cut-off list). */
static void test_az_cones_no_room(void)
{
    TEST_SECTION("WEBAT L3 az_cones_append: a body with no room for the cone table stays valid and unchanged");
    static const char base[] = "{\"state\":\"idle\"}";
    const size_t caps[] = { 20, 30, 100, 300, 500 }; /* the table needs more than 500 B: every one of these is too small */
    for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++) {
        char *buf = (char *)malloc(caps[i]);
        memset(buf, 'X', caps[i]);
        strcpy(buf, base);
        int n0 = (int)strlen(base);
        int n = az_cones_append(buf, caps[i], n0);
        char label[96];
        snprintf(label, sizeof label, "cap %u: the body is untouched (same length, closed object, no cones key)", (unsigned)caps[i]);
        TEST_CHECK(n == n0 && strcmp(buf, base) == 0 && strstr(buf, "cones") == NULL, label);
        free(buf);
    }
    char *buf = (char *)malloc(1024);
    strcpy(buf, base);
    int n = az_cones_append(buf, 1024, (int)strlen(base));
    TEST_CHECK(n > (int)strlen(base) && buf[n - 1] == '}' && strstr(buf, "\"cones\":[[\"022\",586.1]") != NULL, "control: with room the table is appended");
    free(buf);
}

static void test_az_trace(void)
{
    TEST_SECTION("E6 GET /api/autotune/trace.csv: all-zones columns, 40 s period, units");
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.trace_period_s = 40;
    f_az_total = 3;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strstr(s_type, "csv") != NULL && f_trace_calls == 0, "all-zones CSV: its own getter, not the single-zone one");
    TEST_CHECK(strncmp(s_reply, "elapsed_s,temp_z0_C,temp_z1_C,duty_z0,duty_z1,phase,segment,events\n", 66) == 0, "header: time, one temp and duty column per tuned zone, marker");
    TEST_CHECK(strstr(s_reply, "\n0,20.0,,1.000,0.200,ramp,0,change\n") != NULL, "row 0: t 0, blank reading for an invalid sample, change event");
    TEST_CHECK(strstr(s_reply, "\n40,21.0,,1.000,0.200,settle,2,change|hold_now\n") != NULL, "row 1: t = 40 s (the period, not 10), both events");
    TEST_CHECK(strstr(s_reply, "\n80,22.0,,1.000,0.200,dwell,1,\n") != NULL, "row 2: t = 80 s, no event");
    TEST_CHECK(s_chunk_terminators == 1, "stream terminated");
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.trace_period_s = 40;
    f_az_total = 1;
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strstr(s_reply, "temp_z0_F") != NULL && strstr(s_reply, "\n0,68.0,,") != NULL, "20.0 C prints 68.0 F, header carries the unit");
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.trace_period_s = 0;
    f_status.az_tuned_mask = 0x01u;
    f_az_mask = 0x07u; /* the live zones config differs from the run's set: the CSV follows the run */
    f_az_total = 2;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strstr(s_reply, "\n40,21.0,1.000,settle,") != NULL, "period 0 falls back to the all-zones 40 s; one tuned zone: one column pair");
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.trace_period_s = 40;
    f_az_total = 200;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(count_lines() == 201 && f_az_calls == 3, "200 rows across 96-row batches: none lost or repeated");
    TEST_CHECK(strstr(s_reply, "\n7960,") != NULL, "last row time = 199 x 40 s");
    /* E6b: a restart mid-download ends the file with an error row, never a silent truncation */
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.trace_period_s = 40;
    f_az_total = 200;
    f_gen_bump_on_call = 2; /* the new run appears while the second batch is read */
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strstr(s_reply, "\nerror,run restarted during download") != NULL && strstr(s_reply, "\n7960,") == NULL && count_lines() == 1 + 96 + 1,
               "E6b: the run restarted during the download: 96 rows, then an error row, no more rows");
    reset();
    f_status.scope = AUTOTUNE_SCOPE_ALL;
    f_status.trace_period_s = 40;
    f_az_total = 3;
    f_az_event_only_from = 2;
    get(autotune_trace_csv_get_handler);
    TEST_CHECK(strstr(s_reply, "\n80,22.0,,,,") != NULL && strstr(s_reply, "\n40,21.0,,1.000,0.200,") != NULL, "E6b: an event-only row prints a blank duty (unknown), a real row prints its duty");
}

int main(void)
{
    test_az_status();
    test_az_trace();
    test_az_cones_no_room();
    test_status();
    test_matrix();
    test_trace();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
