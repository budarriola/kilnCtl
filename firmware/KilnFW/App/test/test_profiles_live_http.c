// Host tests for App/drivers/http/profiles_live_http.c (docs/LIVE_PROFILE_EDIT.md
// pass 2, section 10/11). Its own SEPARATE executable, same "#include the .c
// directly" convention as test_profiles_http.c/test_live_profile.c: this file
// reaches every one of profiles_live_http.c's `static` handlers with no other
// seam. Links the REAL live_profile.c (host hal_kv backend, fake_kv.c) so the
// fork/save/decide storage paths are exercised for real; fakes the httpd-tier
// seams (profiles_http_get/save, profiles_parse_profile_fields,
// profiles_validate_candidate, profile_executor_get_live_status,
// profiles_builtin_*, wifi_provision_http_get_server/kiln_http_register) the
// same way test_live_profile.c fakes profile_encode_current_blob() --
// profiles_http.c/profiles_edit_http.c are NOT linked here, so this file
// supplies deterministic stand-ins instead. Real coverage for those
// functions' own bodies lives in test_profiles_http.c. The httpd request/
// response capture stubs below (s_resp_status/s_resp_body, a capturing
// httpd_req_recv() reading from a test-staged buffer) copy test_ota_http.c's
// pattern.
#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "hal_kv.h"
#include "fake_kv.h"

// Pull the REAL type/prototype declarations in ahead of the fakes below
// (profiles_http_internal.h/profiles_builtin.h/profile_executor.h are also
// #included transitively later via profiles_live_http.c's own #includes --
// doing it here first, instead of re-declaring these types/signatures by
// hand, means the fakes below are checked against the one real signature
// rather than risking a silently-mismatched hand copy).
#include "profile_executor.h"
#include "profiles_builtin.h"
#include "../drivers/http/profiles_http_internal.h"
#include "../drivers/persist/profile_trims.h" /* WP5b: the fake parser honours carry with the shared rule */

// live_profile.c guards its own internal shim declaration of
// profile_decode_result_t behind this macro (see that file's header
// comment) -- defining the macro here, ahead of its #include below, tells
// it profiles_http_internal.h (pulled in just above) already provides the
// real type, so it does not also declare its own duplicate.
#define PROFILE_DECODE_RESULT_SHIM_DECLARED

// ---- fakes: the shared wire format (profiles_http.c, not linked here) --
// live_profile.c reuses profile_encode_current_blob()/profile_decode_blob();
// same trivial memcpy stand-in test_live_profile.c uses (the real format's
// correctness is test_profiles_http.c's job).
size_t profile_encode_current_blob(const profile_t *profile, void *out, size_t cap)
{
    if (!profile || !out || cap < sizeof(profile_t)) {
        return 0;
    }
    memcpy(out, profile, sizeof(profile_t));
    return sizeof(profile_t);
}

profile_decode_result_t profile_decode_blob(const void *blob, size_t len, profile_t *out, const char **err_reason)
{
    if (!blob || !out || len != sizeof(profile_t)) {
        if (err_reason) {
            *err_reason = "bad length";
        }
        return PROFILE_DECODE_CORRUPT;
    }
    memcpy(out, blob, sizeof(profile_t));
    return PROFILE_DECODE_OK;
}

// ---- fakes: profiles_builtin.h --------------------------------------------
static bool g_fake_builtin_on = false;
static builtin_profile_t g_fake_builtin;

bool profiles_builtin_id_valid(uint8_t id)
{
    return g_fake_builtin_on && id == PROFILE_BUILTIN_ID_BASE;
}
const builtin_profile_t *profiles_builtin_entry(uint8_t id)
{
    return profiles_builtin_id_valid(id) ? &g_fake_builtin : NULL;
}
bool profiles_builtin_get(uint8_t id, profile_t *out)
{
    if (!profiles_builtin_id_valid(id) || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    strncpy(out->name, g_fake_builtin.code, sizeof(out->name) - 1);
    out->segment_count = g_fake_builtin.segment_count;
    memcpy(out->segments, g_fake_builtin.segments, sizeof(out->segments));
    return true;
}

// ---- fakes: s_profiles/profiles_slot_used (profiles_http_internal.h) ------
static profiles_state_t g_fake_profiles_state;
profiles_state_t *profiles_storage_ensure(void)
{
    return &g_fake_profiles_state;
}
bool profiles_slot_used(uint8_t id)
{
    if (id >= PROFILES_MAX_COUNT) {
        return false;
    }
    return (g_fake_profiles_state.used_bitmap.words[0] & (1u << id)) != 0;
}
void profiles_slot_set(uint8_t id)
{
    if (id < PROFILES_MAX_COUNT) {
        g_fake_profiles_state.used_bitmap.words[0] |= (1u << id);
    }
}
void profiles_slot_clear(uint8_t id)
{
    if (id < PROFILES_MAX_COUNT) {
        g_fake_profiles_state.used_bitmap.words[0] &= ~(1u << id);
    }
}

// ---- fakes: profiles_http_get/save/delete (real impl is profiles_http.c,
// not linked here) -- a tiny in-memory slot array is enough to exercise
// profiles_live_http.c's own call sites (fork's origin read, decide's
// save_as/overwrite writes). ----------------------------------------------
static profile_t g_fake_slots[PROFILES_MAX_COUNT];
static bool g_fake_profiles_http_get_fail = false;
static bool g_fake_profiles_http_save_fail = false;
static bool g_fake_profiles_http_save_unpersisted = false;
static bool g_fake_profiles_http_save_unreadable = false;
static void (*g_fake_save_hook)(void) = NULL; /* runs once inside the fake save: another task acting mid-decide */

bool profiles_http_get(uint8_t id, profile_t *out)
{
    if (g_fake_profiles_http_get_fail || id >= PROFILES_MAX_COUNT || !profiles_slot_used(id) || !out) {
        return false;
    }
    *out = g_fake_slots[id];
    return true;
}
bool profiles_http_save_ex(uint8_t requested_id, const profile_t *candidate, uint8_t *out_id,
                           uint8_t *out_warning_count, bool *out_persisted, char *err_msg, size_t err_cap);
bool profiles_http_save(uint8_t requested_id, const profile_t *candidate, uint8_t *out_id, uint8_t *out_warning_count,
                         char *err_msg, size_t err_cap)
{
    return profiles_http_save_ex(requested_id, candidate, out_id, out_warning_count, NULL, err_msg, err_cap);
}
bool profiles_http_save_ex(uint8_t requested_id, const profile_t *candidate, uint8_t *out_id,
                           uint8_t *out_warning_count, bool *out_persisted, char *err_msg, size_t err_cap)
{
    if (g_fake_save_hook) {
        void (*h)(void) = g_fake_save_hook;
        g_fake_save_hook = NULL;
        h();
    }
    if (out_persisted) {
        *out_persisted = !g_fake_profiles_http_save_unpersisted;
    }
    if (g_fake_profiles_http_save_unreadable) {
        snprintf(err_msg, err_cap, "%s", PROFILES_SAVE_ERR_STORE_UNREADABLE);
        return false;
    }
    if (g_fake_profiles_http_save_fail) {
        snprintf(err_msg, err_cap, "save refused (test)");
        return false;
    }
    uint8_t id = requested_id;
    if (id >= PROFILES_MAX_COUNT) {
        for (id = 0; id < PROFILES_MAX_COUNT; id++) {
            if (!profiles_slot_used(id)) {
                break;
            }
        }
        if (id >= PROFILES_MAX_COUNT) {
            snprintf(err_msg, err_cap, "no free slot");
            return false;
        }
    }
    g_fake_slots[id] = *candidate;
    profiles_slot_set(id);
    if (g_fake_profiles_http_save_unpersisted && requested_id >= PROFILES_MAX_COUNT) {
        profiles_slot_clear(id); /* mirrors the real save_ex in-lock rollback */
    }
    if (out_id) {
        *out_id = id;
    }
    if (out_warning_count) {
        *out_warning_count = 0;
    }
    return true;
}
bool profiles_http_delete(uint8_t id)
{
    if (id >= PROFILES_MAX_COUNT || !profiles_slot_used(id)) {
        return false;
    }
    profiles_slot_clear(id);
    return true;
}

// ---- fakes: profiles_parse_profile_fields/profiles_validate_candidate
// (real impl is profiles_edit_http.c, not linked here). Body format for
// these tests is a single token: any body containing "badbound" parses to
// a candidate named "badbound" that validate_candidate always rejects
// (simulating a bound violation whose err_msg names the segment/value/
// limit, per the real function's contract); g_fake_parse_ok=false
// simulates a parse failure regardless of body. -----------------------------
static bool g_fake_parse_ok = true;
/* When set the fake parser behaves like a real one that sets only the fields it knows: it does NOT memset, and it
 * records whether the memory it was handed carried zero trims (H1: the candidate is a poisoned, unzeroed heap block). */
static bool g_fake_parse_partial = false;
static bool g_fake_parse_saw_zero_trims = false;
/* WP5b: the carry the handler handed the parser (the CURRENT working copy), recorded so a test can assert it. */
static bool g_fake_parse_got_carry = false;
static profile_t g_fake_parse_carry_copy;

bool profiles_parse_profile_fields(const char *body, profile_t *p, const profile_t *carry, bool *trims_cleared,
                                   char *err_msg, size_t err_cap)
{
    g_fake_parse_got_carry = (carry != NULL);
    if (carry) g_fake_parse_carry_copy = *carry;
    if (trims_cleared) *trims_cleared = false;
    if (!g_fake_parse_ok) {
        snprintf(err_msg, err_cap, "bad parse (test)");
        return false;
    }
    if (g_fake_parse_partial) {
        g_fake_parse_saw_zero_trims = true;
        for (unsigned z = 0; z < PROFILE_TRIM_ZONES; z++) {
            if (p->zone_trim_c[z] != 0.0f) g_fake_parse_saw_zero_trims = false;
        }
        memset(p->name, 0, sizeof(p->name));
        p->zone_mask = 0; /* equals the forked origin's mask (the window refuses a mask change) */
        p->trim_seg = PROFILE_TRIM_SEG_NONE; /* the real parser sets the v5 tail explicitly too */
        memset(p->zone_trim_c, 0, sizeof(p->zone_trim_c));
        strncpy(p->name, "cand", sizeof(p->name) - 1);
        p->segment_count = 1;
        p->segments[0].target_c = 100.0f;
        return true;
    }
    memset(p, 0, sizeof(*p));
    strncpy(p->name, (body && strstr(body, "badbound")) ? "badbound" : "cand", sizeof(p->name) - 1);
    p->segment_count = 1;
    p->segments[0].target_c = 100.0f;
    /* Honour carry like the real parser (shared rule), so a handler that passes NULL loses the trims. */
    bool moved = profile_trims_carry(p, carry, body && strstr(body, "clear_trims=1") != NULL);
    if (trims_cleared) *trims_cleared = moved;
    return true;
}

bool profiles_validate_candidate(const profile_t *candidate, profile_validate_mode_t mode, char *warnings_json,
                                  size_t warnings_json_cap, char *err_msg, size_t err_cap)
{
    (void)mode;
    if (warnings_json && warnings_json_cap) {
        warnings_json[0] = '\0';
    }
    if (strcmp(candidate->name, "badbound") == 0) {
        snprintf(err_msg, err_cap, "segment 0 target 3000.0 exceeds limit 2015.0");
        return false;
    }
    return true;
}

// ---- fakes: zone facts the shared trim rule (profile_trim_zones.h) reads ----
static float g_fake_trim_zone_max[3] = {1300.0f, 1300.0f, 1300.0f};
static bool g_fake_trim_zone_monitor[3];
bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (out_max_temp_c) *out_max_temp_c = zone_index < 3 ? g_fake_trim_zone_max[zone_index] : 0.0f;
    if (out_min_temp_c) *out_min_temp_c = 0.0f;
    return zone_index < 3;
}
bool zone_is_on_off(uint8_t zone_index) { (void)zone_index; return false; }
bool zone_is_monitor_only(uint8_t zone_index) { return zone_index < 3 && g_fake_trim_zone_monitor[zone_index]; }

// ---- fakes: profile_executor.h's live-status accessor ---------------------
static profile_executor_live_status_t g_fake_live_status;
void profile_executor_get_live_status(profile_executor_live_status_t *out)
{
    *out = g_fake_live_status;
}

// ---- fake: executor running copy (WP7b) ------------------------------------
static bool g_fake_running_valid;
static profile_t g_fake_running;
bool profile_executor_get_running_profile(profile_t *out, uint8_t expect_profile_id)
{
    if (!g_fake_running_valid || expect_profile_id != g_fake_live_status.profile_id) return false;
    *out = g_fake_running;
    return true;
}

// ---- fakes: wifi_provision_http.h / http_auth_http.h ----------------------
static httpd_handle_t g_fake_server = (httpd_handle_t)0x1234;
static bool g_fake_no_server = false;
httpd_handle_t wifi_provision_http_get_server(void)
{
    return g_fake_no_server ? NULL : g_fake_server;
}
static int g_fake_register_count = 0;
esp_err_t kiln_http_register(httpd_handle_t server, const httpd_uri_t *uri_handler)
{
    (void)server;
    (void)uri_handler;
    g_fake_register_count++;
    return ESP_OK;
}

// ---- fakes: web_encoding.h --------------------------------------------
bool web_client_accepts_gzip(httpd_req_t *req)
{
    (void)req;
    return true;
}
esp_err_t web_send_gzip_not_acceptable(httpd_req_t *req, const char *tag, const char *page_name)
{
    (void)req;
    (void)tag;
    (void)page_name;
    return ESP_FAIL;
}
void web_set_asset_cache_headers(httpd_req_t *req)
{
    (void)req;
}

// gzip-embedded page symbols the real firmware gets from the linker.
const uint8_t live_profile_page_html_gz_start[] = {0x1f, 0x8b};
const uint8_t live_profile_page_html_gz_end[] = {0};

// ---- httpd request/response capture stubs (test_ota_http.c's pattern) -----
static const char *s_stub_body_ptr;
static size_t s_stub_body_len;
static size_t s_stub_body_pos;
// Fuzz hooks (HTTP body fuzz part 3): after s_stub_fail_after bytes were handed
// out every recv returns s_stub_fail_ret (0 = EOF, <0 = error).
static size_t s_stub_fail_after = (size_t)-1;
static int s_stub_fail_ret = 0;

static char s_resp_status[32];
static char s_resp_body[1024];

static void stub_reset_http(void)
{
    s_stub_body_ptr = NULL;
    s_stub_body_len = 0;
    s_stub_body_pos = 0;
    s_stub_fail_after = (size_t)-1;
    s_stub_fail_ret = 0;
    strncpy(s_resp_status, "200 OK", sizeof(s_resp_status) - 1);
    s_resp_status[sizeof(s_resp_status) - 1] = '\0';
    s_resp_body[0] = '\0';
}

static void stub_set_body(const char *body)
{
    s_stub_body_ptr = body;
    s_stub_body_len = body ? strlen(body) : 0;
    s_stub_body_pos = 0;
}

int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    if (s_stub_body_pos >= s_stub_fail_after) {
        return s_stub_fail_ret;
    }
    size_t remaining = s_stub_body_len - s_stub_body_pos;
    if (s_stub_fail_after != (size_t)-1 && s_stub_body_pos + remaining > s_stub_fail_after) {
        remaining = s_stub_fail_after - s_stub_body_pos;
    }
    size_t n = remaining < buf_len ? remaining : buf_len;
    if (n == 0) {
        return 0;
    }
    memcpy(buf, s_stub_body_ptr + s_stub_body_pos, n);
    s_stub_body_pos += n;
    return (int)n;
}

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri_handler)
{
    (void)handle;
    (void)uri_handler;
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type)
{
    (void)r;
    (void)type;
    return ESP_OK;
}
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
    (void)r;
    (void)field;
    (void)value;
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long long buf_len)
{
    (void)r;
    // Captured, not discarded: the landing-pass review fix moved every
    // refusal on this surface onto httpd_resp_send() with a JSON
    // {"ok":false,"error":...} body, so a stub that threw the body away
    // would silently hollow out every err-message assertion below.
    if (buf && buf_len > 0) {
        size_t n = (size_t)buf_len;
        if (n >= sizeof(s_resp_body)) {
            n = sizeof(s_resp_body) - 1;
        }
        memcpy(s_resp_body, buf, n);
        s_resp_body[n] = '\0';
    }
    return ESP_OK;
}
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *buf, size_t buf_len)
{
    (void)r;
    if (buf && buf_len > 0) {
        size_t n = buf_len;
        if (n >= sizeof(s_resp_body)) {
            n = sizeof(s_resp_body) - 1;
        }
        memcpy(s_resp_body, buf, n);
        s_resp_body[n] = '\0';
    }
    return ESP_OK;
}
/* backup-import LOW-3 fence: restore-in-flight flag and 409 sender fakes. */
static bool s_test_restore_in_flight;
static int s_test_refusals;
bool backup_import_restore_in_flight(void)
{
    return s_test_restore_in_flight;
}
esp_err_t system_mode_gate_http_send_refusal(httpd_req_t *req, const char *reason)
{
    (void)req;
    (void)reason;
    s_test_refusals++;
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    (void)r;
    snprintf(s_resp_status, sizeof(s_resp_status), "%d", (int)error);
    strncpy(s_resp_body, msg ? msg : "", sizeof(s_resp_body) - 1);
    s_resp_body[sizeof(s_resp_body) - 1] = '\0';
    return ESP_OK;
}
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status)
{
    (void)r;
    strncpy(s_resp_status, status ? status : "", sizeof(s_resp_status) - 1);
    s_resp_status[sizeof(s_resp_status) - 1] = '\0';
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    (void)r;
    strncpy(s_resp_body, s ? s : "", sizeof(s_resp_body) - 1);
    s_resp_body[sizeof(s_resp_body) - 1] = '\0';
    return ESP_OK;
}

// GET /api/profile/live?content=1 -- query-string seam.
static const char *s_stub_query = NULL;
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    if (!s_stub_query) {
        return ESP_ERR_NOT_FOUND;
    }
    strncpy(buf, s_stub_query, buf_len - 1);
    buf[buf_len - 1] = '\0';
    return ESP_OK;
}
esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t val_size)
{
    size_t klen = strlen(key);
    const char *p2 = qry;
    while (p2 && *p2) {
        if (strncmp(p2, key, klen) == 0 && p2[klen] == '=') {
            const char *v = p2 + klen + 1;
            const char *amp = strchr(v, '&');
            size_t n = amp ? (size_t)(amp - v) : strlen(v);
            if (n >= val_size) {
                n = val_size - 1;
            }
            memcpy(val, v, n);
            val[n] = '\0';
            return ESP_OK;
        }
        p2 = strchr(p2, '&');
        if (p2) {
            p2++;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

// profiles_live_http.c itself calls dashboard_json.h's PROJECT-WIDE
// json_escape() (quote/backslash only -- out of scope for the Opus review of
// 5dd23944 finding 3, which only widened the THREE profiles_*_http.c copies
// now unified as profiles_http_json_escape() in profiles_http_internal.h,
// a distinct name chosen specifically so it would not collide with this
// dashboard-wide one). dashboard_json.c is not linked into this executable
// (see the file banner), so this remains a faithful minimal stand-in for
// the two characters that actually matter to these responses.
void json_escape(const char *src, char *out, size_t out_cap)
{
    size_t o = 0;
    for (const char *c = src ? src : ""; *c && o + 2 < out_cap; c++) {
        if (*c == '"' || *c == '\\') {
            out[o++] = '\\';
        }
        out[o++] = *c;
    }
    out[o < out_cap ? o : out_cap - 1] = '\0';
}

// asm("_binary_...") is a GCC/binutils extension with no MSVC equivalent --
// #define it away, same convention test_profiles_http.c/test_zones_http.c
// use for the identical embedded-page-blob externs.
#define asm(x)

// WP9: profiles_live_http_start() registers the witness route through this seam; its own tests are test_profiles_live_witness_http.c.
#include "../drivers/http/profiles_live_witness_http.h"
static int g_witness_register_calls = 0;
esp_err_t profiles_live_witness_http_register(httpd_handle_t server)
{
    (void)server;
    g_witness_register_calls++;
    return ESP_OK;
}

// Pull in the real modules under test: live_profile.c AFTER the fakes above
// (same convention test_live_profile.c uses for its own real-storage
// backend), then profiles_live_http.c which #includes live_profile.h only
// (declarations) and needs live_profile.c's real bodies linked in.
#include "../drivers/persist/live_profile.c"
#include "stubs/flash_hop_host_stub.h"
#include "../drivers/http/profiles_live_http.c"

#undef asm

// ---------------------------------------------------------------------------
// test helpers

static httpd_req_t make_req(const char *body)
{
    stub_reset_http();
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    if (body) {
        req.content_len = (long long)strlen(body);
        stub_set_body(body);
    }
    return req;
}

static void reset_fakes(void)
{
    flash_hop_stub_reset();
    memset(&g_fake_live_status, 0, sizeof(g_fake_live_status));
    memset(&g_fake_profiles_state, 0, sizeof(g_fake_profiles_state));
    memset(g_fake_slots, 0, sizeof(g_fake_slots));
    g_fake_profiles_http_get_fail = false;
    g_fake_running_valid = false;
    g_fake_profiles_http_save_fail = false;
    g_fake_profiles_http_save_unpersisted = false;
    g_fake_profiles_http_save_unreadable = false;
    g_fake_save_hook = NULL;
    g_fake_parse_ok = true;
    g_fake_parse_partial = false;
    g_fake_parse_saw_zero_trims = false;
    s_stub_heap_caps_malloc_poison = false;
    memset(g_fake_trim_zone_monitor, 0, sizeof(g_fake_trim_zone_monitor));
    g_fake_builtin_on = false;
    g_fake_no_server = false;
    s_stub_query = NULL;
    char discard_err[64];
    live_profile_clear(discard_err, sizeof(discard_err));
}

// ---------------------------------------------------------------------------

static void test_get_status_inactive(void)
{
    TEST_SECTION("GET /api/profile/live -- inactive, no pending");
    reset_fakes();
    httpd_req_t req = make_req(NULL);
    esp_err_t err = api_profile_live_get_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"active\":false") != NULL, "reports active:false");
}

static void test_get_status_active_with_refusal(void)
{
    TEST_SECTION("GET /api/profile/live -- active, has_refusal");
    reset_fakes();
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = 2;
    g_fake_live_status.segment_index = 1;
    g_fake_live_status.has_refusal = true;
    g_fake_live_status.refusal_generation = 5;
    g_fake_live_status.refusal_result = 1;
    strncpy(g_fake_live_status.refusal_err_msg, "window violation", sizeof(g_fake_live_status.refusal_err_msg) - 1);

    httpd_req_t req = make_req(NULL);
    esp_err_t err = api_profile_live_get_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"active\":true") != NULL, "reports active:true");
    TEST_CHECK(strstr(s_resp_body, "\"origin_id\":2") != NULL, "reports origin_id");
    TEST_CHECK(strstr(s_resp_body, "window violation") != NULL, "reports last_refusal message");
}

static void test_fork_refused_when_inactive(void)
{
    TEST_SECTION("POST /api/profile/live/fork -- 409 when nothing running");
    reset_fakes();
    httpd_req_t req = make_req(NULL);
    esp_err_t err = api_profile_live_fork_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK (sendstr success)");
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "status is 409");
}

static void test_fork_success(void)
{
    TEST_SECTION("POST /api/profile/live/fork -- success, idempotent");
    reset_fakes();
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = 0;
    profiles_slot_set(0);
    strncpy(g_fake_slots[0].name, "origin", sizeof(g_fake_slots[0].name) - 1);

    httpd_req_t req = make_req(NULL);
    esp_err_t err = api_profile_live_fork_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "first fork ok");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "reports ok:true");

    httpd_req_t req2 = make_req(NULL);
    esp_err_t err2 = api_profile_live_fork_post_handler(&req2);
    TEST_CHECK(err2 == ESP_OK, "second fork ok (idempotent)");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "idempotent fork still reports ok:true");
}

static void test_accept_requires_active_and_forked(void)
{
    TEST_SECTION("POST /api/profile/live -- 409 when no active firing");
    reset_fakes();
    httpd_req_t req = make_req("body=ok");
    esp_err_t err = api_profile_live_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "409 with nothing running");

    TEST_SECTION("POST /api/profile/live -- 409 when not forked yet");
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = 0;
    httpd_req_t req2 = make_req("body=ok");
    esp_err_t err2 = api_profile_live_post_handler(&req2);
    TEST_CHECK(err2 == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "409 without a fork");
}

static void fork_for_tests(uint8_t origin_id)
{
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = origin_id;
    g_fake_live_status.segment_index = 0;
    profiles_slot_set(origin_id);
    strncpy(g_fake_slots[origin_id].name, "origin", sizeof(g_fake_slots[origin_id].name) - 1);
    if (origin_id < PROFILES_MAX_COUNT) {
        /* live_http_name_at() (collision checks, fork's origin_name) reads s_profiles, not g_fake_slots. */
        strncpy(g_fake_profiles_state.profiles[origin_id].name, "origin",
                sizeof(g_fake_profiles_state.profiles[origin_id].name) - 1);
    }
    httpd_req_t freq = make_req(NULL);
    esp_err_t ferr = api_profile_live_fork_post_handler(&freq);
    TEST_CHECK(ferr == ESP_OK, "fork_for_tests: fork ok");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "fork_for_tests: fork reports ok");
}

static void test_accept_bad_parse_400(void)
{
    TEST_SECTION("POST /api/profile/live -- 400 on parse failure");
    reset_fakes();
    fork_for_tests(0);
    g_fake_parse_ok = false;

    httpd_req_t req = make_req("garbage");
    esp_err_t err = api_profile_live_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "400 on bad parse");
}

static void test_accept_bad_bound_400(void)
{
    TEST_SECTION("POST /api/profile/live -- 400 naming segment/value/limit on a bound violation");
    reset_fakes();
    fork_for_tests(0);

    httpd_req_t req = make_req("body=badbound");
    esp_err_t err = api_profile_live_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "400 on bound violation");
    TEST_CHECK(strstr(s_resp_body, "segment 0") != NULL, "err names the segment");
}

static void test_accept_success_200(void)
{
    TEST_SECTION("POST /api/profile/live -- 200 accept, working slot saved");
    reset_fakes();
    fork_for_tests(0);

    httpd_req_t req = make_req("body=ok");
    esp_err_t err = api_profile_live_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "200 with ok:true");

    profile_t working;
    TEST_CHECK(live_profile_load_working(&working), "working slot readable after accept");
    TEST_CHECK(strcmp(working.name, "cand") == 0, "working slot holds the parsed candidate");
}

// WP5a review H1: the live-edit candidate is an unzeroed heap block. With every allocation poisoned (0xA5) the
// handler must zero it before the parser sees it: the edit passes and the stored result carries no trims.
// WP7b: the web route's window reference is the executor's running copy (profile_executor_get_running_profile), not the stored slot.
static void test_wp7b_accept_window_reference_is_running_copy(void)
{
    TEST_SECTION("POST /api/profile/live -- the window reference is the executor's running copy; the stored slot is the fallback");
    reset_fakes();
    fork_for_tests(0);
    /* a run whose zone_mask differs from the (stored-equal) candidate: the window check refuses a mask change */
    g_fake_running = g_fake_slots[0];
    g_fake_running.zone_mask = 0x01;
    g_fake_running_valid = true;
    httpd_req_t req = make_req("body=ok");
    esp_err_t err = api_profile_live_post_handler(&req);
    TEST_CHECK(err == ESP_OK && strcmp(s_resp_status, "409 Conflict") == 0, "a candidate that differs from the RUNNING copy is a window 409");
    g_fake_running_valid = false;
    httpd_req_t req2 = make_req("body=ok");
    err = api_profile_live_post_handler(&req2);
    TEST_CHECK(err == ESP_OK && strstr(s_resp_body, "\"ok\":true") != NULL, "control: with no running copy the stored slot is the reference and the same edit is accepted");
    /* the getter is asked for the origin id and refuses another one (the firing changed under the caller) */
    g_fake_running = g_fake_slots[0];
    g_fake_running.zone_mask = 0x01;
    g_fake_running_valid = true;
    g_fake_live_status.profile_id = 0;
    TEST_CHECK(profile_executor_get_running_profile(&g_fake_running, 0) && !profile_executor_get_running_profile(&g_fake_running, 1), "fake mirrors the id gate");
    g_fake_running_valid = false;
}

static void test_accept_candidate_is_zeroed_before_parse(void)
{
    TEST_SECTION("POST /api/profile/live -- H1: poison-filled candidate heap never reaches the parser or the working slot");
    reset_fakes();
    fork_for_tests(0);
    g_fake_parse_partial = true;
    s_stub_heap_caps_malloc_poison = true;
    httpd_req_t req = make_req("body=ok");
    esp_err_t err = api_profile_live_post_handler(&req);
    s_stub_heap_caps_malloc_poison = false;
    if (strstr(s_resp_body, "\"ok\":true") == NULL) printf("  resp: %s %.120s\n", s_resp_status, s_resp_body);
    TEST_CHECK(err == ESP_OK && strstr(s_resp_body, "\"ok\":true") != NULL, "the edit passes");
    TEST_CHECK(g_fake_parse_saw_zero_trims, "the parser was handed zeroed trims, not 0xA5 poison");
    profile_t working;
    TEST_CHECK(live_profile_load_working(&working), "working slot readable");
    TEST_CHECK(!profile_has_trims(&working) && working.trim_seg == PROFILE_TRIM_SEG_NONE,
              "the saved working copy has zero trims and trim_seg NONE");
}

// WP5a review M2b: the fork source is the origin as the executor ran it -- invalid trims dropped, valid ones kept.
static void test_fork_applies_the_start_drop_rule(void)
{
    TEST_SECTION("POST /api/profile/live/fork -- M2b: origin trims that fail the start rule are not forked");
    reset_fakes();
    profile_t *o = &g_fake_slots[0];
    memset(o, 0, sizeof(*o));
    o->zone_mask = 0x01;
    o->segment_count = 2;
    o->segments[0].target_c = 100.0f;
    o->segments[1].target_c = 900.0f;
    o->zone_trim_c[0] = 5.0f;
    o->trim_seg = 1;
    g_fake_trim_zone_monitor[0] = true;
    fork_for_tests(0);
    profile_t working;
    TEST_CHECK(live_profile_load_working(&working), "working readable");
    TEST_CHECK(!profile_has_trims(&working) && working.trim_seg == PROFILE_TRIM_SEG_NONE,
              "the dropped trims were not forked");

    g_fake_trim_zone_monitor[0] = false;
    char e[96];
    live_profile_clear(e, sizeof(e));
    reset_fakes();
    memset(o, 0, sizeof(*o));
    o->zone_mask = 0x01;
    o->segment_count = 2;
    o->segments[0].target_c = 100.0f;
    o->segments[1].target_c = 900.0f;
    o->zone_trim_c[0] = 5.0f;
    o->trim_seg = 1;
    fork_for_tests(0);
    TEST_CHECK(live_profile_load_working(&working) && working.zone_trim_c[0] == 5.0f && working.trim_seg == 1,
              "valid trims are forked unchanged");
}

static void test_generation_guard(void)
{
    TEST_SECTION("M1 generation -- GET reports it, stale gen on edit/decide is 409, matching gen accepted");
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t greq = make_req(NULL);
    api_profile_live_get_handler(&greq);
    char want[48];
    snprintf(want, sizeof(want), "\"generation\":%u", (unsigned)live_profile_generation());
    TEST_CHECK(strstr(s_resp_body, want) != NULL, "GET carries the current generation");

    char q[32];
    snprintf(q, sizeof(q), "gen=%u", (unsigned)(live_profile_generation() + 1u));
    s_stub_query = q;
    profile_t before;
    TEST_CHECK(live_profile_load_working(&before), "setup: working readable");
    httpd_req_t sreq = make_req("body=ok");
    api_profile_live_post_handler(&sreq);
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "stale gen edit is 409");
    TEST_CHECK(strstr(s_resp_body, "changed elsewhere") != NULL, "409 text names the cause");
    profile_t after;
    TEST_CHECK(live_profile_load_working(&after) && memcmp(&before, &after, sizeof(before)) == 0,
               "stale edit wrote nothing");

    httpd_req_t dreq = make_req("action=discard");
    api_profile_live_decide_post_handler(&dreq);
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "stale gen decide is 409");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "stale decide left the record pending");

    snprintf(q, sizeof(q), "gen=%u", (unsigned)live_profile_generation());
    httpd_req_t ok1 = make_req("body=ok");
    api_profile_live_post_handler(&ok1);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "matching gen edit accepted");
    TEST_CHECK(strstr(s_resp_body, "\"generation\":") != NULL, "edit response returns the new generation");
    snprintf(want, sizeof(want), "\"generation\":%u", (unsigned)live_profile_generation());
    TEST_CHECK(strstr(s_resp_body, want) != NULL, "edit response generation is the one its own save produced");

    snprintf(q, sizeof(q), "gen=zz");
    httpd_req_t bad = make_req("body=ok");
    api_profile_live_post_handler(&bad);
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "malformed gen is refused");

    s_stub_query = NULL; /* absent gen: compatible with old clients */
    httpd_req_t ok2 = make_req("action=discard");
    api_profile_live_decide_post_handler(&ok2);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "absent gen decide accepted (documented compat)");
}

static void test_decide_fenced_during_restore(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- refused (409 sender) while a backup restore is in flight (LOW-3)");
    reset_fakes();
    fork_for_tests(0);
    s_test_restore_in_flight = true;
    s_test_refusals = 0;
    httpd_req_t req = make_req("action=discard");
    TEST_CHECK(api_profile_live_decide_post_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(s_test_refusals == 1, "answered by the mode-gate 409 sender");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "the pending edit was not decided");
    s_test_restore_in_flight = false;
}

static void test_decide_nothing_pending_409(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- 409 when nothing pending");
    reset_fakes();
    httpd_req_t req = make_req("action=discard");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "409 nothing pending");
}

static void test_decide_discard(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- discard clears the pending record");
    reset_fakes();
    fork_for_tests(0);

    httpd_req_t req = make_req("action=discard");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "discard reports ok:true");

    live_edit_record_t rec;
    TEST_CHECK(!live_profile_load_record(&rec) || !rec.pending, "record no longer pending after discard");
}

static void test_decide_save_as_missing_name_400(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- save_as without name is 400");
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t req = make_req("action=save_as");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "400 missing name");
}

static void test_decide_save_as_success(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- save_as into a free slot");
    reset_fakes();
    fork_for_tests(0);

    httpd_req_t req = make_req("action=save_as&name=NewOne");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "save_as ok:true");
    TEST_CHECK(profiles_slot_used(1), "landed in the next free slot (0 is origin)");
}

static void test_decide_save_as_persist_failure_is_500_and_keeps_edit(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- save_as whose storage save fails is 500 and keeps the working copy");
    reset_fakes();
    fork_for_tests(0);
    g_fake_profiles_http_save_unpersisted = true;

    httpd_req_t req = make_req("action=save_as&name=NewOne");
    (void)api_profile_live_decide_post_handler(&req);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "save_as does not report ok:true");
    TEST_CHECK(strstr(s_resp_status, "500") != NULL, "500 on a failed storage save");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "the pending edit is kept");
    /* fwlow16 L1: the RAM-only copy must not stay listed, and a same-name retry must land in the same slot. */
    TEST_CHECK(!profiles_slot_used(1), "the unpersisted RAM slot is dropped (no phantom profile)");
    g_fake_profiles_http_save_unpersisted = false;
    httpd_req_t retry = make_req("action=save_as&name=NewOne");
    (void)api_profile_live_decide_post_handler(&retry);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "same-name retry after the failure succeeds");
    TEST_CHECK(profiles_slot_used(1), "retry landed in the freed slot");
}

/* PROFILESFX10 LOW-1: save_as / overwrite onto a rev-unknown slot is a sticky 409 with the profile remedy, not a
 * retryable 500, and keeps the working copy. */
static void test_decide_store_unreadable_is_409_with_remedy(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- save_as and overwrite refused by an unreadable store answer 409 with the remedy");
    for (int pass = 0; pass < 2; pass++) {
        reset_fakes();
        fork_for_tests(0);
        g_fake_profiles_http_save_unreadable = true;
        httpd_req_t req = make_req(pass == 0 ? "action=save_as&name=NewOne" : "action=overwrite&confirm=1");
        (void)api_profile_live_decide_post_handler(&req);
        TEST_CHECK(strstr(s_resp_status, "409") != NULL, "409, not 500");
        TEST_CHECK(strstr(s_resp_body, "store_unreadable_at_boot") != NULL, "body names store_unreadable_at_boot");
        TEST_CHECK(strstr(s_resp_body, "factory_reset scope=profiles") != NULL, "body gives the profile remedy");
        TEST_CHECK(strstr(s_resp_body, "\"error\":\"retry") == NULL, "not the retryable 500 text");
        TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "not ok:true");
        live_edit_record_t rec;
        TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "the pending edit is kept");
    }
}

/* REVIEW_WEBFX7 MED-1: an LCD Apply landing during the decide's slot save must not be erased by the clear. */
static void mid_decide_lcd_apply(void)
{
    profile_t edited;
    char e[96];
    live_profile_load_working(&edited);
    edited.segments[0].target_c = 888.0f;
    (void)live_profile_save_working_if_gen(&edited, false, 0, NULL, e, sizeof(e));
}

static void check_edit_survived(const char *what)
{
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, what);
    profile_t w;
    TEST_CHECK(live_profile_load_working(&w) && w.segments[0].target_c == 888.0f, "the mid-decide edit is still the working copy");
    TEST_CHECK(strstr(s_resp_status, "409") != NULL, "409 Conflict");
    TEST_CHECK(strstr(s_resp_body, "working copy edited during save, decide again") != NULL, "text names the race");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "not ok:true");
    TEST_CHECK(strstr(s_resp_body, "\"saved\":true") != NULL, "REVIEW_WEBFX8 LOW-2: body carries saved:true");
    TEST_CHECK(strstr(s_resp_body, "\"id\":") != NULL, "REVIEW_WEBFX8 LOW-2: body carries the slot id");
}

static void test_decide_save_as_edit_during_save_keeps_edit(void)
{
    TEST_SECTION("decide save_as -- an edit applied during the save stays pending (409), clear does not erase it");
    reset_fakes();
    fork_for_tests(0);
    g_fake_save_hook = mid_decide_lcd_apply;
    httpd_req_t req = make_req("action=save_as&name=NewOne");
    (void)api_profile_live_decide_post_handler(&req);
    TEST_CHECK(profiles_slot_used(1), "the slot was saved");
    check_edit_survived("the pending record survives (save_as)");
    char err[96] = {0};
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_DISCARD, NULL, false, NULL, err, sizeof(err)) == LIVE_DECIDE_OK,
               "deciding again works");
}

static void test_decide_overwrite_edit_during_save_keeps_edit(void)
{
    TEST_SECTION("decide overwrite -- an edit applied during the save stays pending (409)");
    reset_fakes();
    fork_for_tests(0);
    g_fake_save_hook = mid_decide_lcd_apply;
    httpd_req_t req = make_req("action=overwrite&confirm=1");
    (void)api_profile_live_decide_post_handler(&req);
    check_edit_survived("the pending record survives (overwrite)");
    char err[96] = {0};
    uint8_t id = 0;
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_OVERWRITE, NULL, true, &id, err, sizeof(err)) == LIVE_DECIDE_OK,
               "deciding again works");
}

static void test_decide_clear_failure_after_save_is_reported(void)
{
    TEST_SECTION("decide save_as -- a failing clear after the save is a 500, not silent success");
    reset_fakes();
    fork_for_tests(0);
    fake_kv_set_write_safe_here(false);
    g_flash_hop_stub_fail = true; /* the flash_hop worker is unavailable: live_profile_clear() refuses */
    char err[96] = {0};
    uint8_t id = 0;
    profiles_live_decide_result_t r =
        profiles_live_decide_apply(LIVE_EDIT_DECISION_SAVE_AS, "ClrFail", false, &id, err, sizeof(err));
    fake_kv_set_write_safe_here(true);
    g_flash_hop_stub_fail = false;
    TEST_CHECK(r == LIVE_DECIDE_SERVER_ERROR, "SERVER_ERROR, not OK");
    TEST_CHECK(strstr(err, "clearing the working copy failed") != NULL, "err says the clear failed");

    /* REVIEW_WEBFX8 LOW-2: the HTTP 500 body says the slot WAS saved, as fields. */
    reset_fakes();
    fork_for_tests(0);
    fake_kv_set_write_safe_here(false);
    g_flash_hop_stub_fail = true;
    httpd_req_t req = make_req("action=save_as&name=ClrFail2");
    (void)api_profile_live_decide_post_handler(&req);
    fake_kv_set_write_safe_here(true);
    g_flash_hop_stub_fail = false;
    TEST_CHECK(strstr(s_resp_status, "500") != NULL, "500 Internal Server Error");
    TEST_CHECK(strstr(s_resp_body, "\"saved\":true") != NULL, "500 body carries saved:true");
    TEST_CHECK(strstr(s_resp_body, "\"id\":") != NULL, "500 body carries the slot id");
}

static void test_decide_overwrite_builtin_403(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- overwrite of a builtin origin is 403");
    reset_fakes();
    g_fake_builtin_on = true;
    fork_for_tests(PROFILE_BUILTIN_ID_BASE);

    httpd_req_t req = make_req("action=overwrite&confirm=1");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "403 Forbidden") == 0, "403 on builtin overwrite");
}

static void test_decide_overwrite_missing_confirm_400(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- overwrite without confirm=1 is 400");
    reset_fakes();
    fork_for_tests(0);

    httpd_req_t req = make_req("action=overwrite");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "400 missing confirm");
}

static void test_decide_overwrite_success(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- overwrite with confirm=1 succeeds");
    reset_fakes();
    fork_for_tests(0);

    httpd_req_t req = make_req("action=overwrite&confirm=1");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "overwrite ok:true");
}

static void test_decide_unknown_action_400(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- unknown action is 400");
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t req = make_req("action=bogus");
    esp_err_t err = api_profile_live_decide_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "400 unknown action");
}

/* ---- shared decide core (HTTP and LCD both call it) ---------------------- */

static void test_decide_core_nothing_pending(void)
{
    TEST_SECTION("profiles_live_decide_apply -- NOTHING_PENDING with no record");
    reset_fakes();
    char err[64];
    profiles_live_decide_status_t st;
    profiles_live_decide_status(&st);
    TEST_CHECK(!st.record_pending && !st.pending_decision, "status: nothing pending");
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_DISCARD, NULL, false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_NOTHING_PENDING,
               "discard with no record -> NOTHING_PENDING");
}

static void test_decide_core_status_pending_decision_follows_executor(void)
{
    TEST_SECTION("profiles_live_decide_status -- pending_decision false while running, true after the end");
    reset_fakes();
    fork_for_tests(0);
    profiles_live_decide_status_t st;
    profiles_live_decide_status(&st);
    TEST_CHECK(st.record_pending && !st.pending_decision, "running: record pending but no decision owed yet");
    TEST_CHECK(!st.origin_is_builtin, "user origin is not builtin");
    TEST_CHECK(strcmp(st.origin_name, "origin") == 0, "origin name carried through");
    g_fake_live_status.active = false;
    profiles_live_decide_status(&st);
    TEST_CHECK(st.pending_decision, "firing ended: decision owed");
}

static void test_decide_core_discard_save_overwrite(void)
{
    TEST_SECTION("profiles_live_decide_apply -- discard / save_as / overwrite results");
    char err[96];
    uint8_t id = 0xFF;

    reset_fakes();
    fork_for_tests(0);
    g_fake_live_status.active = false;
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_DISCARD, NULL, false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_OK,
               "discard OK");
    live_edit_record_t rec;
    TEST_CHECK(!live_profile_load_record(&rec) || !rec.pending, "record cleared after discard");

    reset_fakes();
    fork_for_tests(0);
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_SAVE_AS, NULL, false, &id, err, sizeof(err)) ==
                   LIVE_DECIDE_BAD_REQUEST,
               "save_as with no name -> BAD_REQUEST");
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_SAVE_AS, "origin", false, &id, err, sizeof(err)) ==
                   LIVE_DECIDE_BAD_REQUEST,
               "save_as onto an existing user name -> BAD_REQUEST");
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_SAVE_AS, "Fresh", false, &id, err, sizeof(err)) ==
                   LIVE_DECIDE_OK,
               "save_as new name OK");
    TEST_CHECK(id == 1 && profiles_slot_used(1), "landed in first free slot");
    TEST_CHECK(!live_profile_load_record(&rec) || !rec.pending, "record cleared after save_as");

    reset_fakes();
    fork_for_tests(0);
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_OVERWRITE, NULL, false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_BAD_REQUEST,
               "overwrite without confirm -> BAD_REQUEST");
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_OVERWRITE, NULL, true, &id, err, sizeof(err)) ==
                   LIVE_DECIDE_OK,
               "overwrite with confirm OK");
    TEST_CHECK(id == 0, "overwrite targets the origin slot");
}

static void test_decide_core_overwrite_builtin_forbidden_even_with_confirm(void)
{
    TEST_SECTION("profiles_live_decide_apply -- builtin origin: overwrite FORBIDDEN, save_as still allowed");
    reset_fakes();
    g_fake_builtin_on = true;
    fork_for_tests(PROFILE_BUILTIN_ID_BASE);
    char err[96];
    profiles_live_decide_status_t st;
    profiles_live_decide_status(&st);
    TEST_CHECK(st.origin_is_builtin, "status flags builtin origin (LCD disables Overwrite from this)");
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_OVERWRITE, NULL, true, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_FORBIDDEN,
               "overwrite of builtin -> FORBIDDEN even with confirm");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "refusal leaves the record pending");
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_SAVE_AS, "FromBuiltin", false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_OK,
               "save_as of a builtin-origin edit OK");
}

static void test_decide_core_default_name(void)
{
    TEST_SECTION("profiles_live_decide_default_name -- origin-E, then -E2 on collision, clipped to 15");
    reset_fakes();
    fork_for_tests(0);
    profiles_live_decide_status_t st;
    profiles_live_decide_status(&st);
    char name[PROFILE_NAME_MAX_LEN + 1];
    TEST_CHECK(profiles_live_decide_default_name(&st, name, sizeof(name)), "name generated");
    TEST_CHECK(strcmp(name, "origin-E") == 0, "first candidate is <origin>-E");

    profiles_slot_set(2);
    strncpy(g_fake_profiles_state.profiles[2].name, "origin-E", sizeof(g_fake_profiles_state.profiles[2].name) - 1);
    TEST_CHECK(profiles_live_decide_default_name(&st, name, sizeof(name)), "name generated after collision");
    TEST_CHECK(strcmp(name, "origin-E2") == 0, "collision moves to -E2");

    strncpy(st.origin_name, "ABCDEFGHIJKLMNO", sizeof(st.origin_name) - 1);
    TEST_CHECK(profiles_live_decide_default_name(&st, name, sizeof(name)), "long origin handled");
    TEST_CHECK(strlen(name) <= PROFILE_NAME_MAX_LEN && strcmp(name, "ABCDEFGHIJKLM-E") == 0,
               "clipped to 15 chars keeping the suffix");
}

static void test_decide_core_default_name_utf8_boundary(void)
{
    TEST_SECTION("profiles_live_decide_default_name -- clip never splits a UTF-8 sequence");
    reset_fakes();
    profiles_live_decide_status_t st;
    memset(&st, 0, sizeof(st));
    char name[PROFILE_NAME_MAX_LEN + 1];

    /* keep = 13 bytes of base. 12 ASCII + 2-byte e-acute: bytes 12..13, so a
     * 13-byte cut lands between the lead and continuation byte. */
    strcpy(st.origin_name, "ABCDEFGHIJKL\xC3\xA9Z");
    TEST_CHECK(profiles_live_decide_default_name(&st, name, sizeof(name)), "2-byte straddle: name generated");
    TEST_CHECK(strcmp(name, "ABCDEFGHIJKL-E") == 0, "2-byte sequence dropped whole, not split");

    /* 11 ASCII + 3-byte euro sign: bytes 11..13, cut at 13 leaves 2 of 3. */
    strcpy(st.origin_name, "ABCDEFGHIJK\xE2\x82\xACZ");
    TEST_CHECK(profiles_live_decide_default_name(&st, name, sizeof(name)), "3-byte straddle: name generated");
    TEST_CHECK(strcmp(name, "ABCDEFGHIJK-E") == 0, "3-byte sequence dropped whole, not split");

    /* A multibyte char that ends exactly on the cut is kept. */
    strcpy(st.origin_name, "ABCDEFGHIJK\xC3\xA9Z");
    TEST_CHECK(profiles_live_decide_default_name(&st, name, sizeof(name)), "exact-fit: name generated");
    TEST_CHECK(strcmp(name, "ABCDEFGHIJK\xC3\xA9-E") == 0, "complete sequence at the cut is kept");
}

static void test_decide_core_default_name_all_collide(void)
{
    TEST_SECTION("auto-name -- all nine -E..-E9 names taken: clean failure, no overwrite");
    reset_fakes();
    fork_for_tests(0);
    static const char *const taken[9] = {"origin-E",  "origin-E2", "origin-E3", "origin-E4", "origin-E5",
                                         "origin-E6", "origin-E7", "origin-E8", "origin-E9"};
    for (uint8_t i = 0; i < 9; i++) {
        profiles_slot_set((uint8_t)(i + 1));
        strncpy(g_fake_profiles_state.profiles[i + 1].name, taken[i],
                sizeof(g_fake_profiles_state.profiles[i + 1].name) - 1);
    }
    profiles_live_decide_status_t st;
    profiles_live_decide_status(&st);
    char name[PROFILE_NAME_MAX_LEN + 1] = "untouched";
    TEST_CHECK(!profiles_live_decide_default_name(&st, name, sizeof(name)), "no free auto-name -> false");

    /* The LCD falls back to "save on the web"; forcing a colliding name through
     * apply must be refused, never silently replace the existing profile. */
    char err[96];
    uint8_t id = 0xFF;
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_SAVE_AS, "origin-E", false, &id, err, sizeof(err)) ==
                   LIVE_DECIDE_BAD_REQUEST,
               "save_as onto a taken auto-name -> BAD_REQUEST");
    TEST_CHECK(err[0] != '\0', "refusal carries a reason");
    TEST_CHECK(id == 0xFF, "no slot id reported");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "record still pending after the refusal");
}

static void test_decide_discard_clear_failure_500(void)
{
    TEST_SECTION("discard -- live_profile_clear failure is a 500, record stays pending");
    reset_fakes();
    fork_for_tests(0);
    fake_kv_set_write_safe_here(false);
    g_flash_hop_stub_fail = true; /* the flash_hop worker is unavailable: live_profile_clear() refuses */
    char err[96];
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_DISCARD, NULL, false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_SERVER_ERROR,
               "core: discard with a failing clear -> SERVER_ERROR");
    TEST_CHECK(err[0] != '\0', "core: reason reported");

    httpd_req_t req = make_req("action=discard");
    esp_err_t e = api_profile_live_decide_post_handler(&req);
    fake_kv_set_write_safe_here(true);
    g_flash_hop_stub_fail = false;
    TEST_CHECK(e == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "500 Internal Server Error") == 0, "HTTP 500, not a false ok:true");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "body does not claim success");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "record still pending");
}

static void test_decide_lock_timeout_is_server_error(void)
{
    TEST_SECTION("decide lock -- timeout refuses with SERVER_ERROR and touches nothing");
    reset_fakes();
    fork_for_tests(0);
    decide_lock_init();
    TEST_CHECK(s_decide_lock != NULL, "lock created");

    g_test_stub_semaphore_take_default = pdTRUE;
    g_test_stub_lock_depth = 0;
    char err[96];
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_DISCARD, NULL, false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_OK,
               "lock acquired -> discard proceeds");
    TEST_CHECK(g_test_stub_lock_depth == 0, "lock released after the apply");

    fork_for_tests(0);
    g_test_stub_semaphore_take_default = pdFALSE; /* simulate another decision holding the lock */
    g_test_stub_lock_depth = 0;
    TEST_CHECK(profiles_live_decide_apply(LIVE_EDIT_DECISION_DISCARD, NULL, false, NULL, err, sizeof(err)) ==
                   LIVE_DECIDE_SERVER_ERROR,
               "lock timeout -> SERVER_ERROR");
    TEST_CHECK(strstr(err, "in progress") != NULL, "reason names the cause");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending, "record untouched on timeout");
    g_test_stub_semaphore_take_default = pdTRUE;
}

/* ---- landing-pass review-fix regression tests --------------------------- */

// working_id must be -1 until a fork has actually happened. Before this fix
// the handler reported LIVE_EDIT_WORKING_SLOT_ID unconditionally whenever a
// firing was active, so live_profile_page.html could never tell "running,
// nothing forked" from "a working copy exists": its Fork button never
// appeared and it immediately tried to load a working copy that was not
// there.
static void test_get_status_working_id_minus_one_until_forked(void)
{
    TEST_SECTION("GET /api/profile/live -- working_id is -1 until a fork exists");
    reset_fakes();
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = 0;
    profiles_slot_set(0);

    httpd_req_t req = make_req(NULL);
    TEST_CHECK(api_profile_live_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"working_id\":-1") != NULL, "no fork yet -> working_id:-1");

    fork_for_tests(0);
    httpd_req_t req2 = make_req(NULL);
    TEST_CHECK(api_profile_live_get_handler(&req2) == ESP_OK, "handler returns ESP_OK after fork");
    char expect[32];
    snprintf(expect, sizeof(expect), "\"working_id\":%d", (int)LIVE_EDIT_WORKING_SLOT_ID);
    TEST_CHECK(strstr(s_resp_body, expect) != NULL, "after fork -> working_id is the working slot id");
}

// last_refusal is an object or null -- never a bare boolean. The inactive
// branch used to emit `"last_refusal":false`, which the page rendered into
// its red banner as the literal word "false".
static void test_get_status_last_refusal_is_null_not_false(void)
{
    TEST_SECTION("GET /api/profile/live -- last_refusal is null, never a boolean");
    reset_fakes();
    httpd_req_t req = make_req(NULL);
    TEST_CHECK(api_profile_live_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"last_refusal\":null") != NULL, "inactive, no refusal -> null");
    TEST_CHECK(strstr(s_resp_body, "\"last_refusal\":false") == NULL, "never the boolean false");
    TEST_CHECK(strstr(s_resp_body, "\"last_refusal\":true") == NULL, "never the boolean true");
}

// ?content=1 serves the working copy's body. The page needs this because the
// working slot deliberately lives OUTSIDE profiles_http.c's slot array (so it
// can never appear in the catalogue or in favorites), which means
// GET /api/profile?id=<working_id> can only ever 404 on it.
static void test_get_content_requires_a_working_copy(void)
{
    TEST_SECTION("GET /api/profile/live?content=1 -- 409 before any fork");
    reset_fakes();
    s_stub_query = "content=1";
    httpd_req_t req = make_req(NULL);
    TEST_CHECK(api_profile_live_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "409 with no working copy");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":false") != NULL, "refusal body is JSON, not bare text");
}

static void test_get_content_serves_the_working_copy(void)
{
    TEST_SECTION("GET /api/profile/live?content=1 -- serves the working copy body");
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t areq = make_req("body=ok");
    TEST_CHECK(api_profile_live_post_handler(&areq) == ESP_OK, "accept an edit first");

    s_stub_query = "content=1";
    httpd_req_t req = make_req(NULL);
    TEST_CHECK(api_profile_live_get_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_resp_body, "\"name\":\"cand\"") != NULL, "body carries the working copy's name");
    TEST_CHECK(strstr(s_resp_body, "\"segments\":[") != NULL, "body carries a segments array");
    TEST_CHECK(strstr(s_resp_body, "\"seg_kind\":0") != NULL, "segment objects carry seg_kind");
    TEST_CHECK(strstr(s_resp_body, "\"target_c\":100.00") != NULL, "segment objects carry target_c");
    char expect[40];
    snprintf(expect, sizeof(expect), "\"id\":%u", (unsigned)LIVE_EDIT_WORKING_SLOT_ID);
    TEST_CHECK(strstr(s_resp_body, expect) != NULL, "body reports the working slot id");
}

// WP5b: the live POST hands the parser the CURRENT working copy as carry, keeps its trims, and the content GET emits
// them as the zone_trim_c array (deg C) + trim_seg.
static void test_wp5b_live_post_carries_trims_and_content_emits_them(void)
{
    TEST_SECTION("POST /api/profile/live -- carries the working copy's trims; GET content emits zone_trim_c + trim_seg");
    reset_fakes();
    fork_for_tests(0);
    profile_t w;
    TEST_CHECK(live_profile_load_working(&w), "setup: working copy readable");
    w.segment_count = 1;
    w.segments[0].target_c = 100.0f;
    w.zone_trim_c[0] = -24.5f;
    w.zone_trim_c[1] = 6.5f;
    w.zone_trim_c[2] = 0.0f;
    w.trim_seg = 0;
    char serr[96] = "";
    TEST_CHECK(live_profile_save_working(&w, serr, sizeof(serr)), "setup: working copy with trims saved");
    g_fake_slots[0].segment_count = 1;

    g_fake_parse_got_carry = false;
    memset(&g_fake_parse_carry_copy, 0, sizeof(g_fake_parse_carry_copy));
    httpd_req_t req = make_req("body=ok");
    TEST_CHECK(api_profile_live_post_handler(&req) == ESP_OK && strstr(s_resp_body, "\"ok\":true") != NULL,
               "a POST without trim fields is accepted");
    TEST_CHECK(g_fake_parse_got_carry && g_fake_parse_carry_copy.zone_trim_c[0] == -24.5f &&
                   g_fake_parse_carry_copy.zone_trim_c[1] == 6.5f && g_fake_parse_carry_copy.trim_seg == 0,
               "the parser was handed the working copy (with its trims) as carry");
    TEST_CHECK(strstr(s_resp_body, "trims_cleared") == NULL, "no trims_cleared when nothing moved");

    s_stub_query = "content=1";
    httpd_req_t greq = make_req(NULL);
    TEST_CHECK(api_profile_live_get_handler(&greq) == ESP_OK, "content GET ok");
    TEST_CHECK(strstr(s_resp_body, "\"zone_trim_c\":[-24.5,6.5,0],\"trim_seg\":0}") != NULL,
               "content carries the zone_trim_c array (deg C) and trim_seg after the carried save");
    s_stub_query = NULL;

    httpd_req_t creq = make_req("body=ok&clear_trims=1");
    TEST_CHECK(api_profile_live_post_handler(&creq) == ESP_OK, "clear_trims POST ok");
    TEST_CHECK(live_profile_load_working(&w) && !profile_has_trims(&w) && w.trim_seg == PROFILE_TRIM_SEG_NONE,
               "clear_trims=1 zeroes the working copy's trims");
}

// M2 (review 2026-12-28): the live page posts no rule fields and the parser starts a candidate with zero rules, so a live edit used to
// drop every on/off rule of the working copy. An edit that posts no rule fields keeps all of them; a client that posts rule fields owns the list.
static void test_live_post_without_rule_fields_keeps_the_rules(void)
{
    TEST_SECTION("POST /api/profile/live -- an edit with no rule fields keeps every on/off rule of the working copy; posted rules win");
    reset_fakes();
    fork_for_tests(0);
    profile_t w;
    TEST_CHECK(live_profile_load_working(&w), "setup: working copy readable");
    w.segment_count = 1;
    w.segments[0].target_c = 100.0f;
    w.on_off_rule_count = 2;
    for (uint8_t i = 0; i < 2; i++) {
        w.on_off_rules[i].segment_index = 0;
        w.on_off_rules[i].zone_index = (uint8_t)(10 + i);
        w.on_off_rules[i].enable = 1;
        w.on_off_rules[i].phase_mask = 3;
        w.on_off_rules[i].direction_mask = 7;
        w.on_off_rules[i].time_stop_s = (uint16_t)(100 + i);
    }
    char serr[96] = "";
    TEST_CHECK(live_profile_save_working(&w, serr, sizeof(serr)), "setup: working copy with two rules saved");
    g_fake_slots[0] = w;

    httpd_req_t req = make_req("body=ok&seg0_target=100");
    TEST_CHECK(api_profile_live_post_handler(&req) == ESP_OK && strstr(s_resp_body, "\"ok\":true") != NULL, "an edit without rule fields is accepted");
    profile_t after;
    TEST_CHECK(live_profile_load_working(&after) && after.on_off_rule_count == 2, "both rules are still in the working copy");
    TEST_CHECK(after.on_off_rules[1].zone_index == 11 && after.on_off_rules[1].time_stop_s == 101 && after.on_off_rules[0].phase_mask == 3,
               "and they are unchanged field by field");

    /* steps added (the working copy has 2 steps, the edit posts 1): a kept rule would belong to another step */
    w.segment_count = 2;
    w.segments[1] = w.segments[0];
    TEST_CHECK(live_profile_save_working(&w, serr, sizeof(serr)), "setup: working copy with two steps and two rules");
    httpd_req_t req1 = make_req("body=ok&seg0_target=100");
    TEST_CHECK(api_profile_live_post_handler(&req1) == ESP_OK && strstr(s_resp_body, "on/off rules that belong to its steps") != NULL, "another number of steps: refused in plain words");
    TEST_CHECK(live_profile_load_working(&after) && after.segment_count == 2 && after.on_off_rule_count == 2, "and nothing is written");
    w.segment_count = 1;
    memset(&w.segments[1], 0, sizeof(w.segments[1]));
    TEST_CHECK(live_profile_save_working(&w, serr, sizeof(serr)), "setup: back to one step");

    httpd_req_t req2 = make_req("body=ok&rule0_zone=10&rule0_segment=0");
    TEST_CHECK(api_profile_live_post_handler(&req2) == ESP_OK, "an edit that posts a rule list is handled");
    TEST_CHECK(strstr(s_resp_body, "cannot change") != NULL && live_profile_load_working(&after) && after.on_off_rule_count == 2,
               "a posted (here: empty) rule list is not overridden by the carry: the window refuses dropping the rule of the running step, the working copy is unchanged");
}

// The edit-window rule's polarity, pinned at the handler. live_edit_check_
// window() returns TRUE on a REFUSAL, so `if (check_window(...)) 409` is the
// correct reading -- an inverted handler would 409 every legal edit and wave
// every illegal one through. Here the running profile has two segments and
// the executor is on index 1, while the candidate has only one segment: the
// running segment itself would be deleted out from under the run.
static void test_accept_window_violation_409(void)
{
    TEST_SECTION("POST /api/profile/live -- 409 on an edit-window violation");
    reset_fakes();
    fork_for_tests(0);
    g_fake_slots[0].segment_count = 2;
    g_fake_live_status.segment_index = 1;

    httpd_req_t req = make_req("body=ok");
    TEST_CHECK(api_profile_live_post_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "409 Conflict") == 0, "409 on a window violation");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":false") != NULL, "refusal body is JSON");
}

// ...and the same handler must NOT refuse a legal edit: same fork, executor
// on the segment the candidate still has. Without this pair the test above
// would pass just as happily against an always-409 handler.
static void test_accept_inside_the_window_200(void)
{
    TEST_SECTION("POST /api/profile/live -- an in-window edit is accepted");
    reset_fakes();
    fork_for_tests(0);
    g_fake_slots[0].segment_count = 1;
    g_fake_live_status.segment_index = 0;

    httpd_req_t req = make_req("body=ok");
    TEST_CHECK(api_profile_live_post_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "200 OK") == 0, "no refusal status set");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "accepted");
}

// Every refusal on this surface is {"ok":false,"error":...} JSON with the
// right status -- the shape POST /api/profile already uses, and the shape the
// page's `r.json().then(d => d.error)` error path requires. A plain-text body
// made the page report a lost connection instead of the server's own message.
static void test_refusals_are_json_with_an_error_field(void)
{
    TEST_SECTION("refusals carry {\"ok\":false,\"error\":...} JSON");
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t req = make_req("body=badbound");
    TEST_CHECK(api_profile_live_post_handler(&req) == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "400 on a bound violation");
    TEST_CHECK(strstr(s_resp_body, "\"ok\":false") != NULL, "body has ok:false");
    TEST_CHECK(strstr(s_resp_body, "\"error\":\"segment 0") != NULL,
               "body has an error field naming the segment");
}

static void test_registration_registers_all_five_routes(void)
{
    TEST_SECTION("profiles_live_http_start() registers all five routes");
    reset_fakes();
    g_fake_register_count = 0;
    esp_err_t err = profiles_live_http_start();
    TEST_CHECK(err == ESP_OK, "start() returns ESP_OK");
    TEST_CHECK(g_fake_register_count == 5, "exactly five routes registered");
}

static void test_registration_no_server(void)
{
    TEST_SECTION("profiles_live_http_start() fails cleanly with no server");
    reset_fakes();
    g_fake_no_server = true;
    esp_err_t err = profiles_live_http_start();
    TEST_CHECK(err != ESP_OK, "start() fails without a server");
    g_fake_no_server = false;
}

#ifdef _WIN32
#include <direct.h>
#define CFGM_MKDIR(p) _mkdir(p)
#define CFGM_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define CFGM_MKDIR(p) mkdir((p), 0755)
#define CFGM_RMDIR(p) rmdir(p)
#endif
#include "cfg_fs.h"

/* flash_worker_wait.c (linked for pref_cfg_fs) asks whether the flash worker
 * started; on the host there is no worker, so answer yes at once. */
bool uart_bridge_ext_flash_worker_started(void)
{
    return true;
}

/* The live-edit record and working profile are cfg-only (owner decision
 * 2026-10-07): the fork/save paths need a mounted cfg scratch directory. */
static void mount_fresh_cfg_scratch(void)
{
    static const char *const scratch = "cfg_fs_test_profiles_live_http";
    static const char *const files[] = {"prof_live_rec.bin", "prof_live_work.bin"};
    cfg_fs_deinit();
    for (size_t i = 0; i < 2; i++) {
        char path[600];
        snprintf(path, sizeof(path), "%s/.tmp/%s", scratch, files[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", scratch, files[i]);
        remove(path);
    }
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/.tmp", scratch);
    CFGM_RMDIR(tmp);
    CFGM_RMDIR(scratch);
    CFGM_MKDIR(scratch);
    (void)cfg_fs_init(scratch, NULL);
}

// ---------------------------------------------------------------------------
// HTTP body fuzz part 3: hostile bodies on the live-edit accept/decide routes.
// A refused request must leave the pending record and the working slot as they
// were and must not create or overwrite any saved profile.
// ---------------------------------------------------------------------------
static bool fuzz_live_still_pending(void)
{
    live_edit_record_t rec;
    return live_profile_load_record(&rec) && rec.pending;
}

static httpd_req_t fuzz_req(const char *body, long long content_len, size_t fail_after, int fail_ret)
{
    stub_reset_http();
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = content_len;
    stub_set_body(body);
    s_stub_fail_after = fail_after;
    s_stub_fail_ret = fail_ret;
    return req;
}

static void test_fuzz_live_decide_hostile_bodies(void)
{
    TEST_SECTION("POST /api/profile/live/decide -- hostile bodies decide nothing");
    const char *good = "action=overwrite&confirm=1";
    size_t glen = strlen(good);

    // recv error / EOF at every offset while Content-Length promises the whole body.
    for (size_t at = 0; at < glen; at++) {
        for (int ret = -1; ret <= 0; ret++) {
            reset_fakes();
            fork_for_tests(0);
            httpd_req_t req = fuzz_req(good, (long long)glen, at, ret);
            (void)api_profile_live_decide_post_handler(&req);
            TEST_CHECK(fuzz_live_still_pending(), "recv failure mid-body leaves the record pending");
            TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "recv failure mid-body reports no success");
        }
    }

    // Content-Length extremes.
    long long lens[] = { 0, -1, 192, 193, 100LL * 1024 * 1024, 0x7fffffffffffffffLL };
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        reset_fakes();
        fork_for_tests(0);
        httpd_req_t req = fuzz_req(good, lens[i], (size_t)-1, 0);
        (void)api_profile_live_decide_post_handler(&req);
        TEST_CHECK(fuzz_live_still_pending(), "bad Content-Length leaves the record pending");
        TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "bad Content-Length refused 400");
    }
    {
        reset_fakes();
        fork_for_tests(0);
        httpd_req_t req = fuzz_req(good, (long long)glen + 30, (size_t)-1, 0);
        (void)api_profile_live_decide_post_handler(&req);
        TEST_CHECK(fuzz_live_still_pending(), "Content-Length longer than the body leaves the record pending");
    }

    // 8 KB value and an over-long name.
    static char big[9000];
    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t breq = fuzz_req(big, (long long)strlen(big), (size_t)-1, 0);
    (void)api_profile_live_decide_post_handler(&breq);
    TEST_CHECK(fuzz_live_still_pending() && strcmp(s_resp_status, "400 Bad Request") == 0, "8 KB body refused 400");

    struct {
        const char *body;
        const char *why;
    } bad[] = {
        { "action=overwrite&confirm=1x", "confirm with trailing junk" },
        { "action=overwrite&confirm=%2B1", "confirm plus sign" },
        { "action=overwrite&confirm=+1", "confirm leading space" },
        { "action=overwrite&confirm=01", "confirm leading zero" },
        { "action=overwrite&confirm=", "confirm empty" },
        { "action=overwrite&confirm=1000", "confirm overflows its buffer" },
        { "action=overwrite&confirm=%00", "confirm NUL" },
        { "action=overwrite&confirm=0&confirm=1", "duplicate confirm, 0 first" },
        { "action=overwrite", "no confirm" },
        { "action=Overwrite&confirm=1", "action case" },
        { "action=overwrite%00x&confirm=1", "NUL escape in action" },
        { "action=overwrit%65&confirm=1x", "escape in action plus bad confirm" },
        { "action=overwrite%&confirm=1", "dangling percent in action" },
        { "action=bogus&action=overwrite&confirm=1", "duplicate action, bogus first" },
        { "xaction=overwrite&confirm=1", "key prefix collision" },
        { "action=", "empty action" },
        { "", "empty body (zero length)" },
        { "action=save_as", "save_as with no name" },
        { "action=save_as&name=", "save_as empty name" },
        { "action=save_as&name=a%0Ab", "save_as name with newline" },
        { "action=save_as&name=a%00b", "save_as name with NUL" },
        { "action=save_as&name=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "save_as over-long name" },
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        reset_fakes();
        fork_for_tests(0);
        httpd_req_t req = fuzz_req(bad[i].body, (long long)strlen(bad[i].body), (size_t)-1, 0);
        (void)api_profile_live_decide_post_handler(&req);
        char msg[160];
        snprintf(msg, sizeof(msg), "refused, nothing decided: %s", bad[i].why);
        TEST_CHECK(fuzz_live_still_pending() && !profiles_slot_used(1) && strcmp(s_resp_status, "400 Bad Request") == 0,
                   msg);
    }

    // Control: the same route does decide with a clean body.
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t req = fuzz_req(good, (long long)glen, (size_t)-1, 0);
    (void)api_profile_live_decide_post_handler(&req);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL && !fuzz_live_still_pending(),
               "control: a clean overwrite body decides and clears the record");
}

static void test_fuzz_live_accept_hostile_bodies(void)
{
    TEST_SECTION("POST /api/profile/live -- hostile transport leaves the working slot untouched");
    const char *good = "body=ok";
    size_t glen = strlen(good);
    profile_t before, after;

    for (size_t at = 0; at < glen; at++) {
        for (int ret = -1; ret <= 0; ret++) {
            reset_fakes();
            fork_for_tests(0);
            TEST_CHECK(live_profile_load_working(&before), "setup: working slot readable");
            httpd_req_t req = fuzz_req(good, (long long)glen, at, ret);
            (void)api_profile_live_post_handler(&req);
            TEST_CHECK(live_profile_load_working(&after) && memcmp(&before, &after, sizeof(before)) == 0,
                       "recv failure mid-body leaves the working slot unchanged");
            TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "recv failure reports no success");
        }
    }

    long long lens[] = { 0, -1, 100LL * 1024 * 1024, 0x7fffffffffffffffLL };
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        reset_fakes();
        fork_for_tests(0);
        TEST_CHECK(live_profile_load_working(&before), "setup: working slot readable");
        httpd_req_t req = fuzz_req(good, lens[i], (size_t)-1, 0);
        (void)api_profile_live_post_handler(&req);
        TEST_CHECK(strcmp(s_resp_status, "400 Bad Request") == 0, "bad Content-Length refused 400");
        TEST_CHECK(live_profile_load_working(&after) && memcmp(&before, &after, sizeof(before)) == 0,
                   "bad Content-Length leaves the working slot unchanged");
    }

    // Content-Length longer than what arrives: recv hits EOF, nothing saved.
    reset_fakes();
    fork_for_tests(0);
    TEST_CHECK(live_profile_load_working(&before), "setup: working slot readable");
    httpd_req_t lreq = fuzz_req(good, (long long)glen + 50, (size_t)-1, 0);
    (void)api_profile_live_post_handler(&lreq);
    TEST_CHECK(live_profile_load_working(&after) && memcmp(&before, &after, sizeof(before)) == 0,
               "Content-Length longer than the body leaves the working slot unchanged");

    // Not firing / not forked: the body is never even read.
    reset_fakes();
    httpd_req_t nreq = fuzz_req(good, (long long)glen, (size_t)-1, 0);
    (void)api_profile_live_post_handler(&nreq);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") == NULL, "accept with no fork is refused");

    // Control.
    reset_fakes();
    fork_for_tests(0);
    httpd_req_t creq = fuzz_req(good, (long long)glen, (size_t)-1, 0);
    (void)api_profile_live_post_handler(&creq);
    TEST_CHECK(strstr(s_resp_body, "\"ok\":true") != NULL, "control: a clean body is accepted");
}

int main(void)
{
    // fake_kv.c requires every partition to be explicitly initialized before
    // hal_kv_open() will succeed -- same requirement test_live_profile.c's
    // main() documents. LIVE_PROFILE_NVS_PARTITION's literal is duplicated
    // here since that macro is private to live_profile.c.
    hal_kv_init_partition("profiles_nvs");
    mount_fresh_cfg_scratch();
    // The host stub's xSemaphoreTake() defaults to pdFALSE (timeout); the
    // decide lock (created here exactly as profiles_live_http_start() does)
    // must be takeable for every other test.
    g_test_stub_semaphore_take_default = pdTRUE;
    decide_lock_init();

    test_get_status_inactive();
    test_get_status_active_with_refusal();
    test_fork_refused_when_inactive();
    test_fork_success();
    test_accept_requires_active_and_forked();
    test_accept_bad_parse_400();
    test_accept_bad_bound_400();
    test_accept_success_200();
    test_wp7b_accept_window_reference_is_running_copy();
    test_accept_candidate_is_zeroed_before_parse();
    test_fork_applies_the_start_drop_rule();
    test_generation_guard();
    test_decide_nothing_pending_409();
    test_decide_fenced_during_restore();
    test_decide_discard();
    test_decide_save_as_missing_name_400();
    test_decide_save_as_persist_failure_is_500_and_keeps_edit();
    test_decide_store_unreadable_is_409_with_remedy();
    test_decide_save_as_success();
    test_decide_save_as_edit_during_save_keeps_edit();
    test_decide_overwrite_edit_during_save_keeps_edit();
    test_decide_clear_failure_after_save_is_reported();
    test_decide_overwrite_builtin_403();
    test_decide_overwrite_missing_confirm_400();
    test_decide_overwrite_success();
    test_decide_unknown_action_400();
    test_decide_core_nothing_pending();
    test_decide_core_status_pending_decision_follows_executor();
    test_decide_core_discard_save_overwrite();
    test_decide_core_overwrite_builtin_forbidden_even_with_confirm();
    test_decide_core_default_name();
    test_decide_core_default_name_utf8_boundary();
    test_decide_core_default_name_all_collide();
    test_decide_discard_clear_failure_500();
    test_decide_lock_timeout_is_server_error();
    test_get_status_working_id_minus_one_until_forked();
    test_get_status_last_refusal_is_null_not_false();
    test_get_content_requires_a_working_copy();
    test_get_content_serves_the_working_copy();
    test_wp5b_live_post_carries_trims_and_content_emits_them();
    test_live_post_without_rule_fields_keeps_the_rules();
    test_accept_window_violation_409();
    test_accept_inside_the_window_200();
    test_refusals_are_json_with_an_error_field();
    test_registration_registers_all_five_routes();
    test_registration_no_server();
    test_fuzz_live_decide_hostile_bodies();
    test_fuzz_live_accept_hostile_bodies();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    return 0;
}
