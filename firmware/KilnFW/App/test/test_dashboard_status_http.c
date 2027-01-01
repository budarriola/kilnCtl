// Host tests for GET /api/status's build-identity redaction (2026-09-17
// audit finding 7 follow-up, corrected the same day): route_tier_table.h
// declares this route ROUTE_TIER_OPEN, reachable with no credentials at
// all, and dashboard_status_get_handler() (dashboard_status_http.c) used to
// unconditionally emit the RP2040's exact commit hash/dirty flag/build
// timestamp (safety_build_commit/_dirty/_datetime) and the ESP's own build
// timestamp (fw_build) to any caller -- the same class of disclosure
// 1a41a972 fixed on GET /api/ota/esp/status.
//
// The first version of this fix gated the four fields on
// `is_admin = http_auth_policy_web_enabled() && http_auth_caller_is_admin(req)`,
// which redacted them from EVERYONE whenever web auth is off -- the board's
// default, out-of-the-box state -- since anyone can already resolve as
// "admin" via the bootstrap path in that state, redacting from that same
// caller protected nothing while blinding this project's own tooling
// (flash_firmware()'s post-flash verification) and the web UI. Corrected
// gate: `may_see_build_identity = !http_auth_policy_web_enabled() ||
// http_auth_caller_is_admin(req)` -- redact only when auth is ON and the
// caller is not an authenticated admin. This file proves that: real values
// with auth off (regardless of session), real values with auth on for an
// ADMIN session, and null for the four fields with auth on and no session
// or a USER session. safety_build_known/safety_config_version/
// safety_config_crc/fw_version/fw_version_known stay unconditional in every
// case.
//
// APPROACH: dashboard_status_get_handler() is declared in
// dashboard_http_internal.h and defined in dashboard_status_http.c with no
// other public seam into its file-scope helpers (json_f(),
// dashboard_ct_topology_is_summed(), dashboard_ct_summed_attrib_zone()), so
// this file #includes dashboard_status_http.c directly -- same convention
// test_ota_http.c/test_zones_http.c/test_profiles_http.c already use for a
// `static` handler with no other seam. dashboard_status_http.c pulls in a
// large dependency surface (kiln_io_owner, safety_ceiling_sync, sim_backend,
// nvs_report, lvgl_port, watchdog_cfg, ...) through
// dashboard_http_internal.h/dashboard_http.h; every function it actually
// CALLS (not just names in a comment -- checked line by line) beyond
// dashboard_get_status() itself is a thin, independent accessor with no
// state this file's tests need to control, so each gets a trivial fixed
// fake below rather than linking its real, much heavier .c file.
// dashboard_get_status() itself is faked with a file-scope
// dashboard_status_t the test controls directly -- this is the ONE part of
// the snapshot these tests actually vary (safety_build_*/fw_build) plus the
// minimum other fields needed to keep the handler's other branches
// (io_ready, thermo_ready, diag_ever_received, trip_event_ever_received,
// etc.) on their "nothing to report yet" path, which they already are once
// the struct is zeroed -- dashboard_status_t is a plain-old-data struct (no
// pointers; confirmed by reading dashboard_http.h's definition end to end),
// so memset(&s_fake_status, 0, sizeof(s_fake_status)) is a safe, complete
// reset between tests.
//
// The real session/auth seam (http_auth_caller_is_admin(), the real session
// table, web_auth_store_set_policy()) is linked in for REAL, same as
// test_ota_http.c's own GET /api/ota/esp/status redaction tests -- this
// exercises the actual production gate, not a transcribed copy of it.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#include "esp_err.h"
#include "esp_http_server.h"

#include "psa/crypto.h"
psa_status_t g_stub_psa_import_key_result = PSA_SUCCESS;

#include "http_auth_http.h"
#include "web_auth_session.h"
#include "http_session_iface.h"
#include "web_auth_store.h"
#include "hal_kv.h"
#include "fake_kv.h"

// Same forward-declare-at-point-of-use precedent test_ota_http.c uses:
// http_session_table() has external linkage (http_session_iface.c) but is
// deliberately not declared in http_session_iface.h.
web_auth_table_t *http_session_table(void);

#include "dashboard_http.h"
#include "nvs_report.h"
#include "unit_pref.h"
#include "safety_cfg_store.h"
/* The real touch_dev.h (pure stdint/stdbool math, host-compilable, and this
 * executable links the real touch_dev.c) for touch_cal_support_t. Included
 * here at file scope because the fake lvgl_port_touch_cal_support() below is
 * defined BEFORE the #include of dashboard_status_http.c that would
 * otherwise pull the type in via the exe9 lvgl_port.h shim. */
#include "touch_dev.h"

// ---------------------------------------------------------------------------
// dashboard_get_status() fake -- the ONE seam these tests drive directly.
// Declared as a real (non-static) function in dashboard_http.h and defined
// in dashboard_http.c, which this file does NOT link (it #includes lvgl_port.h
// at file scope, which drags in a GCC-only __attribute__ MSVC's host
// toolchain rejects -- dashboard_http_internal.h's own header comment).
// Providing this definition here is exactly the same "declared elsewhere,
// faked in the test file" seam test_ota_http.c uses for heat_interlock_check().
// ---------------------------------------------------------------------------
static dashboard_status_t s_fake_status;
void dashboard_get_status(dashboard_status_t *out)
{
    memcpy(out, &s_fake_status, sizeof(*out));
}

// COOLING: cooling_service_get() fake -- the "cooling" object is written by the REAL cooling_report_json() (cooling_estimate.c linked).
#include "../drivers/control/cooling_service.h"
static cooling_report_t s_fake_cooling;
void cooling_service_get(cooling_report_t *out)
{
    *out = s_fake_cooling;
}

// ---- trivial fakes for every OTHER real function dashboard_status_get_
// handler() actually calls (verified line by line against the handler body,
// not against comment text naming these functions) -----------------------
bool lvgl_port_touch_is_calibrated(void) { return false; }
/* Test-settable, because the whole point of touch_cal_supported is that its
 * three values render differently on the web Diagnostics page -- a fixed
 * fake would only ever exercise one of them. The VALUE is faked here (this
 * executable cannot run lvgl_port.c); the mapping from value to wire string
 * is the real touch_cal_support_name(), linked in for real. */
static touch_cal_support_t s_fake_touch_cal_support = TOUCH_CAL_SUPPORT_SUPPORTED;
touch_cal_support_t lvgl_port_touch_cal_support(void) { return s_fake_touch_cal_support; }
const nvs_report_section_t *nvs_report_get(size_t *out_count) { *out_count = 0; return NULL; }
bool safety_ceiling_sync_is_standing_diverged(char *reason_out, size_t reason_cap)
{
    (void)reason_out;
    (void)reason_cap;
    return false;
}
bool watchdog_cfg_panic_disabled(void) { return false; }
bool boot_guard_is_recovery_mode(void) { return false; }
// relay_authority.h -- the factory reset in flight mark /api/status reports (HTTP audit L37 follow-up).
static bool s_fake_reset_in_flight = false;
bool relay_authority_reset_in_flight(void) { return s_fake_reset_in_flight; }
const char *unit_pref_suffix(unit_pref_t pref) { (void)pref; return "C"; }
static unit_pref_t s_fake_unit_pref = UNIT_PREF_CELSIUS;
unit_pref_t unit_pref_get(void) { return s_fake_unit_pref; }
size_t safety_cfg_store_param_count(void) { return 0; }
bool safety_cfg_store_get_by_index(size_t index, safety_cfg_param_t *out)
{
    (void)index;
    (void)out;
    return false;
}
bool zones_config_get_relay_mask(uint8_t zone_index, uint8_t *out_mask)
{
    (void)zone_index;
    *out_mask = 0;
    return false;
}
/* Must match the client_ip literal passed to web_auth_table_create_session()
 * in status_test_make_session() below -- ca7a7d31 bound session cookies to
 * the caller's IP, so a mismatch here makes http_auth_caller_is_admin()
 * silently fail to resolve even a real admin session's role. */
void ota_http_get_client_ip(httpd_req_t *req, char *out, size_t out_len)
{
    (void)req;
    if (out_len > 0) {
        strncpy(out, "10.0.0.9", out_len - 1);
        out[out_len - 1] = '\0';
    }
}

// ---------------------------------------------------------------------------
// esp_http_server.h stub bodies -- same shape as test_ota_http.c's own
// (a tiny test-controllable header field->value map plus fixed no-ops),
// duplicated here rather than shared because this is a separate executable
// with its own translation unit.
// ---------------------------------------------------------------------------
#define STUB_HDR_MAX 4
typedef struct { const char *field; char value[80]; bool set; } stub_hdr_t;
static stub_hdr_t s_stub_hdrs[STUB_HDR_MAX];

static void stub_headers_reset(void) { memset(s_stub_hdrs, 0, sizeof(s_stub_hdrs)); }

static void stub_header_set(const char *field, const char *value)
{
    for (int i = 0; i < STUB_HDR_MAX; i++) {
        if (!s_stub_hdrs[i].set || strcmp(s_stub_hdrs[i].field, field) == 0) {
            s_stub_hdrs[i].field = field;
            strncpy(s_stub_hdrs[i].value, value, sizeof(s_stub_hdrs[i].value) - 1);
            s_stub_hdrs[i].set = true;
            return;
        }
    }
}

size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *field)
{
    (void)r;
    for (int i = 0; i < STUB_HDR_MAX; i++) {
        if (s_stub_hdrs[i].set && strcmp(s_stub_hdrs[i].field, field) == 0) {
            return strlen(s_stub_hdrs[i].value);
        }
    }
    return 0;
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t val_size)
{
    (void)r;
    for (int i = 0; i < STUB_HDR_MAX; i++) {
        if (s_stub_hdrs[i].set && strcmp(s_stub_hdrs[i].field, field) == 0) {
            strncpy(val, s_stub_hdrs[i].value, val_size - 1);
            val[val_size - 1] = '\0';
            return ESP_OK;
        }
    }
    return ESP_FAIL;
}

int httpd_req_to_sockfd(httpd_req_t *r) { (void)r; return -1; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
    (void)r; (void)field; (void)value;
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    (void)r; (void)error; (void)msg;
    return ESP_OK;
}
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri_handler)
{
    (void)handle; (void)uri_handler;
    return ESP_OK;
}
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len) { (void)r; (void)buf; (void)buf_len; return 0; }
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *buf, size_t buf_len)
{
    (void)r; (void)buf; (void)buf_len;
    return ESP_OK;
}

esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    (void)buf_len;
    buf[0] = '\0'; // no ?diag=1 in these tests -- want_diag_detail stays false
    return ESP_OK;
}
esp_err_t httpd_query_key_value(const char *qs, const char *key, char *val, size_t val_size)
{
    (void)qs; (void)key; (void)val; (void)val_size;
    return ESP_FAIL;
}

// httpd_resp_set_type/httpd_resp_send/httpd_resp_sendstr/httpd_resp_set_status
// capture the body into s_last_resp_body, same convention as
// test_zones_http.c/test_ota_http.c, so a test can strstr() the JSON.
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { (void)r; (void)type; return ESP_OK; }
static char s_last_resp_body[8192];
static size_t s_last_resp_len;
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long long buf_len)
{
    (void)r;
    size_t n = (buf_len == HTTPD_RESP_USE_STRLEN) ? strlen(buf) : (size_t)buf_len;
    if (n >= sizeof(s_last_resp_body)) {
        n = sizeof(s_last_resp_body) - 1;
    }
    if (n > 0) {
        memcpy(s_last_resp_body, buf, n);
    }
    s_last_resp_body[n] = '\0';
    s_last_resp_len = n;
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    return httpd_resp_send(r, s, HTTPD_RESP_USE_STRLEN);
}
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status) { (void)r; (void)status; return ESP_OK; }

// dashboard_http_internal.h's shared log tag -- referenced by ESP_LOGE()
// calls in dashboard_status_http.c. s_dash itself is declared extern but
// never dereferenced by this file (grepped -- dashboard_status_http.c never
// touches s_dash.*), so it needs no definition here.
const char *DASH_TAG = "test_dashboard_status_http";

// See this file's header comment: dashboard_status_http.c is #included
// directly for the same seam reasons test_ota_http.c #includes ota_http.c.
#include "../drivers/http/dashboard_status_http.c"

// ---------------------------------------------------------------------------
// Session helper -- mints a real ADMIN/USER session in the real session
// table, same as test_ota_http.c's ota_status_test_make_session().
// ---------------------------------------------------------------------------
static const char *status_test_make_session(web_auth_session_role_t role, const char *token)
{
    uint8_t hash[32];
    size_t hash_len = 0;
    psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)token, strlen(token), hash, sizeof(hash), &hash_len);
    web_auth_table_create_session(http_session_table(), hash, "10.0.0.9", role, (uint32_t)0);
    return token;
}

static void reset_fake_status_with_known_build_identity(void)
{
    memset(&s_fake_status, 0, sizeof(s_fake_status));
    s_fake_status.safety_build_known = true;
    s_fake_status.safety_build_dirty = true;
    strncpy(s_fake_status.safety_build_commit, "deadbee5", sizeof(s_fake_status.safety_build_commit) - 1);
    strncpy(s_fake_status.safety_build_datetime, "2026-09-17 00:00:00",
            sizeof(s_fake_status.safety_build_datetime) - 1);
    s_fake_status.safety_config_version = 3;
    s_fake_status.safety_config_crc = 0xABCD;
    s_fake_status.fw_version_known = true;
    strncpy(s_fake_status.fw_version, "1.2.3", sizeof(s_fake_status.fw_version) - 1);
    strncpy(s_fake_status.fw_build, "Sep 17 2026 00:00:00", sizeof(s_fake_status.fw_build) - 1);
}

static void test_status_safety_tripped_key_follows_field(void)
{
    TEST_SECTION("dashboard_status_get_handler -- safety_tripped is the live latch, independent of the last-trip record");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    /* a cleared trip: the LAST record is still there, nothing is latched now */
    s_fake_status.trip_event_ever_received = true;
    s_fake_status.trip_reason = 2u;
    s_fake_status.safety_tripped = false;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler ok (cleared)");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_tripped\":false") != NULL, "last trip recorded but cleared -> false");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_reason\":2") != NULL, "the last-trip record is still served unchanged");
    s_fake_status.safety_tripped = true;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler ok (latched)");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_tripped\":true") != NULL, "latched -> true");
    s_fake_status.trip_event_ever_received = false;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler ok (no record)");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_tripped\":true") != NULL, "latched with no TRIP_EVENT record -> still true");
}

static void test_status_trip_is_test_only_for_reason_4(void)
{
    TEST_SECTION("dashboard_status_get_handler -- TEST_TRIP_PLAN 5.5: trip_is_test is true only for reason 4");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    /* WP3 review LOW-3: trip_is_test follows the LIVE DIAG (TRIPPED + reason 4 + fresh), not the
     * TRIP_EVENT cache (trip_reason), so it clears with the trip. */
    s_fake_status.diag_ever_received = true;
    s_fake_status.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    s_fake_status.diag_trip_reason = 4u;
    s_fake_status.diag_age_ms = 100u;
    s_fake_status.diag_frame_age_ms = 100u;
    s_fake_status.diag_since_reboot = true;
    /* TRIPFX4 LOW-1: a current TEST TRIP_EVENT bound to the DIAG by trip_seq. */
    s_fake_status.trip_event_ever_received = true;
    s_fake_status.trip_reason = 4u;
    s_fake_status.diag_trip_seq_known = true;
    s_fake_status.diag_trip_seq = 7u;
    s_fake_status.trip_last_seq = 7u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (reason 4)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":true") != NULL, "live DIAG TRIPPED reason 4 -> true");
    s_fake_status.diag_trip_reason = 2u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (reason 2)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "live reason 2 -> false");
    s_fake_status.persist_scratch_fallbacks = 7u; /* FX-05 */
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (FX-05)");
    TEST_CHECK(strstr(s_last_resp_body, "\"persist_scratch_fallbacks\":7") != NULL, "FX-05 fallback count is exposed");
    s_fake_status.pico_reboot_seq = 3u; /* PF-03 */
    s_fake_status.pico_reboot_latched = true;
    s_fake_status.pico_reboot_lost_trip_only = true;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (PF-03)");
    TEST_CHECK(strstr(s_last_resp_body, "\"pico_reboot_seq\":3,\"pico_reboot_latched\":true,\"pico_reboot_lost_trip_only\":true") != NULL,
               "PF-03 reboot count and latch state are exposed");
    s_fake_status.diag_trip_reason = 4u;
    s_fake_status.diag_state = SAFETY_LINK_DIAG_STATE_ARMED;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (cleared)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "not tripped (DIAG ARMED, stale TEST cache) -> false");
    /* TRIPFX4 LOW-1: TEST cleared, then a real trip (new seq, reason 2) before the next DIAG: the cached DIAG
     * still says TRIPPED reason 4 but the TRIP_EVENT disagrees -> false. */
    s_fake_status.diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
    s_fake_status.trip_reason = 2u;
    s_fake_status.trip_last_seq = 8u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (real trip after TEST)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "real trip after cleared TEST, DIAG not yet refreshed -> false");
    /* same seq bump but the new trip is ALSO reason 4: seq mismatch alone must drop the flag. */
    /* TRIPFX5 LOW-2: equal seqs but the TRIP_EVENT says reason 2 -> the reason term alone must drop it. */
    s_fake_status.trip_reason = 2u;
    s_fake_status.trip_last_seq = 7u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (equal seq, event reason 2)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "equal seq but TRIP_EVENT reason != 4 -> false");
    s_fake_status.trip_last_seq = 8u;
    s_fake_status.trip_reason = 4u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (seq mismatch)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "trip_seq mismatch -> false");
    s_fake_status.trip_last_seq = 7u;
    s_fake_status.diag_trip_seq_known = false;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (seq unknown)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "DIAG trip_seq unknown -> false");
    s_fake_status.diag_trip_seq_known = true;
    s_fake_status.trip_event_ever_received = false;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (no TRIP_EVENT)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "no TRIP_EVENT -> false (fail safe)");
    s_fake_status.trip_event_ever_received = true;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (restored)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":true") != NULL, "all conditions hold again -> true");
    /* TRIPFX5 LOW-1: TEST cleared; DIAG + TRIP_EVENT cache still say the TEST trip (fresh), but STATUS reads ARMED. */
    s_fake_status.safety_relay_known = true;
    s_fake_status.safety_heating_enabled = true;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (cleared, STATUS armed)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL,
               "stale DIAG TRIPPED reason 4 + cache, STATUS ARMED -> false");
    s_fake_status.safety_heating_enabled = false;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (STATUS tripped)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":true") != NULL, "STATUS known and not armed -> still true");
    s_fake_status.safety_relay_known = false;
    s_fake_status.diag_frame_age_ms = 60000u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (stale)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "stale DIAG -> false");
    /* TRIPFX3 LOW-B/M3: the bound is the DIAG's own age, pinned at SAFETY_LINK_DIAG_FRESH_MS; a fresh
     * STATUS frame (diag_age_ms) must not keep an old DIAG alive. */
    s_fake_status.diag_age_ms = 100u;
    s_fake_status.diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS - 1u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (edge-1)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":true") != NULL, "DIAG age bound-1 -> true");
    s_fake_status.diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (edge)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":true") != NULL,
               "DIAG age == bound -> true (inclusive, matches relay_authority_pico_diag_fresh)");
    s_fake_status.diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS + 1u;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (edge+1)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "DIAG age bound+1 -> false");
    /* LOW-C: a DIAG from the previous Pico boot never reads as a test trip. */
    s_fake_status.diag_frame_age_ms = 100u;
    s_fake_status.diag_since_reboot = false;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (old boot)");
    TEST_CHECK(strstr(s_last_resp_body, "\"trip_is_test\":false") != NULL, "old-boot DIAG -> false");
}

static void test_status_emits_aux_block(void)
{
    TEST_SECTION("dashboard_status_get_handler -- spare-relay WP-6: GET /api/status carries the enabled "
                 "aux outputs with on/off and source, and omits disabled ones");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.io_ready = true;
    s_fake_status.relay_on[1] = true;  /* aux 2: manual ON */
    s_fake_status.relay_on[2] = true;  /* aux 3: claimed by a run */
    s_fake_status.relay_on[3] = true;  /* relay 4: NOT an aux -- must not appear */
    s_fake_status.aux_enabled_mask = 0x07u;
    s_fake_status.aux_claim_mask = 0x04u;
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, ",\"aux\":[{\"relay\":1,\"on\":false,\"source\":\"off\"},"
                                        "{\"relay\":2,\"on\":true,\"source\":\"manual\"},"
                                        "{\"relay\":3,\"on\":true,\"source\":\"rule\"}]") != NULL,
              "enabled aux outputs listed with on/source; disabled relay 4 omitted");

    /* a failed relay read must not report a stale shadow as ON */
    s_fake_status.io_read_failed = true;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (read failed)");
    TEST_CHECK(strstr(s_last_resp_body, "{\"relay\":2,\"on\":false,\"source\":\"off\"}") != NULL,
              "io_read_failed: aux reports off, never the stale shadow");

    /* io not ready: no block at all */
    reset_fake_status_with_known_build_identity();
    s_fake_status.aux_enabled_mask = 0x0Fu;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (no io)");
    TEST_CHECK(strstr(s_last_resp_body, "\"aux\"") == NULL, "no relay board: no aux block");
}

static void test_status_web_auth_off_shows_build_identity(void)
{
    TEST_SECTION("dashboard_status_get_handler -- web auth OFF (default/never-configured board): "
                 "fw_build/safety_build_commit/_datetime/_dirty show their REAL values -- with auth "
                 "off anyone can already resolve as admin via the bootstrap path, so redacting from "
                 "that same caller protects nothing (corrected 2026-09-17, was wrongly redacted by "
                 "the first version of the finding-7 fix)");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = dashboard_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"fw_build\":\"Sep 17 2026 00:00:00\"") != NULL,
              "auth off (default board) -- real fw_build value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_commit\":\"deadbee5\"") != NULL,
              "auth off -- real safety_build_commit value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_datetime\":\"2026-09-17 00:00:00\"") != NULL,
              "auth off -- real safety_build_datetime value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_dirty\":true") != NULL,
              "auth off -- real safety_build_dirty value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_known\":true") != NULL,
              "safety_build_known stays unconditional");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_config_version\":3") != NULL,
              "safety_config_version stays unconditional");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_config_crc\":43981") != NULL,
              "safety_config_crc stays unconditional (0xABCD == 43981)");
    TEST_CHECK(strstr(s_last_resp_body, "\"fw_version_known\":true") != NULL,
              "fw_version_known stays unconditional");
    TEST_CHECK(strstr(s_last_resp_body, "\"fw_version\":\"1.2.3\"") != NULL,
              "fw_version stays unconditional and unredacted");
}

static void test_status_unauthenticated_redacts_build_identity(void)
{
    TEST_SECTION("dashboard_status_get_handler -- web auth ON, no cookie: the four build-identity "
                 "fields redacted to null");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = dashboard_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"fw_build\":null") != NULL, "no session -- fw_build redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_commit\":null") != NULL,
              "no session -- safety_build_commit redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_datetime\":null") != NULL,
              "no session -- safety_build_datetime redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_dirty\":null") != NULL,
              "no session -- safety_build_dirty redacted");
}

static void test_status_user_session_redacts_build_identity(void)
{
    TEST_SECTION("dashboard_status_get_handler -- web auth ON, USER-role session: still redacted");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    reset_fake_status_with_known_build_identity();
    const char *token = status_test_make_session(WEB_AUTH_SESSION_ROLE_USER, "user-token-status-1");
    stub_headers_reset();
    char cookie[64];
    snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
    stub_header_set("Cookie", cookie);

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = dashboard_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"fw_build\":null") != NULL, "USER role -- fw_build still redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_commit\":null") != NULL,
              "USER role -- safety_build_commit still redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_datetime\":null") != NULL,
              "USER role -- safety_build_datetime still redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_dirty\":null") != NULL,
              "USER role -- safety_build_dirty still redacted");
}

static void test_status_admin_session_gets_full_payload(void)
{
    TEST_SECTION("dashboard_status_get_handler -- web auth ON, ADMIN-role session: real values");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    reset_fake_status_with_known_build_identity();
    const char *token = status_test_make_session(WEB_AUTH_SESSION_ROLE_ADMIN, "admin-token-status-1");
    stub_headers_reset();
    char cookie[64];
    snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
    stub_header_set("Cookie", cookie);

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = dashboard_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"fw_build\":\"Sep 17 2026 00:00:00\"") != NULL,
              "ADMIN role -- real fw_build value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_commit\":\"deadbee5\"") != NULL,
              "ADMIN role -- real safety_build_commit value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_datetime\":\"2026-09-17 00:00:00\"") != NULL,
              "ADMIN role -- real safety_build_datetime value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_build_dirty\":true") != NULL,
              "ADMIN role -- real safety_build_dirty value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"safety_config_crc\":43981") != NULL,
              "safety_config_crc stays unconditional (0xABCD == 43981)");
}

/* The WEB half of "do not offer calibration where it is unsupported". The
 * web UI has no calibration ACTION to hide -- /api/status is read-only and
 * no route can start a calibration (the only invokers are the LCD's own
 * config nav cell and kiln_ui.c's boot gate) -- so what it must not do is
 * TELL the operator to run one on a panel that does not support it, which
 * is exactly what diagnostics_page.html did while touch_calibrated:false
 * was the only signal it had.
 *
 * ROUTE_TIER_OPEN: this field is unauthenticated on purpose, like the
 * touch_calibrated flag beside it -- it is a hardware capability, carrying
 * no build identity or credential material (2026-09-17 disclosure audit). */
static void test_status_touch_cal_supported_reports_each_state(void)
{
    TEST_SECTION("dashboard_status_get_handler -- touch_cal_supported reports the panel's real "
                 "calibration capability, so the web UI cannot demand a calibration run the "
                 "device does not offer");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");

    httpd_req_t req;

    /* Resistive panel: calibration IS supported, and touch_calibrated stays
     * the actionable signal (the fake above returns false). */
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_touch_cal_support = TOUCH_CAL_SUPPORT_SUPPORTED;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (supported)");
    TEST_CHECK(strstr(s_last_resp_body, "\"touch_cal_supported\":\"supported\"") != NULL,
              "supported panel -- touch_cal_supported:\"supported\"");
    TEST_CHECK(strstr(s_last_resp_body, "\"touch_calibrated\":false") != NULL,
              "supported panel -- touch_calibrated still reported independently (a supported "
              "panel that has never been calibrated is the normal first-boot state)");

    /* The bench unit's own FT6336U: no calibration is offered anywhere, and
     * the web page must say "not required", not "NOT CALIBRATED". */
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_touch_cal_support = TOUCH_CAL_SUPPORT_SELF_CALIBRATING;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK,
              "handler returns ESP_OK (self-calibrating)");
    TEST_CHECK(strstr(s_last_resp_body, "\"touch_cal_supported\":\"self_calibrating\"") != NULL,
              "self-calibrating panel -- touch_cal_supported:\"self_calibrating\" (the motivating "
              "case: this bench unit's capacitive panel)");

    /* Bring-up failed / no touch hardware. Must be DISTINGUISHABLE on the
     * wire from the self-calibrating case above -- an undetected controller
     * is an unknown and must never be published as "none needed". */
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_touch_cal_support = TOUCH_CAL_SUPPORT_NO_TOUCH;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (no touch)");
    TEST_CHECK(strstr(s_last_resp_body, "\"touch_cal_supported\":\"no_touch\"") != NULL,
              "no touch controller -- touch_cal_supported:\"no_touch\", NOT \"self_calibrating\"");
    TEST_CHECK(strstr(s_last_resp_body, "\"self_calibrating\"") == NULL,
              "no touch controller -- the self-calibrating spelling appears nowhere in the "
              "payload, so a bring-up failure cannot be read as 'no calibration needed'");

    /* Leave the module-level fake where every other test in this file found
     * it -- these tests run in sequence in one process. */
    s_fake_touch_cal_support = TOUCH_CAL_SUPPORT_SUPPORTED;
}

/* cfg_fs ask-first format refusal on /api/status: the pair of fields is
 * emitted ONLY while pending (the buffer's headroom is ~200 B), the reason
 * is passed through when it is JSON-safe, and an unsafe reason degrades to a
 * fixed string rather than corrupting the document. */
static void test_status_cfg_fs_format_pending_field(void)
{
    TEST_SECTION("dashboard_status_get_handler -- cfg_fs_format_pending/_reason appear only while "
                 "the cfg partition's ask-first format refusal is pending");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    httpd_req_t req;

    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (not pending)");
    TEST_CHECK(strstr(s_last_resp_body, "cfg_fs_format") == NULL,
              "not pending -- neither cfg_fs_format_ field is emitted");

    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.cfg_fs_format_pending = true;
    s_fake_status.cfg_fs_format_reason = "LittleFS superblock found (corrupt)";
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (pending)");
    TEST_CHECK(strstr(s_last_resp_body, "\"cfg_fs_format_pending\":true") != NULL,
              "pending -- cfg_fs_format_pending:true present");
    TEST_CHECK(strstr(s_last_resp_body, "\"cfg_fs_format_reason\":\"LittleFS superblock found (corrupt)\"") != NULL,
              "pending -- reason string passed through");
    TEST_CHECK(s_last_resp_body[strlen(s_last_resp_body) - 1] == '}', "pending -- document still closes");

    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.cfg_fs_format_pending = true;
    s_fake_status.cfg_fs_format_reason = "bad \"quote\"";
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (unsafe reason)");
    TEST_CHECK(strstr(s_last_resp_body, "\"cfg_fs_format_reason\":\"reason unavailable\"") != NULL,
              "unsafe reason degrades to a fixed string, JSON stays valid");
    TEST_CHECK(strstr(s_last_resp_body, "bad") == NULL, "unsafe reason text is not echoed");

    /* Web auth ON: the flag is dashboard-visible to everyone, the reason text
     * only to an admin session (same gate as the build identity). */
    web_auth_policy_t on = { .web_enabled = true, .lcd_enabled = false,
                              .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(web_auth_store_set_policy(&on) == HAL_OK, "setup: auth-on policy persisted");

    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.cfg_fs_format_pending = true;
    s_fake_status.cfg_fs_format_reason = "LittleFS superblock found (corrupt)";
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (auth on, no session)");
    TEST_CHECK(strstr(s_last_resp_body, "\"cfg_fs_format_pending\":true") != NULL,
              "auth on, no session -- cfg_fs_format_pending:true still emitted (dashboard banner)");
    TEST_CHECK(strstr(s_last_resp_body, "cfg_fs_format_reason") == NULL &&
              strstr(s_last_resp_body, "superblock") == NULL,
              "auth on, no session -- reason text withheld");
    TEST_CHECK(s_last_resp_body[strlen(s_last_resp_body) - 1] == '}', "auth on, no session -- document still closes");

    reset_fake_status_with_known_build_identity();
    {
        const char *token = status_test_make_session(WEB_AUTH_SESSION_ROLE_USER, "user-token-status-cfgfs");
        stub_headers_reset();
        char cookie[64];
        snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
        stub_header_set("Cookie", cookie);
    }
    s_fake_status.cfg_fs_format_pending = true;
    s_fake_status.cfg_fs_format_reason = "LittleFS superblock found (corrupt)";
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (auth on, USER)");
    TEST_CHECK(strstr(s_last_resp_body, "\"cfg_fs_format_pending\":true") != NULL &&
              strstr(s_last_resp_body, "cfg_fs_format_reason") == NULL,
              "auth on, USER session -- flag yes, reason withheld");

    reset_fake_status_with_known_build_identity();
    {
        const char *token = status_test_make_session(WEB_AUTH_SESSION_ROLE_ADMIN, "admin-token-status-cfgfs");
        stub_headers_reset();
        char cookie[64];
        snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
        stub_header_set("Cookie", cookie);
    }
    s_fake_status.cfg_fs_format_pending = true;
    s_fake_status.cfg_fs_format_reason = "LittleFS superblock found (corrupt)";
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (auth on, ADMIN)");
    TEST_CHECK(strstr(s_last_resp_body, "\"cfg_fs_format_pending\":true") != NULL &&
              strstr(s_last_resp_body, "\"cfg_fs_format_reason\":\"LittleFS superblock found (corrupt)\"") != NULL,
              "auth on, ADMIN session -- flag and reason both present");
}

// HTTP audit L37 follow-up (LOW-1): factory_reset_in_flight follows relay_authority's reset mark.
static void test_status_factory_reset_in_flight_field(void)
{
    TEST_SECTION("dashboard_status_get_handler -- factory_reset_in_flight follows the reset mark");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    httpd_req_t req;

    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_reset_in_flight = false;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (no reset)");
    TEST_CHECK(strstr(s_last_resp_body, "\"factory_reset_in_flight\":false") != NULL,
              "no reset in flight -- factory_reset_in_flight:false");

    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_reset_in_flight = true;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK (reset in flight)");
    s_fake_reset_in_flight = false;
    TEST_CHECK(strstr(s_last_resp_body, "\"factory_reset_in_flight\":true") != NULL,
              "reset in flight -- factory_reset_in_flight:true");
}

// MED-2: the longest swap boot-fault kind name must reach /api/status whole.
static void test_status_swap_boot_fault_kind_not_truncated(void)
{
    TEST_SECTION("dashboard_status_get_handler -- swap boot fault kind carried in full");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    httpd_req_t req;
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.kiln_cfg_swap_boot_fault = true;
    strncpy(s_fake_status.kiln_cfg_swap_boot_fault_kind, "rollback_active_id_unsaved",
            sizeof(s_fake_status.kiln_cfg_swap_boot_fault_kind) - 1);
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"kiln_cfg_swap_boot_fault_kind\":\"rollback_active_id_unsaved\"") != NULL,
              "full kind string in /api/status JSON");
}

/* A channel assigned to no zone is "unused": the flag is on the wire only when true (the JSON buffer's
 * headroom is small) so the dashboard can show it neutrally instead of as a red fault. */
static void test_status_unassigned_channel_flag(void)
{
    TEST_SECTION("dashboard_status_get_handler -- unassigned:true only on channels no zone owns");
    httpd_req_t req;
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.thermo_ready = true;
    s_fake_status.channel_count = 2;
    s_fake_status.channels[0].channel = 0;
    s_fake_status.channels[0].valid = true;
    s_fake_status.channels[0].unassigned = false;
    s_fake_status.channels[1].channel = 1;
    s_fake_status.channels[1].valid = false;
    s_fake_status.channels[1].unassigned = true;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    const char *first = strstr(s_last_resp_body, "\"channels\":[");
    const char *flag = strstr(s_last_resp_body, "\"unassigned\":true");
    TEST_CHECK(first != NULL && flag != NULL && flag > first, "unassigned:true is emitted for the unowned channel");
    TEST_CHECK(flag != NULL && strstr(flag + 1, "\"unassigned\"") == NULL && strstr(first, "\"unassigned\"") == flag,
              "unassigned appears exactly once: an assigned channel carries no flag");
    s_fake_status.thermo_ready = false;
    s_fake_status.channel_count = 0;
    memset(s_fake_status.channels, 0, sizeof(s_fake_status.channels));
}

/* The wizard page (test_setup_wizard.js) reads the live temperature from channels[] and safety_temp_c. This test pins the
 * serializer's real output for a fixed status against test/fixtures/status_live_temps.json, and the node test loads the same
 * file, so the page test can never use a hand-made shape. Set STATUS_FIXTURE_WRITE=1 to rewrite the file. */
static void test_status_live_temps_match_fixture(void)
{
    TEST_SECTION("dashboard_status_get_handler -- channels[] and safety_temp_c match the committed fixture");
    httpd_req_t req;
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.thermo_ready = true;
    s_fake_status.channel_count = 3;
    const float temps[3] = {21.5f, 823.4f, 1001.25f};
    for (int i = 0; i < 3; i++) {
        s_fake_status.channels[i].channel = (uint8_t)i;
        s_fake_status.channels[i].valid = (i != 2);
        s_fake_status.channels[i].temp_c = temps[i];
        s_fake_status.channels[i].cj_c = 24.0f;
        s_fake_status.channels[i].fault_status = (i == 2) ? 1 : 0;
    }
    s_fake_status.safety_temp_valid = true;
    s_fake_status.safety_temp_c = 815.5f;
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    char got[2048];
    const char *a = strstr(s_last_resp_body, "\"channels\":[");
    const char *aend = a ? strchr(a, ']') : NULL;
    const char *b = strstr(s_last_resp_body, "\"safety_temp_c\":");
    const char *bend = b ? b + strcspn(b, ",}") : NULL;
    TEST_CHECK(a && aend && b && bend, "channels[] and safety_temp_c are present");
    if (a && aend && b && bend) {
        snprintf(got, sizeof(got), "{%.*s,%.*s}", (int)(aend + 1 - a), a, (int)(bend - b), b);
        char fixture[500];
        snprintf(fixture, sizeof(fixture), "%s", __FILE__);
        char *slash = strrchr(fixture, '\\');
        char *slash2 = strrchr(fixture, '/');
        if (slash2 > slash) slash = slash2;
        snprintf(slash != NULL ? slash + 1 : fixture, sizeof(fixture) - (size_t)(slash != NULL ? slash + 1 - fixture : 0), "fixtures/status_live_temps.json");
        if (getenv("STATUS_FIXTURE_WRITE") != NULL) {
            FILE *w = fopen(fixture, "wb");
            if (w) { fputs(got, w); fclose(w); }
        }
        char want[2048] = {0};
        FILE *f = fopen(fixture, "rb");
        size_t n = f ? fread(want, 1, sizeof(want) - 1, f) : 0;
        if (f) fclose(f);
        want[n] = '\0';
        while (n > 0 && (want[n - 1] == '\n' || want[n - 1] == '\r')) want[--n] = '\0';
        TEST_CHECK(f != NULL && strcmp(got, want) == 0, "the serializer output equals the committed fixture (the wizard page test loads it)");
    }
    s_fake_status.thermo_ready = false;
    s_fake_status.channel_count = 0;
    s_fake_status.safety_temp_valid = false;
    memset(s_fake_status.channels, 0, sizeof(s_fake_status.channels));
}

static void test_status_j7_ride_fields(void)
{
    TEST_SECTION("dashboard_status_get_handler -- j7drop: drdy_provider and j7_ride_ready are emitted, each for both values");
    httpd_req_t req;
    for (int v = 0; v < 4; v++) {
        reset_fake_status_with_known_build_identity();
        stub_headers_reset();
        s_fake_status.drdy_provider = (v & 1) != 0;
        s_fake_status.j7_ride_ready = (v & 2) != 0;
        memset(&req, 0, sizeof(req));
        TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "j7drop: handler returns ESP_OK");
        TEST_CHECK(strstr(s_last_resp_body, s_fake_status.drdy_provider ? "\"drdy_provider\":true" : "\"drdy_provider\":false") != NULL,
                   "j7drop: drdy_provider follows the field");
        TEST_CHECK(strstr(s_last_resp_body, s_fake_status.j7_ride_ready ? "\"j7_ride_ready\":true" : "\"j7_ride_ready\":false") != NULL,
                   "j7drop: j7_ride_ready follows the field");
    }
}

static void test_status_cooling_object_public_and_complete(void)
{
    TEST_SECTION("dashboard_status_get_handler -- the cooling object is on the public route, logged out, with every key the page reads");
    httpd_req_t req;
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    reset_fake_status_with_known_build_identity();
    memset(&s_fake_cooling, 0, sizeof(s_fake_cooling));
    s_fake_cooling.info.state = COOLING_COOLING;
    s_fake_cooling.info.rate_valid = true;
    s_fake_cooling.info.rate_c_per_h = 105.3f;
    s_fake_cooling.info.eta_valid = true;
    s_fake_cooling.info.eta_s = 22800u;
    s_fake_cooling.info.hot_c = 412.3f;
    s_fake_cooling.info.safe_c = 93.3f;
    s_fake_cooling.src = COOLING_SRC_MEASURED;
    s_fake_cooling.tbl_s[0] = 1000u;
    stub_headers_reset();
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "cooling: handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"cooling\":{\"state\":2,\"sensor\":0,\"rate_c_h\":105.3,\"eta_s\":22800,\"hot_c\":412.3,\"safe_c\":93.3,\"src\":2,\"tbl_s\":[1000,") != NULL,
               "cooling: the object is present for a caller with no session while web auth is on");
    s_fake_cooling.info.state = COOLING_MEASURING;
    s_fake_cooling.info.sensor = 2;
    s_fake_cooling.info.rate_valid = false;
    s_fake_cooling.info.eta_valid = false;
    stub_headers_reset();
    memset(&req, 0, sizeof(req));
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "cooling measuring: handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"state\":1,\"sensor\":2,\"rate_c_h\":null,\"eta_s\":null") != NULL,
               "cooling: measuring has no rate and no time (null), never a number; a missing sensor is published");
    TEST_CHECK(strstr(s_last_resp_body, "\"cooling\"") < strrchr(s_last_resp_body, '}'), "cooling: inside the one JSON document");
}

static void test_status_trip_cause_follows_the_chosen_unit(void);
static void run_test_dashboard_status_http(void)
{
    test_status_cooling_object_public_and_complete();
    test_status_unassigned_channel_flag();
    test_status_j7_ride_fields();
    test_status_live_temps_match_fixture();
    test_status_swap_boot_fault_kind_not_truncated();
    test_status_factory_reset_in_flight_field();
    test_status_cfg_fs_format_pending_field();
    test_status_touch_cal_supported_reports_each_state();
    test_status_web_auth_off_shows_build_identity();
    test_status_safety_tripped_key_follows_field();
    test_status_trip_is_test_only_for_reason_4();
    test_status_emits_aux_block();
    test_status_unauthenticated_redacts_build_identity();
    test_status_user_session_redacts_build_identity();
    test_status_admin_session_gets_full_payload();
    test_status_trip_cause_follows_the_chosen_unit();
}

static void test_status_trip_cause_follows_the_chosen_unit(void)
{
    TEST_SECTION("dashboard_status_get_handler -- trip_reason_cause is rendered in the chosen unit, no marker byte reaches the JSON (AUDIT5 LOW-1)");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    reset_fake_status_with_known_build_identity();
    stub_headers_reset();
    s_fake_status.trip_event_ever_received = true;
    s_fake_status.trip_reason = 1u;
    s_fake_status.trip_safety_tc_c = 1300.0f;
    s_fake_status.trip_deciding_threshold = 1257.1f;
    s_fake_unit_pref = UNIT_PREF_CELSIUS;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler ok (C)");
    TEST_CHECK(strstr(s_last_resp_body, "1300.0C") != NULL, "C: the reading reads as before");
    TEST_CHECK(strchr(s_last_resp_body, '\x01') == NULL && strchr(s_last_resp_body, '\x02') == NULL &&
                   strstr(s_last_resp_body, "\\u0001") == NULL && strstr(s_last_resp_body, "\\u0002") == NULL,
               "C: no marker byte or escape in the JSON");
    s_fake_unit_pref = UNIT_PREF_FAHRENHEIT;
    TEST_CHECK(dashboard_status_get_handler(&req) == ESP_OK, "handler ok (F)");
    TEST_CHECK(strstr(s_last_resp_body, "2372.0F") != NULL, "F: 1300.0 C is shown as 2372.0F");
    TEST_CHECK(strstr(s_last_resp_body, "1300.0C") == NULL, "F: the Celsius number is gone");
    TEST_CHECK(strchr(s_last_resp_body, '\x01') == NULL && strchr(s_last_resp_body, '\x02') == NULL &&
                   strstr(s_last_resp_body, "\\u0001") == NULL && strstr(s_last_resp_body, "\\u0002") == NULL,
               "F: no marker byte or escape in the JSON");
    s_fake_unit_pref = UNIT_PREF_CELSIUS;
}

int main(void)
{
    run_test_dashboard_status_http();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
