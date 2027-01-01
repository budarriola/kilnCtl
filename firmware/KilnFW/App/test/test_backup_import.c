// Host tests for App/drivers/http/backup_http.c's import validation pass
// (backup_import_apply()), added 2026-08-21 alongside backup_http.c itself.
//
// backup_import_apply() is `static` with no public seam -- like
// wifi_prov.c's do_ev_got_ip()/do_confirm_static_reachable(), the only way
// to exercise it directly is to #include backup_http.c into this test file
// (see test_wifi_prov.c's header comment for the same convention). Doing so
// pulls in backup_http.c's OTHER handlers too (the page GET, the export GET,
// the import POST wrapper) even though this file only ever calls
// backup_import_apply() -- they still have to COMPILE and LINK, which is
// why this file's stub surface below is wider than what backup_import_apply()
// itself touches.
//
// backup_import_apply()'s only real dependency is a pile of read-only
// getters and validating setters on zones_http.h/profiles_http.h -- pure
// config storage, no I/O -- so, same as test_profile_feasibility.c, those are
// stubbed with plain C functions the tests drive directly, not mocked.
//
// Two things this pulls in that no other host test has needed before today:
//   - backup_http.c's `extern ... asm("_binary_...")` embedded-page symbols
//     (EMBED_TXTFILES is a CMake/GCC convention with no MSVC equivalent) --
//     `asm` is #define'd away to nothing before including backup_http.c, and
//     the two symbols it would otherwise declare are given real (empty)
//     definitions below instead.
//   - ota_http.h's transitive drag-in of kiln_io.h/safety_link.h/MAX31856.h,
//     which name real ESP-IDF I2C/UART driver types no other host test's
//     include chain reaches. App/test/stubs/driver/i2c_master.h,
//     stubs/i2c_owner.h, stubs/uart_owner.h, and stubs/uart_protocol.h are
//     new, minimal (opaque-enough-to-compile, never instantiated) type
//     stand-ins added for exactly this -- see each file's own header comment.
//
// Collision note: test_profile_feasibility.c already defines
// zones_config_get_thermo_count()/zones_config_get_max_ramp()/
// zones_config_get_model() as plain (non-static) C functions linked into
// this same host-test executable -- redefining any of them here would be a
// multiple-definition link error. This file does not call
// zones_config_get_model() (backup_import_apply() never does; only the
// export path, which these tests don't exercise, does), and drives the
// other two through test_stub_zones_set_thermo_count()/
// test_stub_zones_set_max_ramp(), two small hooks added to
// test_profile_feasibility.c for exactly this cross-file sharing.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

// Ahead of backup_http.c's own #includes below, purely for the TYPES these
// stub bodies need (same convention test_wifi_prov.c uses for esp_wifi.h/
// esp_http_server.h).
#include "esp_err.h"
#include "esp_http_server.h"

// asm("_binary_...") is a GCC/binutils extension (EMBED_TXTFILES,
// CMakeLists.txt) with no MSVC equivalent -- #define it away to nothing so
// `extern const uint8_t X[] asm("...");` parses as plain
// `extern const uint8_t X[];`. Real (empty) definitions follow.
#define asm(x)

// Defined in test_profile_feasibility.c -- see this file's header comment
// for why the shared zones_config_get_thermo_count()/get_max_ramp() state
// is driven through these two hooks instead of being redefined here.
void test_stub_zones_set_thermo_count(uint8_t n);
void test_stub_zones_set_max_ramp(uint8_t zone_index, bool answers, float c_per_hr);
void test_stub_zones_set_model(uint8_t zone_index, float k_dc, float tau_s, float dead_time_s);

// Defined in test_kiln_cfg_store.c -- see its own doc comment; flips one
// byte of the shared zones_config_export_blob() stub content.
void test_stub_kiln_cfg_export_content_toggle_byte0(void);
void test_stub_kiln_cfg_export_content_ensure_zone(void);
void test_stub_kiln_cfg_export_content_clear_zones(void);
void test_stub_kiln_cfg_export_content_set_zone_mask(uint8_t z, uint8_t mask);
void test_stub_kiln_cfg_export_content_set_tuning_seq(uint8_t z, uint32_t seq);
void test_stub_kiln_cfg_export_content_reset(void);

// Defined in test_safety_cfg_store.c -- flags the live safety_cfg_store cache as
// fetched without touching its contents. kiln_cfg_store only captures the Pico
// half of a slot from a fetched cache, and these tests expect populated slots.
void test_safety_cfg_store_mark_fetched_for_kiln_cfg_store_test(void);

// relay_authority.h -- backup_import.c's system_mode_gate wiring
// (docs/SYSTEM_MODE_GATE.md, gate-slices-2/4/5, 2026-09-25). Defaults
// idle so every pre-existing test in this file keeps exercising exactly the
// scenario it did before; test_backup_import_refused_by_system_mode_gate()
// below is the one test that sets this to prove the refusal is wired.
static bool s_test_profile_running_for_mode_gate = false;
static bool s_test_autotune_running_for_mode_gate = false;
// Reviewer addition (A4 follow-up A): sample the restore-in-flight flag at
// the moment the job-side re-check reads the heat claim, so a test can prove
// the flag is actually SET there (store-then-read pairing), not merely clear
// before and after.
bool backup_import_restore_in_flight(void);
/* backup_import.c dismisses the stored all-zones autotune result after a committed restore (engine not linked here) */
bool autotune_engine_az_dismiss(void) { return false; }
static bool s_test_restore_flag_seen_set_at_heat_read = false;
// relay_authority.h's factory reset in flight mark (HTTP audit L37 follow-up, MED-2): the guarded
// persistence setters linked into this executable (aux_outputs_cfg_set(), ramp_assist_cfg, display_power,
// update_settings, setup_wizard_progress, iter_tune_store, zones_config_set_coupling_cell()) refuse
// while it is set. Defaults clear; test_aux_outputs_store.c's refusal test sets it.
bool g_test_reset_in_flight = false;
bool relay_authority_reset_in_flight(void) { return g_test_reset_in_flight; }
bool g_test_reset_refuses_writer = false;
bool relay_authority_reset_refuses_writer(void) { return g_test_reset_refuses_writer; }
/* CFGOWN: the zones batch owner as a depth counter; the real one is exercised in test_backup_real_stores.c. */
int g_test_batch_depth = 0, g_test_batch_begins = 0;
bool g_test_batch_begin_ok = true;
bool zones_config_batch_begin(void)
{
    if (!g_test_batch_begin_ok) return false;
    g_test_batch_begins++;
    g_test_batch_depth++;
    return true;
}
void zones_config_batch_end(void) { g_test_batch_depth--; }
void relay_authority_heat_run_active(bool *profile_running_out, bool *autotune_running_out)
{
    if (backup_import_restore_in_flight()) s_test_restore_flag_seen_set_at_heat_read = true;
    if (profile_running_out) *profile_running_out = s_test_profile_running_for_mode_gate;
    if (autotune_running_out) *autotune_running_out = s_test_autotune_running_for_mode_gate;
}

// backup_http.c split into four files 2026-09-04 (ROADMAP.md M15's
// 1500-line item) -- backup_json.c/backup_export.c/backup_import.c/
// backup_http.c, see backup_http_internal.h for the map. All four are still
// pulled in here, same convention as before the split (backup_import_apply()
// is `static` with no public seam, and the other three still have to
// compile and link even though these tests only ever call it).
#include "profiles_builtin.h"
/* Mutable stand-in for the const catalogue width so a test can outgrow the hidden mask. */
size_t g_test_builtin_count = 28;
#define g_builtin_profile_count g_test_builtin_count
#include "../drivers/persist/backup_json.c"
#include "../drivers/http/backup_export.c"
// The REAL save-time validators (validate_io_segment/validate_on_off_rules and their *_in_state forms), not a
// stub: backup_import.c's pass 1 calls the *_in_state forms, and profiles_http_save() below calls the live forms
// the way production does, so a restore that pass 1 accepted but the commit would refuse fails these tests.
#include "profile_rule_target.h"
#include "profiles_http_internal.h"
#include "../drivers/http/profiles_validate.c"
#include "../drivers/http/backup_import.c"

// backup_import_apply() gained mode/dry_run/ack_delete_count/
// ack_no_safety_processor/plan/partial_write parameters (kiln_configs[]
// restore, 2026-09-19) -- every pre-existing call site in this file predates
// that and only cares about the profiles/zones behaviour, always wants a
// real (non-dry-run) MERGE apply with no pending mirror-deletes to
// acknowledge, and has no reason to inspect the plan or the partial-write
// flag. Rather than hand-edit all of them, this thin wrapper supplies
// KILN_CFG_RESTORE_MERGE/false/-1/true/scratch plan+flag so every old call
// site unchanged in spirit still compiles and behaves exactly as before;
// tests that specifically exercise kiln_configs[]/mode/dry_run/ack-delete
// call backup_import_apply() directly instead.
static kiln_cfg_plan_t s_test_backup_plan;
static bool plan_has_line(const kiln_cfg_plan_t *plan, const char *needle)
{
    for (size_t i = 0; i < plan->count; i++) {
        if (strstr(plan->lines[i], needle) != NULL) {
            return true;
        }
    }
    return false;
}

static bool test_backup_import_apply(const char *body, char *err_msg, size_t err_cap)
{
    memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
    bool partial_write = false;
    return backup_import_apply(body, KILN_CFG_RESTORE_MERGE, false, -1, true, &s_test_backup_plan, &partial_write,
                               err_msg, err_cap);
}
#include "../drivers/http/backup_http.c"
// WP9 (GITHUB_RELEASE_UPDATE_PLAN.md): update_settings_http.c is #included, not linked, so the tests
// below can call its static POST/GET handlers directly (its other two symbols resolve against
// the real http_auth_http.c / the NULL wifi_provision_http_get_server() fake in this executable).
esp_err_t httpd_resp_send_500(httpd_req_t *r); // defined below with the other httpd stubs
void update_fetch_backoff_clear(void) {} /* UPDLOW MED-1: update_fetch.c is not linked here */
#include "../drivers/update/update_settings_http.c"

// LIVE_EDIT_WORKING_SLOT_ID (== PROFILES_MAX_COUNT) -- used by the
// live-edit-slot-id-rejected test below (task 7,
// PROFILE_SLOTS_100.md section 7). Header-only, no persistence
// functions linked in, so this pulls in nothing beyond profiles_types.h,
// already a transitive dependency of every include above.
#include "../drivers/persist/live_profile.h"

#undef asm

// The shared settings_source chain-walk (zones_http.h's
// zones_config_settings_source_import_has_cycle() is backed by this same
// code in zones_http.c) -- included AFTER backup_http.c so the MAX31856.h/
// zones_http.h types it needs are already in scope from that file's own
// #include chain, same convention as everything else in this stub section.
// The stub below calls this directly instead of re-implementing the walk,
// so a break in the SHIPPED algorithm (zones_http.c's real
// zone_settings_source_chain.h use) shows up here too -- see this header's
// own comment for why that gap existed before today.
#include "../drivers/persist/zone_settings_source_chain.h"

// docs/WEB_AUTH_PLAN.md item 12b -- web_auth_store.c (linked for real, see
// build_host_tests.ps1's comment on this executable's $sources entry) so
// test_export_never_contains_credential_markers() below can seed a REAL
// credential and check its actual hash/salt bytes, not merely the absence
// of the kiln_auth/web_auth/lcd_auth/auth_policy identifier strings. fake_kv.h
// gives fake_kv_reset_all()/hal_kv_init_partition() -- this executable
// already links the real fake_kv.c backend for boot_guard.c/kiln_cfg_store.c/
// etc. above. Its psa/crypto.h host stub needs exactly one
// g_stub_psa_import_key_result definition per executable; none of this
// executable's other files define it (ota_http.c/test_web_auth_store.c each
// live in their own separate executables), so it is defined here.
#include "web_auth_store.h"
#include "relay_cycles.h"
#include "update_settings.h"
#include "fake_kv.h"
#include "cfg_fs.h"
#include "pref_cfg_fs.h"
#include "kiln_cfg_store_cfg_fs.h"
#ifdef _WIN32
#include <direct.h>
#define BI_MKDIR(p) _mkdir(p)
#define BI_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define BI_MKDIR(p) mkdir((p), 0755)
#define BI_RMDIR(p) rmdir(p)
#endif
#include "psa/crypto.h"
psa_status_t g_stub_psa_import_key_result = PSA_SUCCESS;

#include "profiles_builtin.h"

// ---- live_profile.c's wire-format dependency, faked -----------------------
// live_profile.c (linked for real, see build_host_tests.ps1) calls
// profile_encode_current_blob()/profile_decode_blob() from its own
// save/load paths -- unreachable from this file's tests (only
// live_edit_name_collides() is ever called), but still referenced inside
// live_profile.c's object file, so the linker needs them to resolve.
// Deliberately trivial fakes, NOT the real wire format -- same convention
// and same guarded profile_decode_result_t shim as test_live_profile.c's
// identical fakes (see that file's header comment); the real format's own
// correctness is test_profiles_http.c's job.
//
// N5 follow-on: backup_import.c (self-included above at line 79) now pulls
// in profiles_http_internal.h directly (for profiles_http_first_free_slot()),
// which already declares the REAL profile_decode_result_t with these same
// three values -- so this shim must not redeclare it in that case, or MSVC
// reports "redefinition" (profiles_http_internal.h has no shim-cooperating
// guard of its own to check instead). Guarding on its own include guard
// macro, PROFILES_HTTP_INTERNAL_H, keeps this shim usable standalone too, in
// case some future edit stops pulling that header in.
#if !defined(PROFILE_DECODE_RESULT_SHIM_DECLARED) && !defined(PROFILES_HTTP_INTERNAL_H)
#define PROFILE_DECODE_RESULT_SHIM_DECLARED
typedef enum {
    PROFILE_DECODE_OK,
    PROFILE_DECODE_CORRUPT,
    PROFILE_DECODE_NEWER,
} profile_decode_result_t;
#endif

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
        if (err_reason) *err_reason = "bad length";
        return PROFILE_DECODE_CORRUPT;
    }
    memcpy(out, blob, sizeof(profile_t));
    return PROFILE_DECODE_OK;
}

// ---- operator-preference fakes (backup gaps 1+2) ---------------------------
// unit_pref/ramp_assist/display_power/time_sync/relay-name accessors are not linked in this
// executable; these keep the same validation contract as the real setters.
#include "unit_pref.h"
#include "ramp_assist_cfg.h"
#include "energy_rates_cfg.h"
#include "display_power_cfg.h"
#include "time_sync.h"
/* g_builtin_profile_count: see g_test_builtin_count above (real width 28; hidden mask is 32 bits) */
static char g_pf_tz[TIME_SYNC_TZ_MAX_LEN + 1] = "UTC0";
static bool g_pf_fail_tz = false, g_pf_fail_hidden = false, g_pf_fail_relay_name = false;
void time_sync_get_status(time_sync_status_t *out)
{
    memset(out, 0, sizeof(*out));
    strcpy(out->tz, g_pf_tz);
}
esp_err_t time_sync_set_tz(const char *tz)
{
    if (!time_sync_tz_is_valid(tz)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g_pf_fail_tz) { return ESP_FAIL; }
    strcpy(g_pf_tz, tz);
    return ESP_OK;
}
static bool g_pf_hidden[32];
static bool g_pf_ids_valid = false;
bool profiles_builtin_is_hidden(uint8_t id) { return id >= PROFILE_BUILTIN_ID_BASE && id < PROFILE_BUILTIN_ID_BASE + 28 && g_pf_hidden[id - PROFILE_BUILTIN_ID_BASE]; }
esp_err_t profiles_builtin_set_hidden(uint8_t id, bool h)
{
    if (id < PROFILE_BUILTIN_ID_BASE || id >= PROFILE_BUILTIN_ID_BASE + 28) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g_pf_fail_hidden) { return ESP_FAIL; }
    g_pf_hidden[id - PROFILE_BUILTIN_ID_BASE] = h;
    return ESP_OK;
}
static char g_pf_rname[KILN_IO_RELAY_COUNT][RELAY_NAME_MAX_LEN + 1];
static relay_device_type_t g_pf_rtype[KILN_IO_RELAY_COUNT];
bool zones_config_get_relay_name(uint8_t n, char *out, size_t cap)
{
    if (n < 1 || n > KILN_IO_RELAY_COUNT || !out || cap == 0) { return false; }
    strncpy(out, g_pf_rname[n - 1], cap - 1);
    out[cap - 1] = '\0';
    return true;
}
bool zones_config_set_relay_name(uint8_t n, const char *name)
{
    if (n < 1 || n > KILN_IO_RELAY_COUNT || (name && strlen(name) > RELAY_NAME_MAX_LEN)) { return false; }
    if (g_pf_fail_relay_name) { return false; }
    strncpy(g_pf_rname[n - 1], name ? name : "", RELAY_NAME_MAX_LEN);
    return true;
}
bool zones_config_get_relay_device_type(uint8_t n, relay_device_type_t *out)
{
    if (n < 1 || n > KILN_IO_RELAY_COUNT || !out) { return false; }
    *out = g_pf_rtype[n - 1];
    return true;
}
bool zones_config_set_relay_device_type(uint8_t n, relay_device_type_t t)
{
    if (n < 1 || n > KILN_IO_RELAY_COUNT || (uint8_t)t >= RELAY_DEVICE_TYPE_COUNT) { return false; }
    g_pf_rtype[n - 1] = t;
    return true;
}
static void pf_reset(void)
{
    g_pf_ids_valid = true;
    fake_kv_reset_all();
    (void)unit_pref_start(); (void)ramp_assist_cfg_start(); (void)display_power_cfg_start();
    cooling_cfg_reset_for_test(); (void)cooling_cfg_start();
    strcpy(g_pf_tz, "UTC0"); memset(g_pf_hidden, 0, sizeof(g_pf_hidden));
    memset(g_pf_rname, 0, sizeof(g_pf_rname)); memset(g_pf_rtype, 0, sizeof(g_pf_rtype));
}

// ---- profiles_builtin.h stub bodies ---------------------------------------
// live_profile.c (linked for real, see build_host_tests.ps1's comment on this
// executable's $sources entry -- Opus review of 5dd23944 finding B) also
// scans the read-only builtin catalogue inside live_edit_name_collides_ex().
// This executable has no other reason to link the real profiles_builtin.c
// table, so a "no builtins exist" fake is enough for most tests here --
// same convention as test_profiles_http.c's own g_fake_builtin.
//
// Opus review of 5dd23944, finding 1/BLOCKER: this toggle now defaults ON
// for one id (rather than being permanently off) so
// test_backup_import_allows_profile_named_like_a_builtin() below actually
// exercises the include_builtins=false arm of backup_import.c's pass-1
// dup-name check -- with the catalogue permanently empty, that test would
// pass vacuously (nothing to collide against either way), the same class of
// gap the BLOCKER finding itself came from. Off by default so every
// pre-existing test in this file (none of which cares about builtins) is
// unaffected.
static bool g_fake_builtin_on = false;
bool profiles_builtin_id_valid(uint8_t id)
{
    return (g_fake_builtin_on && id == PROFILE_BUILTIN_ID_BASE) ||
           (g_pf_ids_valid && id >= PROFILE_BUILTIN_ID_BASE && id < PROFILE_BUILTIN_ID_BASE + 28);
}
const builtin_profile_t *profiles_builtin_entry(uint8_t id)
{
    static builtin_profile_t fake;
    if (!profiles_builtin_id_valid(id)) {
        return NULL;
    }
    memset(&fake, 0, sizeof(fake));
    strcpy((char *)fake.code, "C6DHSC");
    return &fake;
}

// ---- Embedded-page symbols backup_page_get_handler() references ----------
// Never actually sent by these tests (that handler is never called), but
// must exist for the linker.
const uint8_t backup_page_html_gz_start[1] = { 0 };
const uint8_t backup_page_html_gz_end[1] = { 0 };

// ---- esp_http_server.h stub bodies ----------------------------------------
// Declared in stubs/esp_http_server.h, defined here (see that header's
// comment) -- none of these is ever actually invoked by this file's tests,
// since only backup_import_apply() is called, not the httpd handlers around
// it, but every symbol backup_http.c references must resolve at link time.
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

/* web_encoding.c is not part of the host build (it pulls in the real httpd),
   but zones_http.c/safety_cfg_http.c now call this from their page handlers.
   Same local-stub convention as httpd_resp_set_hdr() just above. */
void web_set_asset_cache_headers(httpd_req_t *r);
void web_set_asset_cache_headers(httpd_req_t *r) { (void)r; }
static char s_send_last_body[4608] = "";
static int s_send_last_err_code = 0;
static char s_send_last_err_msg[96] = "";
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long long buf_len)
{
    (void)r;
    s_send_last_body[0] = '\0';
    if (buf != NULL) {
        size_t n = buf_len < 0 ? strlen(buf) : (size_t)buf_len;
        if (n >= sizeof(s_send_last_body)) {
            n = sizeof(s_send_last_body) - 1;
        }
        memcpy(s_send_last_body, buf, n);
        s_send_last_body[n] = '\0';
    }
    return ESP_OK;
}
/* Export-side capture: backup_export_get_handler() streams its JSON out
 * through httpd_resp_send_chunk() (see backup_stream_flush()), never
 * httpd_resp_send() -- every prior test in this file only ever calls
 * backup_import_apply() directly, so this stayed a no-op. The export tests
 * below need to see what was actually streamed, so this appends every
 * chunk (including the final buf==NULL/buf_len==0 terminator, which appends
 * nothing) into a growing heap buffer a test can inspect via
 * test_export_capture_reset()/s_export_body. */
static char *s_export_body;
static size_t s_export_len;
static size_t s_export_cap;

static void test_export_capture_reset(void)
{
    free(s_export_body);
    s_export_body = NULL;
    s_export_len = 0;
    s_export_cap = 0;
}

esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *buf, size_t buf_len)
{
    (void)r;
    if (!buf || buf_len == 0) {
        return ESP_OK; /* the chunked-terminator call */
    }
    size_t need = s_export_len + buf_len + 1;
    if (need > s_export_cap) {
        size_t new_cap = s_export_cap ? s_export_cap * 2 : 1024;
        while (new_cap < need) {
            new_cap *= 2;
        }
        char *grown = realloc(s_export_body, new_cap);
        if (!grown) {
            return ESP_FAIL;
        }
        s_export_body = grown;
        s_export_cap = new_cap;
    }
    memcpy(s_export_body + s_export_len, buf, buf_len);
    s_export_len += buf_len;
    s_export_body[s_export_len] = '\0';
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    (void)r;
    s_send_last_err_code = (int)error;
    snprintf(s_send_last_err_msg, sizeof(s_send_last_err_msg), "%s", msg != NULL ? msg : "");
    return ESP_OK;
}
esp_err_t httpd_resp_send_500(httpd_req_t *r)
{
    (void)r;
    s_send_last_err_code = 500;
    s_send_last_err_msg[0] = '\0';
    return ESP_FAIL;
}
// Task 1c (docs/SYSTEM_MODE_GATE.md known gap): the handler-level order
// test below (test_backup_import_post_*) needs to see what status/body the
// real backup_import_post_handler() actually sent for a refusal, so these two
// capture their last argument into static buffers rather than discarding it.
// Purely additive -- every prior test in this file calls backup_import_apply()
// directly and never inspects these, so capturing here cannot change any
// existing test's outcome.
static char s_post_last_status[32] = "";
static char s_post_last_body[256] = "";
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status)
{
    (void)r;
    if (status) {
        strncpy(s_post_last_status, status, sizeof(s_post_last_status) - 1);
        s_post_last_status[sizeof(s_post_last_status) - 1] = '\0';
    }
    return ESP_OK;
}
// 2026-09-25 fix-then-push review: backup_import_post_handler() now sends a
// 409 body via httpd_resp_sendstr() when http_async_job_busy() refuses a
// concurrent restore -- stub it the same way every other test file in this
// executable already does for its own handler under test.
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    (void)r;
    if (s) {
        strncpy(s_post_last_body, s, sizeof(s_post_last_body) - 1);
        s_post_last_body[sizeof(s_post_last_body) - 1] = '\0';
    }
    return ESP_OK;
}
// Optional body feed for tests that drive backup_import_job() directly
// (A4 review, 2026-09-28). NULL (the default) keeps the original "return 0"
// behaviour every earlier test relied on.
static const char *s_recv_feed = NULL;
static size_t s_recv_feed_off = 0;
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    if (!s_recv_feed) {
        return 0;
    }
    size_t left = strlen(s_recv_feed) - s_recv_feed_off;
    size_t n = left < buf_len ? left : buf_len;
    memcpy(buf, s_recv_feed + s_recv_feed_off, n);
    s_recv_feed_off += n;
    return (int)n;
}

// wifi_provision_http_get_server() used to be defined by test_wifi_prov.c
// (also linked into this executable) -- that file moved to its own
// executable 2026-09-28 (see build_host_tests.ps1's comment), so this
// translation unit needs its own fake now.
httpd_handle_t wifi_provision_http_get_server(void) { return NULL; }

// web_encoding.h's two functions -- only reached from backup_page_get_handler(),
// never called by these tests, but must resolve.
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
    return ESP_OK;
}

// ota_http.h's interlock check -- only reached from backup_import_post_handler(),
// which these tests never call (they call backup_import_apply() directly).
// Controllable via the two globals below (default OK/"", unchanged from this
// function's original hardcoded body) rather than a second, colliding
// definition, because test_kiln_cfg_store.c (linked into the same host-test
// executable, 2026-08-21) needs this same symbol to be able to report
// OTA_INTERLOCK_REFUSED for its own interlock-backstop regression test --
// exactly one definition of ota_http_check_interlocks() may exist across the
// whole link, so it lives here and is driven by state, not duplicated.
ota_interlock_result_t g_stub_ota_interlock_result = OTA_INTERLOCK_OK;
char g_stub_ota_interlock_reason[OTA_INTERLOCK_REASON_MAX] = "";

// g_stub_ota_interlock_saw_ack records the ack argument the code under test
// passed, so a test can prove the acknowledgement is actually threaded
// through rather than dropped on the floor somewhere between the handler and
// the store.
bool g_stub_ota_interlock_saw_ack = false;

// Task 1c: proves backup_import_post_handler()'s mode-gate -> interlock ->
// http_async_job_busy() ordering the same way test_zones_http.c's
// g_probe_interlock_called does -- a call counter, additive to the existing
// stub, so test_kiln_cfg_store.c's own interlock-backstop test (sharing this
// one definition) is unaffected.
int g_stub_ota_interlock_call_count = 0;

ota_interlock_result_t ota_http_check_interlocks(bool ack_no_safety_processor, char *reason_out,
                                                 size_t reason_cap)
{
    g_stub_ota_interlock_call_count++;
    g_stub_ota_interlock_saw_ack = ack_no_safety_processor;
    if (reason_out && reason_cap) {
        strncpy(reason_out, g_stub_ota_interlock_reason, reason_cap - 1);
        reason_out[reason_cap - 1] = '\0';
    }
    return g_stub_ota_interlock_result;
}

// The other two ota_http.h symbols backup_http.c's handler now references.
// ota_http_req_ack_no_safety() is reachable now that Task 1c drives the real
// handler directly -- controllable via the global below (default false,
// unchanged from this stub's original hardcoded body).
bool g_stub_ota_ack_no_safety = false;
bool ota_http_req_ack_no_safety(httpd_req_t *req)
{
    (void)req;
    return g_stub_ota_ack_no_safety;
}

// RS-02: refusal drain seam. Counts the bytes the handler asked to drain.
int g_stub_drain_calls = 0;
static uint8_t s_stub_drain_buf[64];
esp_err_t ota_http_refusal_drain(httpd_req_t *req)
{
    g_stub_drain_calls++;
    return req->content_len > 0 ? ESP_OK : ESP_FAIL;
}
uint8_t *ota_http_esp_chunk_buf(size_t *cap)
{
    *cap = sizeof(s_stub_drain_buf);
    return s_stub_drain_buf;
}

// Records the reason the code under test actually handed to the refusal
// sender, so a test can prove a specific interlock reason (e.g. the zone
// sweep's) reaches the response unmodified rather than only that the
// interlock was called.
static char g_stub_ota_last_refusal_reason[OTA_INTERLOCK_REASON_MAX] = "";
esp_err_t ota_http_send_interlock_refusal(httpd_req_t *req, ota_interlock_result_t r,
                                          const char *reason)
{
    (void)req;
    (void)r;
    snprintf(g_stub_ota_last_refusal_reason, sizeof(g_stub_ota_last_refusal_reason), "%s",
             reason ? reason : "");
    return ESP_OK;
}

// Task 1c (docs/SYSTEM_MODE_GATE.md known gap): backup_import_post_handler()
// also checks http_async_job_busy() after the mode gate and the OTA
// interlock, the same three-stage order zones_post_handler() uses. Unlike
// the mode gate and the interlock, this symbol is NOT locally stubbed here --
// this file is #included into the "main" combined host-test executable
// (test_main.c), which links exactly one real http_async_job_busy() (reached
// via test_http_async_job.c's own #include of http_async_job.c). Admitting a
// real job to force it busy would leave that ONE SHARED instance busy for
// every test that runs afterward in this executable (host xTaskCreate() never
// actually runs the job body to clear it -- the same "MUST RUN LAST" hazard
// test_zones_http.c's own busy test documents), and dozens of unrelated
// suites run after this one (run_test_kiln_cfg_store(), run_test_safety_cfg_store(),
// run_test_http_async_job() itself, etc.) -- so that path is not exercised
// here. The busy-refused leg of the ordering is covered by direct code
// inspection instead (backup_import.c's handler calls http_async_job_busy()
// immediately after ota_http_check_interlocks() returns OK, before reading
// the body) plus the two tests below, which prove the two legs that ARE safe
// to drive end-to-end without touching the shared job singleton.

// ---------------------------------------------------------------------------
// zones_http.h stub state -- one entry per MAX31856_CHANNEL_COUNT zone.
// ---------------------------------------------------------------------------

#define STUB_ZONE_COUNT MAX31856_CHANNEL_COUNT

typedef struct {
    bool set_pid_called;
    float kp, ki, kd;
    bool set_model_called;
    float k_dc, tau_s, dead_time_s;
    bool set_tc_called;
    uint8_t tc_type;
    bool set_name_called;
    char name[64];
    bool set_relay_mask_called;
    uint8_t relay_mask;
    bool set_thermo_mask_called;
    uint8_t thermo_mask;
    bool set_ct_mask_called;
    uint8_t ct_mask;
    bool set_cal_called;
    float cal_offset_c;
    bool set_sheath_called;
    float tc_sheath_tau_s;
    bool set_model_source_called;
    uint8_t model_source; /* C1 (zones v28) */
    bool set_loss_called;  /* C3 (zones v29) */
    uint8_t loss_source;
    float loss_alpha, loss_beta, loss_t_amb_c, loss_t_lo_c, loss_t_hi_c;
    bool set_ramp_called;
    float max_ramp_c_per_hr;
    bool set_sanity_called;
    float sanity_rate_c_per_min;
    bool set_mode_called;
    uint8_t control_mode;
    bool set_temp_limits_called;
    float max_temp_c, min_temp_c;
    bool set_heater_called;
    float heater_window_ms, heater_min_on_ms, heater_min_off_ms;
    bool set_guard_called;
    float guard[8];
    bool set_xzone_called;
    float cross_zone_max_delta_c;
    bool set_fuzzy_strength_called;
    float fuzzy_strength_pct;
    /* 2026-08-30 (ZONES_CFG_VERSION 10->11): row, not a pair -- one flag/
     * value PER CELL, since backup_http.c now commits via the single-cell
     * setter (zones_config_set_coupling_cell()) rather than the whole-row
     * one, one cell at a time, so a partial import (some cells present,
     * others not) is observable per cell, matching the real setter's own
     * per-cell semantics. */
    bool set_coupling_cell_called[MAX31856_CHANNEL_COUNT];
    float coupling_coeff[MAX31856_CHANNEL_COUNT];
    /* ZONES_CFG_VERSION 11->12 (DATA PLUMBING pass): the setter widened to
     * carry tau_s/dead_time_s alongside coeff -- tracked here the same
     * per-cell way. */
    float coupling_tau_s[MAX31856_CHANNEL_COUNT];
    float coupling_dead_time_s[MAX31856_CHANNEL_COUNT];
    /* One flag/value PER GROUP now (Opus review of 5672719, item 1/4): the
     * backup format widened from a single scalar fanned out to every group
     * to one value per SRC_GROUP_COUNT group, so this stub must be able to
     * tell groups apart to prove the fan-out (or its absence) for real. */
    bool set_settings_source_called[SRC_GROUP_COUNT];
    uint8_t settings_source[SRC_GROUP_COUNT];
    /* ZONES_CFG_VERSION 14->15 (PID_EXPANSION_PLAN.md 3.2 follow-up): the
     * coupling identification's own diagonal cell -- same "settable, called
     * flag observable" convention as set_fuzzy_strength_called above. */
    bool set_coupling_diag_k_dc_called;
    float coupling_diag_k_dc;
    /* 2026-09-16 backup-round-trip-gap closure (owner: "shouldn't ct normals
     * be part of a config backup?") -- one flag/value per newly-closed
     * field, same convention as every field above. normal_current_a is the
     * owner's own named example (CT calibration); the rest close every
     * other confirmed-closeable gap found in the same audit. */
    bool set_ease_off_window_mult_called;
    float ease_off_window_mult;
    bool set_approach_rate_cap_called;
    float approach_rate_cap_c_per_hr;
    bool set_error_band_c_called;
    float error_band_c;
    bool set_rate_band_c_per_s_called;
    float rate_band_c_per_s;
    bool set_relay_type_called;
    uint8_t relay_type;
    bool set_progress_band_c_called;
    float progress_band_c;
    bool set_zone_type_called;
    uint8_t zone_type;
    bool set_model_fit_context_called;
    float model_fit_temp_c, model_fit_ambient_c;
    bool set_coil_power_w_called;
    float coil_power_w;
    bool set_autotune_baseline_k_dc_called;
    float autotune_baseline_k_dc;
    bool set_adaptive_tune_enabled_called;
    bool adaptive_tune_enabled;
    bool set_tuning_quality_called;
    zone_tuning_quality_t tuning_quality;
    uint32_t tuning_seq; /* models zone_cfg_t::tuning_seq: bumped on EVERY setter call, like the real one */
    bool set_normal_current_called;
    bool normal_current_measured;
    float normal_current_a;
    /* 2026-09-16 backup-round-trip-gap closure, group 1/2/3: same
     * flag/value-per-field convention as every field above. */
    bool set_failsafe_state_called;
    bool failsafe_state;
    bool set_hyst_c_called;
    float hyst_c;
    bool set_min_on_s_called;
    uint16_t min_on_s;
    bool set_min_off_s_called;
    uint16_t min_off_s;
    bool set_timing_profile_index_called;
    uint8_t timing_profile_index;
} zone_write_t;

/* Group 3: the named timing_profiles[] bundle -- not per-zone, so kept
 * outside zone_write_t, mirroring the real zones_cfg_t::timing_profiles[]/
 * timing_profile_count split. */
typedef struct {
    char name[64];
    float progress_duty_min, progress_window_s, drift_hysteresis_c, frozen_eps_c, cross_zone_period_s,
        bangbang_hysteresis_c, cooling_limited_margin_c, cooling_limited_hold_s, ramp_lock_band_c;
} timing_profile_write_t;
static timing_profile_write_t s_timing_profiles[STUB_ZONE_COUNT];
static uint8_t s_timing_profile_count;
static uint8_t s_set_timing_profile_raw_calls;

/* Group 4: CT map / k_ct_v_per_a -- EXPORT-ONLY (see backup_export.c's own
 * comment on why import never restores these); this stub only needs to
 * feed the two derived-value getters backup_export.c calls, no setter
 * observability is needed since backup_import_apply() never calls one. */
static uint8_t s_ct_map_derived_mask;
static uint8_t s_ct_map_zone[MAX31856_CHANNEL_COUNT];
static uint8_t s_k_ct_derived_mask;
static float s_k_ct_v_per_a[MAX31856_CHANNEL_COUNT];

static zone_write_t s_writes[STUB_ZONE_COUNT];
static uint8_t s_relay_count = 4;
static bool s_safety_tc_set;
static uint8_t s_safety_tc_type;
// 2026-09-15 (Opus adversarial re-review, F6): declared here, ahead of
// reset_stub_state() below which seeds it, rather than down by the
// zones_get_safety_pico_tc_type() stub itself -- moved up from an initial
// placement that put the declaration AFTER reset_stub_state()'s use of it.
static uint8_t s_pico_tc_type;
static bool s_pico_tc_type_known = true;
/* 2026-09-16 config-backup round-trip gap closure: the Pico's OWN
 * i_normal_a[zi] (0x031A-0x031C), read via zones_get_safety_pico_i_normal_a()
 * -- same "known/value" shape as s_pico_tc_type/_known above. Defaults to
 * NOT known on every zone, matching the real bench (ct_cal reports
 * has_value:false on all 3 channels today) and this codebase's "skip
 * unmeasured rather than emit a false 0.0" export convention -- a test must
 * explicitly seed a zone's value via s_pico_i_normal_a_known[]/[]_a[] to see
 * the export key appear. */
static bool s_pico_i_normal_a_known[STUB_ZONE_COUNT];
static float s_pico_i_normal_a[STUB_ZONE_COUNT];

/* Forward declarations: definitions live further down (next to the
 * safety_cfg_write_apply_pairs() stub they belong to), but reset_stub_state()
 * above that point needs to clear them each test. */
extern bool g_stub_safety_cfg_write_result;
extern char g_stub_safety_cfg_write_reason[128];
extern int g_stub_safety_cfg_write_n_pairs;
extern bool g_stub_safety_cfg_write_commit_arg;
extern safety_cfg_post_pair_t g_stub_safety_cfg_write_pairs[8];
extern int g_settings_source_save_calls;
extern bool g_normalize_j7_result;
extern int g_call_seq, g_normalize_j7_seq, g_save_seq;
extern int g_normalize_j7_calls;
extern int g_tc_apply_calls;
extern bool g_force_save_fail;
extern bool s_relay_type_pushed[STUB_ZONE_COUNT];
extern int g_relay_type_push_calls;
/* safety_ceiling_sync_apply_lower() fake (review of 34a2da1b): counts calls
 * and captures the per-zone target it was handed, so a test can assert
 * backup_import_apply() tracks the Pico ceiling DOWN to whatever the live
 * zones config holds after the import -- committed batch or rolled-back
 * snapshot. Defined below next to the guard_raise() fake. */
static int g_apply_lower_calls;
/* RS-01: guard owner observed when the Pico-write stubs run. */
static safety_cfg_writer_t g_stub_lower_owner = SAFETY_CFG_WRITER_NONE;
static safety_cfg_writer_t g_stub_pairs_owner = SAFETY_CFG_WRITER_NONE;
static float g_apply_lower_last_max[STUB_ZONE_COUNT];
static int g_total_write_calls;
static int g_profile_save_calls;
static int g_profile_restore_saves;
static int g_profile_save_refusals; /* live validator refused inside the profiles_http_save stub */
static uint8_t g_last_saved_profile_id;
static profile_t g_last_saved_profile;

// profiles_http_get()'s backing store -- defined here (not down in the
// "profiles_http.h stubs" section below) so reset_stub_state() can clear it;
// see that section for profiles_http_get()/test_stub_profiles_set().
static bool s_profile_present[PROFILES_MAX_COUNT];
static profile_t s_profile_slots[PROFILES_MAX_COUNT];

/* Config saves go to the `cfg` partition ONLY now (docs/CONFIG_FILESYSTEM.md,
 * NVS dual-write close), so every test that persists something needs a mounted
 * scratch cfg. Each call starts from an EMPTY one: leftover files from an
 * earlier test would otherwise win over a freshly wiped NVS. */
static const char *BI_SCRATCH_BASE = "cfg_fs_test_backup_import";

static esp_err_t bi_failing_cfg_write(const char *rel_path, const void *data, size_t len)
{
    (void)rel_path;
    (void)data;
    (void)len;
    return ESP_FAIL;
}

static void bi_mount_fresh_cfg(void)
{
    /* aux_out.dat too: it lives on the same scratch mount, and a file left by an
     * earlier test would otherwise leak aux state into the next one. */
    static const char *const files[] = { KILN_CFG_STORE_FILE_PATH, UPDATE_SETTINGS_FILE_PATH,
                                         AUX_OUTPUTS_FILE_PATH, WITNESS_OFFSETS_FILE_PATH,
                                         ENERGY_RATES_FILE_PATH, COOLING_CFG_FILE_PATH };
    char path[600];
    cfg_fs_deinit();
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(path, sizeof(path), "%s/.tmp/%s", BI_SCRATCH_BASE, files[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", BI_SCRATCH_BASE, files[i]);
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/.tmp", BI_SCRATCH_BASE);
    BI_RMDIR(path);
    BI_RMDIR(BI_SCRATCH_BASE);
    BI_MKDIR(BI_SCRATCH_BASE);
    pref_cfg_fs_reset_write_fn_for_test();
    kiln_cfg_store_cfg_fs_reset_write_fn_for_test();
    if (cfg_fs_init(BI_SCRATCH_BASE, NULL) != ESP_OK) {
        TEST_CHECK(false, "setup: the scratch cfg mounts");
    }
}

extern uint32_t g_bi_live_meaning[3]; /* defined with its stub, zones_config_witness_meaning(), below */
static void reset_stub_state(void)
{
    bi_mount_fresh_cfg();
    witness_offsets_reset_for_test();
    memset(g_bi_live_meaning, 0, sizeof(g_bi_live_meaning));
    test_safety_cfg_store_mark_fetched_for_kiln_cfg_store_test();
    memset(s_writes, 0, sizeof(s_writes));
    /* Stub slots are seeded CUSTOM so tests start from a link-free config. (A live factory board can hold raw 0
     * in unopened slots; the real probe maps those to Custom itself, covered in test_zones_http.c.) */
    for (uint8_t i = 0; i < STUB_ZONE_COUNT; i++) {
        for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
            s_writes[i].settings_source[g] = ZONE_SETTINGS_SOURCE_CUSTOM;
        }
    }
    s_relay_count = 4;
    s_safety_tc_set = false;
    s_safety_tc_type = 0;
    s_pico_tc_type = 0;
    s_pico_tc_type_known = true;
    memset(s_pico_i_normal_a_known, 0, sizeof(s_pico_i_normal_a_known));
    memset(s_pico_i_normal_a, 0, sizeof(s_pico_i_normal_a));
    g_stub_safety_cfg_write_result = true;
    g_stub_safety_cfg_write_reason[0] = '\0';
    g_stub_safety_cfg_write_n_pairs = -1;
    g_stub_safety_cfg_write_commit_arg = false;
    memset(g_stub_safety_cfg_write_pairs, 0, sizeof(g_stub_safety_cfg_write_pairs));
    g_total_write_calls = 0;
    g_profile_save_calls = 0;
    g_last_saved_profile_id = 0;
    memset(&g_last_saved_profile, 0, sizeof(g_last_saved_profile));
    memset(s_profile_present, 0, sizeof(s_profile_present));
    memset(s_profile_slots, 0, sizeof(s_profile_slots));
    memset(s_timing_profiles, 0, sizeof(s_timing_profiles));
    s_timing_profile_count = 0;
    s_set_timing_profile_raw_calls = 0;
    s_ct_map_derived_mask = 0;
    memset(s_ct_map_zone, 0, sizeof(s_ct_map_zone));
    s_k_ct_derived_mask = 0;
    memset(s_k_ct_v_per_a, 0, sizeof(s_k_ct_v_per_a));
    test_stub_zones_set_thermo_count(3);
    for (uint8_t i = 0; i < STUB_ZONE_COUNT; i++) {
        test_stub_zones_set_max_ramp(i, true, 1000.0f);
        s_writes[i].thermo_mask = (uint8_t)(1u << i); /* OT-01: one thermocouple per active zone */
    }
    g_settings_source_save_calls = 0;
    g_tc_apply_calls = 0;
    g_force_save_fail = false;
    g_normalize_j7_result = false;
    g_call_seq = g_normalize_j7_seq = g_save_seq = 0;
    /* s_test_snapshot itself is not reset here -- zones_config_get_full_copy()
     * always overwrites it in full before any test's import can reach a
     * restore, same as the real zones_cfg_t snapshot it stands in for, so
     * stale content from a prior test can never be observed. */
    memset(s_relay_type_pushed, 0, sizeof(s_relay_type_pushed));
    g_relay_type_push_calls = 0;
    g_apply_lower_calls = 0;
    memset(g_apply_lower_last_max, 0, sizeof(g_apply_lower_last_max));
}

// ---- zones_http.h getters this TU needs (not already supplied elsewhere) --

/* Mirrors the production getter (owner 2026-11-29): always the hardware relay count, whatever was stored. */
uint8_t zones_config_get_relay_count(void)
{
    return KILN_IO_RELAY_COUNT;
}

static int g_topology_set_calls = 0;
static uint8_t g_topology_set_thermo = 0, g_topology_set_relay = 0;
bool zones_config_set_topology_no_save(uint8_t thermo_count, uint8_t relay_count)
{
    if (zones_config_get_thermo_count() != 0 || thermo_count < 1 || thermo_count > STUB_ZONE_COUNT) {
        return false;
    }
    g_topology_set_calls++;
    /* Mirrors the real accessor: a 0->N transition opens every slot/group Custom (never factory raw 0). */
    for (uint8_t z = 0; z < thermo_count; z++) {
        for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
            s_writes[z].settings_source[g] = ZONE_SETTINGS_SOURCE_CUSTOM;
        }
    }
    g_topology_set_thermo = thermo_count;
    g_topology_set_relay = relay_count;
    test_stub_zones_set_thermo_count(thermo_count);
    s_relay_count = relay_count;
    return true;
}
float zones_config_peek_slot_max_temp_c(uint8_t zone_index)
{
    (void)zone_index;
    return 0.0f;
}
static float s_slot_max_ramp[8];
float zones_config_peek_slot_max_ramp_c_per_hr(uint8_t zone_index)
{
    return zone_index < 8 ? s_slot_max_ramp[zone_index] : 0.0f;
}

bool zones_config_get_pid(uint8_t zone_index, float *out_kp, float *out_ki, float *out_kd)
{
    if (zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    if (out_kp) *out_kp = s_writes[zone_index].kp;
    if (out_ki) *out_ki = s_writes[zone_index].ki;
    if (out_kd) *out_kd = s_writes[zone_index].kd;
    return s_writes[zone_index].set_pid_called;
}

bool zones_config_get_tc_type(uint8_t zone_index, uint8_t *out_tc_type)
{
    if (zone_index >= STUB_ZONE_COUNT || !s_writes[zone_index].set_tc_called) {
        return false;
    }
    *out_tc_type = s_writes[zone_index].tc_type;
    return true;
}

bool zones_config_get_name(uint8_t zone_index, char *out, size_t out_cap)
{
    if (!out || out_cap == 0 || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    strncpy(out, s_writes[zone_index].name, out_cap - 1);
    out[out_cap - 1] = '\0';
    return true;
}

bool zones_config_get_relay_mask(uint8_t zone_index, uint8_t *out_mask)
{
    if (!out_mask || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_mask = s_writes[zone_index].relay_mask;
    return true;
}

/* MED-1/INFO-9: the import asks whether the safety peer can serve a J7 zone; the test peer always can. */
static bool s_j7_peer_ok = true;
bool zones_config_json_j7_peer_ok_for_mask(uint8_t thermo_mask) { (void)thermo_mask; return s_j7_peer_ok; }

static int s_thermo_mask_unreadable_zone = -1; /* >= 0: the getter fails for that zone (unreadable live mask) */
bool zones_config_get_thermo_mask(uint8_t zone_index, uint8_t *out_mask)
{
    if (!out_mask || zone_index >= STUB_ZONE_COUNT || (int)zone_index == s_thermo_mask_unreadable_zone) {
        return false;
    }
    *out_mask = s_writes[zone_index].thermo_mask;
    return true;
}

bool zones_config_get_ct_mask(uint8_t zone_index, uint8_t *out_mask)
{
    if (!out_mask || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_mask = s_writes[zone_index].ct_mask;
    return true;
}

/* WITNESS_CONE WP8: the live meaning stamp of a zone (the real one hashes the zones config in RAM). The stub
 * returns what a test put in g_bi_live_meaning; 0 = unknown. */
uint32_t g_bi_live_meaning[3];
bool zones_config_witness_meaning(uint8_t zone, uint32_t *out_meaning)
{
    if (out_meaning == NULL || zone >= 3) {
        return false;
    }
    *out_meaning = g_bi_live_meaning[zone];
    return true;
}

bool zones_config_witness_offsets_meaning(uint8_t zone, uint32_t *out_meaning)
{
    return zones_config_witness_meaning(zone, out_meaning); /* the stub carries no tau: the unsalted stamp */
}

bool zones_config_get_cal_offset(uint8_t zone_index, float *out_cal_offset_c)
{
    if (!out_cal_offset_c || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_cal_offset_c = s_writes[zone_index].cal_offset_c;
    return true;
}

bool zones_config_get_sanity_rate(uint8_t zone_index, float *out_c_per_min)
{
    if (!out_c_per_min || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_c_per_min = s_writes[zone_index].sanity_rate_c_per_min;
    return true;
}

bool zones_config_get_control_mode(uint8_t zone_index, zone_control_mode_t *out_mode)
{
    if (!out_mode || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_mode = (zone_control_mode_t)s_writes[zone_index].control_mode;
    return true;
}

bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (!out_max_temp_c || !out_min_temp_c || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_max_temp_c = s_writes[zone_index].max_temp_c;
    *out_min_temp_c = s_writes[zone_index].min_temp_c;
    return true;
}

/* 2026-09-10 opus review, "the Pico-ceiling invariant is enforced at one
 * door only": backup_import.c (#included above) now calls
 * safety_ceiling_sync_guard_raise() before committing any zone tuning
 * entry, and references s_hw_safety (extern'd from zones_http_internal.h,
 * defined for real in zones_http.c -- not part of this executable's link,
 * same "own fake bodies" convention every other zones_config_get_*() stub
 * on this page already follows). s_hw_safety stays NULL here: this file's
 * job is backup_import_apply()'s validate-then-commit logic, not the
 * ceiling-sync feature itself (that is test_safety_ceiling_policy.c at the
 * pure-logic layer and test_zones_http.c's test_reconcile_on_link_up_*()
 * plus its own backup-import-specific ceiling test at the ESP-glue layer)
 * -- and safety_ceiling_sync_guard_raise() with link == NULL always
 * returns true (NONE), which is exactly "nothing to guard" and matches
 * every pre-existing test in this file's assumption that importing a
 * backup's zone tuning always succeeds once validated. */
SafetyLinkClass *s_hw_safety = NULL;

/* Owner 2026-12-26: the real check lives in safety_ceiling_sync.c (host-tested in test_zones_http.c and
 * test_safety_ceiling_policy.c). Here a test sets g_stub_ceiling_lowered_refuse to model "the value would lower the
 * ceiling below the live reading": the import (dry run included) must then refuse with the stub's sentence. */
bool g_stub_ceiling_lowered_refuse = false;
int g_stub_ceiling_check_calls = 0;
bool safety_ceiling_sync_check_lowered_vs_live(SafetyLinkClass *link, const float *new_max_temp_c, size_t n,
                                                char *reason_out, size_t reason_cap)
{
    (void)link;
    (void)new_max_temp_c;
    (void)n;
    g_stub_ceiling_check_calls++;
    if (reason_out && reason_cap > 0) {
        snprintf(reason_out, reason_cap, "%s", g_stub_ceiling_lowered_refuse ? "The kiln is at 883 F now. Set the maximum temperature above that, or save it after the kiln cools." : "");
    }
    return !g_stub_ceiling_lowered_refuse;
}

bool safety_ceiling_sync_guard_raise(SafetyLinkClass *link, const float *new_max_temp_c, size_t n,
                                      safety_ceiling_sync_result_t *out_result, char *reason_out,
                                      size_t reason_cap, safety_ceiling_refusal_class_t *out_refusal_class)
{
    (void)link;
    (void)new_max_temp_c;
    (void)n;
    if (out_result) {
        *out_result = SAFETY_CEILING_SYNC_NONE;
    }
    if (reason_out && reason_cap > 0) {
        reason_out[0] = '\0';
    }
    if (out_refusal_class) {
        *out_refusal_class = SAFETY_CEILING_REFUSAL_NONE;
    }
    return true;
}

void safety_ceiling_sync_apply_lower(SafetyLinkClass *link, const float *new_max_temp_c, size_t n,
                                      safety_ceiling_sync_result_t *out_result, char *reason_out,
                                      size_t reason_cap)
{
    (void)link;
    g_apply_lower_calls++;
    g_stub_lower_owner = safety_cfg_writer_owner();
    for (size_t i = 0; i < n && i < STUB_ZONE_COUNT; i++) {
        g_apply_lower_last_max[i] = new_max_temp_c[i];
    }
    if (out_result) {
        *out_result = SAFETY_CEILING_SYNC_NONE;
    }
    if (reason_out && reason_cap > 0) {
        reason_out[0] = '\0';
    }
}

/* L14 / L13: backup_import.c brackets the apply with the save-in-progress mark and tells the zones
 * module a batch committed. Both real bodies live in modules not linked here; the fakes count calls so
 * the import's pairing and its commit note are pinned. */
static int g_save_begin_calls;
static int g_save_end_calls;
static int g_batch_committed_calls;
void safety_ceiling_sync_save_begin(void) { g_save_begin_calls++; }
void safety_ceiling_sync_save_end(void) { g_save_end_calls++; }
void zones_config_note_batch_committed(void) { g_batch_committed_calls++; }

/* 2026-09-16 config-backup round-trip gap closure: backup_import.c
 * (#included above) now calls safety_cfg_write_apply_pairs() to push the
 * backup's safety_i_normal_a values back onto the Pico through the EXISTING
 * stage/COMMIT_CONFIG/forced-read-back-confirm machinery. That real function
 * lives in safety_cfg_write.c, which is NOT linked into this executable
 * (same "own fake bodies, real module linked elsewhere" convention as
 * safety_ceiling_sync_guard_raise() just above) -- test_safety_cfg_http.c is
 * the executable that exercises the real implementation's staging/commit/
 * confirm logic. This file's job is only backup_import_apply()'s own
 * validate-then-commit control flow: did it build the right pairs, did it
 * abort the WHOLE import loudly on a refused/unconfirmed write, did it skip
 * the call entirely when the backup carries no safety_i_normal_a key.
 * Controllable via g_stub_safety_cfg_write_result; captures every pair
 * passed in g_stub_safety_cfg_write_pairs/_n_pairs so a test can assert the
 * exact param_id/value_text backup_import.c built. */
bool g_stub_safety_cfg_write_result = true;
char g_stub_safety_cfg_write_reason[128] = "";
safety_cfg_post_pair_t g_stub_safety_cfg_write_pairs[8];
int g_stub_safety_cfg_write_n_pairs = -1; /* -1 == "never called" */
bool g_stub_safety_cfg_write_commit_arg = false;

bool safety_cfg_write_apply_pairs(SafetyLinkClass *link, const safety_cfg_post_pair_t *pairs, int n_pairs,
                                   bool commit, char *reason_out, size_t reason_cap,
                                   safety_ceiling_refusal_class_t *out_class)
{
    (void)link;
    g_stub_pairs_owner = safety_cfg_writer_owner();
    g_stub_safety_cfg_write_n_pairs = n_pairs;
    g_stub_safety_cfg_write_commit_arg = commit;
    int n_copy = (n_pairs < 8) ? n_pairs : 8;
    for (int i = 0; i < n_copy; i++) {
        g_stub_safety_cfg_write_pairs[i] = pairs[i];
    }
    if (reason_out && reason_cap > 0) {
        strncpy(reason_out, g_stub_safety_cfg_write_reason, reason_cap - 1);
        reason_out[reason_cap - 1] = '\0';
    }
    if (out_class) {
        *out_class = g_stub_safety_cfg_write_result ? SAFETY_CEILING_REFUSAL_NONE : SAFETY_CEILING_REFUSAL_OTHER;
    }
    return g_stub_safety_cfg_write_result;
}

/* v8 overrides. Settable so a test can prove a configured value actually
 * reaches the control path; defaults to "nothing configured", which is what
 * every pre-existing test in this file assumes. */
float g_stub_guard_extra[5] = {0, 0, 0, 0, 0};
bool g_stub_guard_extra_present = false;
float g_stub_exec_thresholds[4] = {0, 0, 0, 0};
bool g_stub_exec_thresholds_present = false;
float g_stub_pc_link_silence_ms = 0.0f;

bool zones_config_get_guard_extra(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4, float *o5)
{
    (void)zone_index;
    if (o1) *o1 = g_stub_guard_extra[0];
    if (o2) *o2 = g_stub_guard_extra[1];
    if (o3) *o3 = g_stub_guard_extra[2];
    if (o4) *o4 = g_stub_guard_extra[3];
    if (o5) *o5 = g_stub_guard_extra[4];
    return g_stub_guard_extra_present;
}

bool zones_config_get_executor_thresholds(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4)
{
    (void)zone_index;
    if (o1) *o1 = g_stub_exec_thresholds[0];
    if (o2) *o2 = g_stub_exec_thresholds[1];
    if (o3) *o3 = g_stub_exec_thresholds[2];
    if (o4) *o4 = g_stub_exec_thresholds[3];
    return g_stub_exec_thresholds_present;
}

/* BACKUP-GAPS F2: board-wide settings the backup now carries. */
static uint8_t g_stub_max_simultaneous_relays;
static bool g_stub_continue_on_zone_trip;
uint8_t zones_config_get_max_simultaneous_relays(void) { return g_stub_max_simultaneous_relays; }
bool zones_config_get_continue_on_zone_trip(void) { return g_stub_continue_on_zone_trip; }
bool zones_config_set_load_policy_no_save(uint8_t max_simultaneous_relays, bool continue_on_zone_trip, float pc_link_abort_silence_ms)
{
    if (max_simultaneous_relays > KILN_IO_RELAY_COUNT || pc_link_abort_silence_ms < 0.0f || pc_link_abort_silence_ms > ZONE_PC_LINK_SILENCE_MS_MAX) return false;
    g_stub_max_simultaneous_relays = max_simultaneous_relays;
    g_stub_continue_on_zone_trip = continue_on_zone_trip;
    g_stub_pc_link_silence_ms = pc_link_abort_silence_ms;
    return true;
}

bool zones_config_get_pc_link_abort_silence_ms(float *out_ms)
{
    if (out_ms) *out_ms = g_stub_pc_link_silence_ms;
    return true;
}

bool zones_config_get_heater_cfg(uint8_t zone_index, float *out_window_ms, float *out_min_on_ms,
                                 float *out_min_off_ms)
{
    if (!out_window_ms || !out_min_on_ms || !out_min_off_ms || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_window_ms = s_writes[zone_index].heater_window_ms;
    *out_min_on_ms = s_writes[zone_index].heater_min_on_ms;
    *out_min_off_ms = s_writes[zone_index].heater_min_off_ms;
    /* The real getter clamps at use (HWINDOW-G3); this stub runs the same inline helper. */
    zone_heater_cfg_clamp_for_use(out_window_ms, out_min_on_ms, out_min_off_ms);
    return true;
}

bool zones_config_get_guard_thresholds(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4, float *o5,
                                       float *o6, float *o7, float *o8)
{
    if (!o1 || !o2 || !o3 || !o4 || !o5 || !o6 || !o7 || !o8 || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    const float *g = s_writes[zone_index].guard;
    *o1 = g[0]; *o2 = g[1]; *o3 = g[2]; *o4 = g[3]; *o5 = g[4]; *o6 = g[5]; *o7 = g[6]; *o8 = g[7];
    return true;
}

bool zones_config_get_cross_zone_delta(uint8_t zone_index, float *out_max_delta_c)
{
    if (!out_max_delta_c || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_max_delta_c = s_writes[zone_index].cross_zone_max_delta_c;
    return true;
}

bool zones_config_get_fuzzy_strength_pct(uint8_t zone_index, float *out_pct)
{
    if (!out_pct || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_pct = s_writes[zone_index].fuzzy_strength_pct;
    return true;
}

/* Cleared to "the getter answers" by this file's stub reset; test_profile_
 * feasibility.c flips it through test_stub_zones_set_coupling() below to
 * exercise profile_feasibility.c's "no coupling matrix at all" path. */
static bool s_coupling_getter_answers[STUB_ZONE_COUNT] = { true, true, true };

/* Cross-file hook for test_profile_feasibility.c -- same arrangement, and the
 * same reason, as test_stub_zones_set_max_ramp() in the other direction: this
 * file owns the only definition of zones_config_get_coupling() linked into the
 * host-test binary, so the feasibility tests drive that state from here rather
 * than defining a second (multiply-defined) body of their own. */
void test_stub_zones_set_coupling(uint8_t zone_index, bool answers,
                                  const float row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= STUB_ZONE_COUNT) {
        return;
    }
    s_coupling_getter_answers[zone_index] = answers;
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        s_writes[zone_index].coupling_coeff[j] = row ? row[j] : 0.0f;
    }
}

bool zones_config_get_coupling(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (!out_row || zone_index >= STUB_ZONE_COUNT || !s_coupling_getter_answers[zone_index]) {
        return false;
    }
    memcpy(out_row, s_writes[zone_index].coupling_coeff, sizeof(s_writes[zone_index].coupling_coeff));
    /* Mirror zones_config_accessors.c's own on/off belt-and-braces mask
     * (docs/ON_OFF_ZONE.md sec 1) so this stub's behavior matches
     * production closely enough to reproduce the bench A4 (2026-09-28)
     * backup-export bug: a currently on/off zone reads its whole row as
     * zero, and any OTHER zone reads a zero in the column of an on/off
     * neighbor. zones_config_get_coupling_raw() below is the unmasked
     * sibling backup_export.c now uses instead. */
    if (zone_index < STUB_ZONE_COUNT && s_writes[zone_index].zone_type == (uint8_t)ZONE_TYPE_ON_OFF) {
        memset(out_row, 0, MAX31856_CHANNEL_COUNT * sizeof(out_row[0]));
        return true;
    }
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        if (j < STUB_ZONE_COUNT && s_writes[j].zone_type == (uint8_t)ZONE_TYPE_ON_OFF) {
            out_row[j] = 0.0f;
        }
    }
    return true;
}

/* RAW sibling of the stub above -- see zones_config_accessors.c's real
 * zones_config_get_coupling_raw() for why backup_export.c must use this one
 * instead of the masking getter. */
bool zones_config_get_coupling_raw(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (!out_row || zone_index >= STUB_ZONE_COUNT || !s_coupling_getter_answers[zone_index]) {
        return false;
    }
    memcpy(out_row, s_writes[zone_index].coupling_coeff, sizeof(s_writes[zone_index].coupling_coeff));
    return true;
}

bool zones_config_get_coupling_tau(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (!out_row || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    memcpy(out_row, s_writes[zone_index].coupling_tau_s, sizeof(s_writes[zone_index].coupling_tau_s));
    return true;
}

bool zones_config_get_coupling_dead_time(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (!out_row || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    memcpy(out_row, s_writes[zone_index].coupling_dead_time_s, sizeof(s_writes[zone_index].coupling_dead_time_s));
    return true;
}

bool zones_config_get_coupling_diag_k_dc(uint8_t zone_index, float *out_k_dc)
{
    if (!out_k_dc || zone_index >= STUB_ZONE_COUNT) {
        return false;
    }
    *out_k_dc = s_writes[zone_index].coupling_diag_k_dc;
    return true;
}

/* docs/ARCHITECTURE_DECISIONS.md#zones-page-clean-up-info-disclosure-schema-v20-v21-chartjs (ZONES_CFG_VERSION 20->21) widened the real
 * accessor with a `group` parameter, and the backup format itself now
 * carries a value per SRC_GROUP_COUNT group too (Opus review of 5672719,
 * item 4) -- so this stub keeps s_writes[].settings_source[group], one slot
 * per group, matching the real per-group behavior it stands in for. */
bool zones_config_get_settings_source(uint8_t zone_index, uint8_t group, uint8_t *out_settings_source)
{
    if (!out_settings_source || zone_index >= STUB_ZONE_COUNT || group >= SRC_GROUP_COUNT) {
        return false;
    }
    *out_settings_source = s_writes[zone_index].settings_source[group];
    return true;
}

bool zones_config_get_safety_tc_type(uint8_t *out_tc_type)
{
    if (!out_tc_type) {
        return false;
    }
    *out_tc_type = s_safety_tc_type;
    return true;
}

// 2026-09-15 (Opus adversarial re-review, F6): backup_export.c now reads the
// Pico's live tc_type via this getter instead of the ESP's own possibly-
// stale zones_config_get_safety_tc_type() cache above -- deliberately a
// SEPARATE stub value (s_pico_tc_type != s_safety_tc_type by default in
// reset_all()) so a test can prove the export path actually switched
// getters rather than happening to read the same number from both.
// (s_pico_tc_type/s_pico_tc_type_known are declared earlier, alongside
// s_safety_tc_type, so reset_stub_state() can seed them.)
bool zones_get_safety_pico_tc_type(uint8_t *out_tc_type)
{
    if (!out_tc_type) {
        return false;
    }
    if (!s_pico_tc_type_known) {
        *out_tc_type = 0;
        return false;
    }
    *out_tc_type = s_pico_tc_type;
    return true;
}

/* 2026-09-16 config-backup round-trip gap closure: own stub, real accessor
 * links into a different executable -- see s_pico_i_normal_a_known's own
 * comment above. */
bool zones_get_safety_pico_i_normal_a(uint8_t zi, float *out_a)
{
    if (!out_a || zi >= STUB_ZONE_COUNT) {
        return false;
    }
    if (!s_pico_i_normal_a_known[zi]) {
        *out_a = 0.0f;
        return false;
    }
    *out_a = s_pico_i_normal_a[zi];
    return true;
}

/* 2026-09-16 backup-round-trip-gap closure -- getters for every field
 * backup_export.c now reads unconditionally (once zi has answered
 * pid_kp) return true whenever zone_index is in bounds, same as the
 * plain scalar getters above; the two CONDITIONAL export fields
 * (tuning_quality, normal_current_a) answer false/not-measured by
 * default so a test that doesn't seed them sees those keys omitted,
 * matching the real getters' own "0 means not yet answerable" gate. */
bool zones_config_get_ease_off_window_mult(uint8_t zone_index, float *out_mult)
{
    if (!out_mult || zone_index >= STUB_ZONE_COUNT) return false;
    *out_mult = s_writes[zone_index].ease_off_window_mult;
    return true;
}
bool zones_config_get_approach_rate_cap_c_per_hr(uint8_t zone_index, float *out_cap_c_per_hr)
{
    if (!out_cap_c_per_hr || zone_index >= STUB_ZONE_COUNT) return false;
    *out_cap_c_per_hr = s_writes[zone_index].approach_rate_cap_c_per_hr;
    return true;
}
bool zones_config_get_error_band_c(uint8_t zone_index, float *out_band_c)
{
    if (!out_band_c || zone_index >= STUB_ZONE_COUNT) return false;
    *out_band_c = s_writes[zone_index].error_band_c;
    return true;
}
bool zones_config_get_rate_band_c_per_s(uint8_t zone_index, float *out_band_c_per_s)
{
    if (!out_band_c_per_s || zone_index >= STUB_ZONE_COUNT) return false;
    *out_band_c_per_s = s_writes[zone_index].rate_band_c_per_s;
    return true;
}
bool zones_config_get_relay_type(uint8_t zone_index, uint8_t *out_relay_type)
{
    if (!out_relay_type || zone_index >= STUB_ZONE_COUNT) return false;
    *out_relay_type = s_writes[zone_index].relay_type;
    return true;
}
bool zones_config_get_progress_band_c(uint8_t zone_index, float *out_band_c)
{
    if (!out_band_c || zone_index >= STUB_ZONE_COUNT) return false;
    *out_band_c = s_writes[zone_index].progress_band_c;
    return true;
}
bool zones_config_get_zone_type(uint8_t zone_index, zone_type_t *out_type)
{
    if (!out_type || zone_index >= STUB_ZONE_COUNT) return false;
    *out_type = (zone_type_t)s_writes[zone_index].zone_type;
    return true;
}
bool zones_config_get_model_fit_context(uint8_t zone_index, float *out_fit_temp_c, float *out_fit_ambient_c)
{
    if (!out_fit_temp_c || !out_fit_ambient_c || zone_index >= STUB_ZONE_COUNT) return false;
    *out_fit_temp_c = s_writes[zone_index].model_fit_temp_c;
    *out_fit_ambient_c = s_writes[zone_index].model_fit_ambient_c;
    return true;
}
static uint16_t s_stub_kiln_volume_dl;
uint16_t zones_config_get_kiln_volume_dl(void) { return s_stub_kiln_volume_dl; }
bool zones_config_set_kiln_volume_dl_no_save(uint16_t dl)
{
    if (dl != 0u && (dl < KILN_VOLUME_DL_MIN || dl > KILN_VOLUME_DL_MAX)) return false;
    s_stub_kiln_volume_dl = dl;
    return true;
}
bool zones_config_get_coil_power_w(uint8_t zone_index, float *out_power_w)
{
    if (!out_power_w || zone_index >= STUB_ZONE_COUNT) return false;
    *out_power_w = s_writes[zone_index].coil_power_w;
    return true;
}
bool zones_config_get_autotune_baseline_k_dc(uint8_t zone_index, float *out_k_dc)
{
    if (!out_k_dc || zone_index >= STUB_ZONE_COUNT) return false;
    *out_k_dc = s_writes[zone_index].autotune_baseline_k_dc;
    return true;
}
bool zones_config_get_adaptive_tune_enabled(uint8_t zone_index)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    return s_writes[zone_index].adaptive_tune_enabled;
}
/* zones_config_get_tuning_quality()'s ONE definition in this host-test
 * binary lives in test_profile_feasibility.c (profile_feasibility.c's own
 * real production dependency) -- see that file's stub_zone_t comment. This
 * file reaches it through test_stub_zones_set_full_tuning_quality() instead
 * of redefining the symbol (multiple-definition link error), same
 * cross-file-hook convention as zones_config_get_thermo_count()/
 * zones_config_get_max_ramp() in the other direction. */
void test_stub_zones_set_full_tuning_quality(uint8_t zi, const zone_tuning_quality_t *tq);

bool zones_config_get_normal_current(uint8_t zone_index, float *out_amps, bool *out_measured)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    if (out_amps) *out_amps = s_writes[zone_index].normal_current_a;
    if (out_measured) *out_measured = s_writes[zone_index].normal_current_measured;
    return true;
}
/* 2026-09-16 backup-round-trip-gap closure, group 1/2/3 -- same
 * "always answerable once zi passed pid_kp" convention as ease_off_window_mult
 * etc. above. */
bool zones_config_get_failsafe_state(uint8_t zone_index, bool *out_on)
{
    if (!out_on || zone_index >= STUB_ZONE_COUNT) return false;
    *out_on = s_writes[zone_index].failsafe_state;
    return true;
}
bool zones_config_get_hyst_c(uint8_t zone_index, float *out_hyst_c)
{
    if (!out_hyst_c || zone_index >= STUB_ZONE_COUNT) return false;
    *out_hyst_c = s_writes[zone_index].hyst_c;
    return true;
}
bool zones_config_get_min_on_s(uint8_t zone_index, uint16_t *out_s)
{
    if (!out_s || zone_index >= STUB_ZONE_COUNT) return false;
    *out_s = s_writes[zone_index].min_on_s;
    return true;
}
bool zones_config_get_min_off_s(uint8_t zone_index, uint16_t *out_s)
{
    if (!out_s || zone_index >= STUB_ZONE_COUNT) return false;
    *out_s = s_writes[zone_index].min_off_s;
    return true;
}
bool zones_config_get_timing_profile_index(uint8_t zone_index, uint8_t *out_index)
{
    if (!out_index || zone_index >= STUB_ZONE_COUNT) return false;
    *out_index = s_writes[zone_index].timing_profile_index;
    return true;
}
uint8_t zones_config_get_timing_profile_count(void)
{
    return s_timing_profile_count;
}
bool zones_config_get_timing_profile_raw(uint8_t profile_index, char *out_name, size_t name_cap,
                                         float *out_progress_duty_min, float *out_progress_window_s,
                                         float *out_drift_hysteresis_c, float *out_frozen_eps_c,
                                         float *out_cross_zone_period_s, float *out_bangbang_hysteresis_c,
                                         float *out_cooling_limited_margin_c,
                                         float *out_cooling_limited_hold_s, float *out_ramp_lock_band_c)
{
    if (!out_name || name_cap == 0 || !out_progress_duty_min || !out_progress_window_s ||
        !out_drift_hysteresis_c || !out_frozen_eps_c || !out_cross_zone_period_s ||
        !out_bangbang_hysteresis_c || !out_cooling_limited_margin_c || !out_cooling_limited_hold_s ||
        !out_ramp_lock_band_c || profile_index >= s_timing_profile_count) {
        return false;
    }
    const timing_profile_write_t *tp = &s_timing_profiles[profile_index];
    strncpy(out_name, tp->name, name_cap - 1);
    out_name[name_cap - 1] = '\0';
    *out_progress_duty_min = tp->progress_duty_min;
    *out_progress_window_s = tp->progress_window_s;
    *out_drift_hysteresis_c = tp->drift_hysteresis_c;
    *out_frozen_eps_c = tp->frozen_eps_c;
    *out_cross_zone_period_s = tp->cross_zone_period_s;
    *out_bangbang_hysteresis_c = tp->bangbang_hysteresis_c;
    *out_cooling_limited_margin_c = tp->cooling_limited_margin_c;
    *out_cooling_limited_hold_s = tp->cooling_limited_hold_s;
    *out_ramp_lock_band_c = tp->ramp_lock_band_c;
    return true;
}
void zones_ct_channel_map_derived(uint8_t *out_derived_mask, uint8_t *out_zone_for_ch)
{
    /* Real implementation (zones_config_store.c) only ever writes
     * ZONE_CT_CHANNEL_COUNT (3) bytes into the caller's buffer -- matched
     * exactly here since backup_export.c's caller passes a buffer sized to
     * that constant, not MAX31856_CHANNEL_COUNT. */
    if (out_derived_mask) *out_derived_mask = s_ct_map_derived_mask;
    if (out_zone_for_ch) memcpy(out_zone_for_ch, s_ct_map_zone, ZONE_CT_CHANNEL_COUNT);
}
void zones_ct_k_v_per_a_derived(uint8_t *out_derived_mask, float *out_k_v_per_a)
{
    if (out_derived_mask) *out_derived_mask = s_k_ct_derived_mask;
    if (out_k_v_per_a) memcpy(out_k_v_per_a, s_k_ct_v_per_a, ZONE_CT_CHANNEL_COUNT * sizeof(float));
}

// ---- zones_http.h setters -- every one records the call and bumps the
// shared write counter, matching the real setters' "false means rejected,
// nothing written" shape (always true here since backup_import_apply()'s
// own pass 1 has already validated everything by the time pass 2 calls
// these). ----

/* zones_config_gain_changed() is static inline in zones_config_accessors.h,
 * so these stubs call the real compare, not a copy of it. */
/* Models zones_config_set_pid_no_save()'s tuning_valid = 0 (zones_config_
 * accessors.c): the real setter clears the record only when a gain changes
 * beyond zones_config_gain_changed()'s tolerance versus the stored gains, and
 * leaves it standing for equal-within-tolerance gains. The earlier stub
 * invalidated unconditionally (a mirror false-green: it made the identity
 * round trip look like it exercised the reinstate path when the real setter
 * never invalidates there). Must run BEFORE the s_writes[] gains are
 * overwritten, so the live gains are the pre-write ones. */
static void stub_invalidate_tuning_record_if_gains_changed(uint8_t zi, float kp, float ki, float kd)
{
    const bool changed = zones_config_gain_changed(s_writes[zi].kp, kp) ||
                         zones_config_gain_changed(s_writes[zi].ki, ki) ||
                         zones_config_gain_changed(s_writes[zi].kd, kd);
    zone_tuning_quality_t cur;
    if (changed && zones_config_get_tuning_quality(zi, &cur) && cur.valid) {
        cur.valid = false;
        test_stub_zones_set_full_tuning_quality(zi, &cur);
    }
}

bool zones_config_set_pid(uint8_t zone_index, float kp, float ki, float kd)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    stub_invalidate_tuning_record_if_gains_changed(zone_index, kp, ki, kd);
    s_writes[zone_index].set_pid_called = true;
    s_writes[zone_index].kp = kp;
    s_writes[zone_index].ki = ki;
    s_writes[zone_index].kd = kd;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_pid_no_save(uint8_t zone_index, float kp, float ki, float kd)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    stub_invalidate_tuning_record_if_gains_changed(zone_index, kp, ki, kd);
    s_writes[zone_index].set_pid_called = true;
    s_writes[zone_index].kp = kp;
    s_writes[zone_index].ki = ki;
    s_writes[zone_index].kd = kd;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_model(uint8_t zone_index, float k_dc, float tau_s, float dead_time_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_model_called = true;
    s_writes[zone_index].k_dc = k_dc;
    s_writes[zone_index].tau_s = tau_s;
    s_writes[zone_index].dead_time_s = dead_time_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_model_no_save(uint8_t zone_index, float k_dc, float tau_s, float dead_time_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_model_called = true;
    s_writes[zone_index].k_dc = k_dc;
    s_writes[zone_index].tau_s = tau_s;
    s_writes[zone_index].dead_time_s = dead_time_s;
    g_total_write_calls++;
    return true;
}
zones_set_result_t zones_config_set_model_no_save_checked(uint8_t zone_index, float k_dc, float tau_s, float dead_time_s)
{
    return zones_config_set_model_no_save(zone_index, k_dc, tau_s, dead_time_s) ? ZONES_SET_OK : ZONES_SET_REJECTED;
}
bool zones_config_set_tc_type(uint8_t zone_index, uint8_t tc_type)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_tc_called = true;
    s_writes[zone_index].tc_type = tc_type;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_tc_type_no_save(uint8_t zone_index, uint8_t tc_type)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_tc_called = true;
    s_writes[zone_index].tc_type = tc_type;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_name(uint8_t zone_index, const char *name)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_name_called = true;
    strncpy(s_writes[zone_index].name, name ? name : "", sizeof(s_writes[zone_index].name) - 1);
    g_total_write_calls++;
    return true;
}
bool zones_config_set_name_no_save(uint8_t zone_index, const char *name)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_name_called = true;
    strncpy(s_writes[zone_index].name, name ? name : "", sizeof(s_writes[zone_index].name) - 1);
    g_total_write_calls++;
    return true;
}
bool zones_config_set_relay_mask(uint8_t zone_index, uint8_t relay_mask)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_relay_mask_called = true;
    s_writes[zone_index].relay_mask = relay_mask;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_relay_mask_no_save(uint8_t zone_index, uint8_t relay_mask)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_relay_mask_called = true;
    s_writes[zone_index].relay_mask = relay_mask;
    g_total_write_calls++;
    return true;
}
static bool stub_j7_held_by_other(uint8_t zone_index, uint8_t thermo_mask)
{
    if (!zones_thermo_mask_is_safety_tc(thermo_mask)) return false;
    for (uint8_t z = 0; z < STUB_ZONE_COUNT; z++) {
        if (z != zone_index && zones_thermo_mask_is_safety_tc(s_writes[z].thermo_mask)) return true;
    }
    return false;
}
/* The real strict setters refuse anything but exactly one thermocouple; the restore setter keeps the loose rule. */
bool zones_config_set_thermo_mask(uint8_t zone_index, uint8_t thermo_mask)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    if (!zones_thermo_mask_valid_single(thermo_mask)) return false;
    if (stub_j7_held_by_other(zone_index, thermo_mask)) return false; /* real setter: at most one J7 zone */
    s_writes[zone_index].set_thermo_mask_called = true;
    s_writes[zone_index].thermo_mask = thermo_mask;
    if (zones_thermo_mask_is_safety_tc(thermo_mask)) s_writes[zone_index].cal_offset_c = 0.0f; /* real setter zeroes cal on J7 (A3) */
    g_total_write_calls++;
    return true;
}
static bool stub_set_thermo_mask_body(uint8_t zone_index, uint8_t thermo_mask)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    if (stub_j7_held_by_other(zone_index, thermo_mask)) return false; /* real setter: at most one J7 zone */
    s_writes[zone_index].set_thermo_mask_called = true;
    s_writes[zone_index].thermo_mask = thermo_mask;
    if (zones_thermo_mask_is_safety_tc(thermo_mask)) s_writes[zone_index].cal_offset_c = 0.0f; /* real setter zeroes cal on J7 (A3) */
    g_total_write_calls++;
    return true;
}
bool zones_config_set_thermo_mask_no_save(uint8_t zone_index, uint8_t thermo_mask)
{
    if (!zones_thermo_mask_valid_single(thermo_mask)) return false;
    return stub_set_thermo_mask_body(zone_index, thermo_mask);
}
bool zones_config_restore_thermo_mask_no_save(uint8_t zone_index, uint8_t thermo_mask)
{
    if (!zones_thermo_mask_valid(thermo_mask, STUB_ZONE_COUNT)) return false; /* loose pre-OT-01 rule */
    return stub_set_thermo_mask_body(zone_index, thermo_mask);
}
bool zones_config_set_ct_mask(uint8_t zone_index, uint8_t ct_mask)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_ct_mask_called = true;
    s_writes[zone_index].ct_mask = ct_mask;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_ct_mask_no_save(uint8_t zone_index, uint8_t ct_mask)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_ct_mask_called = true;
    s_writes[zone_index].ct_mask = ct_mask;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_cal_offset(uint8_t zone_index, float cal_offset_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    if (cal_offset_c != 0.0f && zones_thermo_mask_is_safety_tc(s_writes[zone_index].thermo_mask)) return false; /* real setter: J7 has no cal */
    s_writes[zone_index].set_cal_called = true;
    s_writes[zone_index].cal_offset_c = cal_offset_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_cal_offset_no_save(uint8_t zone_index, float cal_offset_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    if (cal_offset_c != 0.0f && zones_thermo_mask_is_safety_tc(s_writes[zone_index].thermo_mask)) return false; /* real setter: J7 has no cal */
    s_writes[zone_index].set_cal_called = true;
    s_writes[zone_index].cal_offset_c = cal_offset_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_get_loss_model(uint8_t zone_index, uint8_t *out_source, float *out_alpha, float *out_beta,
                                 float *out_t_amb_c, float *out_t_lo_c, float *out_t_hi_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    *out_source = s_writes[zone_index].loss_source;
    *out_alpha = s_writes[zone_index].loss_alpha;
    *out_beta = s_writes[zone_index].loss_beta;
    *out_t_amb_c = s_writes[zone_index].loss_t_amb_c;
    *out_t_lo_c = s_writes[zone_index].loss_t_lo_c;
    *out_t_hi_c = s_writes[zone_index].loss_t_hi_c;
    return true;
}
bool zones_config_set_loss_model_no_save(uint8_t zone_index, uint8_t source, float alpha, float beta, float t_amb_c,
                                         float t_lo_c, float t_hi_c)
{
    if (zone_index >= STUB_ZONE_COUNT || !zone_loss_params_valid(source, alpha, beta, t_amb_c, t_lo_c, t_hi_c)) return false;
    s_writes[zone_index].set_loss_called = true;
    s_writes[zone_index].loss_source = source;
    s_writes[zone_index].loss_alpha = alpha;
    s_writes[zone_index].loss_beta = beta;
    s_writes[zone_index].loss_t_amb_c = t_amb_c;
    s_writes[zone_index].loss_t_lo_c = t_lo_c;
    s_writes[zone_index].loss_t_hi_c = t_hi_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_get_model_source(uint8_t zone_index, uint8_t *out_source)
{
    if (!out_source || zone_index >= STUB_ZONE_COUNT) return false;
    *out_source = s_writes[zone_index].model_source;
    return true;
}
void test_stub_zones_set_model_source(uint8_t zone_index, uint8_t source)
{
    if (zone_index < STUB_ZONE_COUNT) s_writes[zone_index].model_source = source;
}
bool zones_config_set_model_source_no_save(uint8_t zone_index, uint8_t source)
{
    if (zone_index >= STUB_ZONE_COUNT || source > ZONE_MODEL_SOURCE_EFFECTIVE) return false;
    s_writes[zone_index].set_model_source_called = true;
    s_writes[zone_index].model_source = source;
    g_total_write_calls++;
    return true;
}
bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    if (!out_tau_s || zone_index >= STUB_ZONE_COUNT) return false;
    *out_tau_s = s_writes[zone_index].tc_sheath_tau_s;
    return true;
}
bool zones_config_set_tc_sheath_tau_no_save(uint8_t zone_index, float tau_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_sheath_called = true;
    s_writes[zone_index].tc_sheath_tau_s = tau_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_max_ramp(uint8_t zone_index, float c_per_hr)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_ramp_called = true;
    s_writes[zone_index].max_ramp_c_per_hr = c_per_hr;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_max_ramp_no_save(uint8_t zone_index, float c_per_hr)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_ramp_called = true;
    s_writes[zone_index].max_ramp_c_per_hr = c_per_hr;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_sanity_rate(uint8_t zone_index, float c_per_min)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_sanity_called = true;
    s_writes[zone_index].sanity_rate_c_per_min = c_per_min;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_sanity_rate_no_save(uint8_t zone_index, float c_per_min)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_sanity_called = true;
    s_writes[zone_index].sanity_rate_c_per_min = c_per_min;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_control_mode(uint8_t zone_index, zone_control_mode_t mode)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_mode_called = true;
    s_writes[zone_index].control_mode = (uint8_t)mode;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_control_mode_no_save(uint8_t zone_index, zone_control_mode_t mode)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_mode_called = true;
    s_writes[zone_index].control_mode = (uint8_t)mode;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_temp_limits(uint8_t zone_index, float max_temp_c, float min_temp_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_temp_limits_called = true;
    s_writes[zone_index].max_temp_c = max_temp_c;
    s_writes[zone_index].min_temp_c = min_temp_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_temp_limits_no_save(uint8_t zone_index, float max_temp_c, float min_temp_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_temp_limits_called = true;
    s_writes[zone_index].max_temp_c = max_temp_c;
    s_writes[zone_index].min_temp_c = min_temp_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_heater_cfg(uint8_t zone_index, float window_ms, float min_on_ms, float min_off_ms)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_heater_called = true;
    s_writes[zone_index].heater_window_ms = window_ms;
    s_writes[zone_index].heater_min_on_ms = min_on_ms;
    s_writes[zone_index].heater_min_off_ms = min_off_ms;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_heater_cfg_no_save(uint8_t zone_index, float window_ms, float min_on_ms, float min_off_ms)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_heater_called = true;
    s_writes[zone_index].heater_window_ms = window_ms;
    s_writes[zone_index].heater_min_on_ms = min_on_ms;
    s_writes[zone_index].heater_min_off_ms = min_off_ms;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_guard_thresholds(uint8_t zone_index, float f1, float f2, float f3, float f4, float f5,
                                       float f6, float f7, float f8)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_guard_called = true;
    float *g = s_writes[zone_index].guard;
    g[0] = f1; g[1] = f2; g[2] = f3; g[3] = f4; g[4] = f5; g[5] = f6; g[6] = f7; g[7] = f8;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_guard_thresholds_no_save(uint8_t zone_index, float f1, float f2, float f3, float f4, float f5,
                                       float f6, float f7, float f8)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_guard_called = true;
    float *g = s_writes[zone_index].guard;
    g[0] = f1; g[1] = f2; g[2] = f3; g[3] = f4; g[4] = f5; g[5] = f6; g[6] = f7; g[7] = f8;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_cross_zone_delta(uint8_t zone_index, float max_delta_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_xzone_called = true;
    s_writes[zone_index].cross_zone_max_delta_c = max_delta_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_cross_zone_delta_no_save(uint8_t zone_index, float max_delta_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_xzone_called = true;
    s_writes[zone_index].cross_zone_max_delta_c = max_delta_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_fuzzy_strength_pct(uint8_t zone_index, float pct)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_fuzzy_strength_called = true;
    s_writes[zone_index].fuzzy_strength_pct = pct;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_fuzzy_strength_pct_no_save(uint8_t zone_index, float pct)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_fuzzy_strength_called = true;
    s_writes[zone_index].fuzzy_strength_pct = pct;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_coupling_diag_k_dc(uint8_t zone_index, float k_dc)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_coupling_diag_k_dc_called = true;
    s_writes[zone_index].coupling_diag_k_dc = k_dc;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_coupling_diag_k_dc_no_save(uint8_t zone_index, float k_dc)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_coupling_diag_k_dc_called = true;
    s_writes[zone_index].coupling_diag_k_dc = k_dc;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_ease_off_window_mult(uint8_t zone_index, float mult)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_ease_off_window_mult_called = true;
    s_writes[zone_index].ease_off_window_mult = mult;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_ease_off_window_mult_no_save(uint8_t zone_index, float mult)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_ease_off_window_mult_called = true;
    s_writes[zone_index].ease_off_window_mult = mult;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_approach_rate_cap_c_per_hr(uint8_t zone_index, float cap_c_per_hr)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_approach_rate_cap_called = true;
    s_writes[zone_index].approach_rate_cap_c_per_hr = cap_c_per_hr;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_approach_rate_cap_c_per_hr_no_save(uint8_t zone_index, float cap_c_per_hr)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_approach_rate_cap_called = true;
    s_writes[zone_index].approach_rate_cap_c_per_hr = cap_c_per_hr;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_error_band_c(uint8_t zone_index, float band_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_error_band_c_called = true;
    s_writes[zone_index].error_band_c = band_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_error_band_c_no_save(uint8_t zone_index, float band_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_error_band_c_called = true;
    s_writes[zone_index].error_band_c = band_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_rate_band_c_per_s(uint8_t zone_index, float band_c_per_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_rate_band_c_per_s_called = true;
    s_writes[zone_index].rate_band_c_per_s = band_c_per_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_rate_band_c_per_s_no_save(uint8_t zone_index, float band_c_per_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_rate_band_c_per_s_called = true;
    s_writes[zone_index].rate_band_c_per_s = band_c_per_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_relay_type(uint8_t zone_index, uint8_t relay_type)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_relay_type_called = true;
    s_writes[zone_index].relay_type = relay_type;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_relay_type_no_save(uint8_t zone_index, uint8_t relay_type)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_relay_type_called = true;
    s_writes[zone_index].relay_type = relay_type;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_progress_band_c(uint8_t zone_index, float band_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_progress_band_c_called = true;
    s_writes[zone_index].progress_band_c = band_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_progress_band_c_no_save(uint8_t zone_index, float band_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_progress_band_c_called = true;
    s_writes[zone_index].progress_band_c = band_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_zone_type(uint8_t zone_index, zone_type_t type)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_zone_type_called = true;
    s_writes[zone_index].zone_type = (uint8_t)type;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_zone_type_no_save(uint8_t zone_index, zone_type_t type)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_zone_type_called = true;
    s_writes[zone_index].zone_type = (uint8_t)type;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_model_fit_context(uint8_t zone_index, float fit_temp_c, float fit_ambient_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    /* mirrors the real setter: a stored loss model needs its anchor inside its own range */
    if (!zone_loss_fit_temp_ok(s_writes[zone_index].loss_source, s_writes[zone_index].loss_t_amb_c,
                               s_writes[zone_index].loss_t_hi_c, fit_temp_c)) return false;
    s_writes[zone_index].set_model_fit_context_called = true;
    s_writes[zone_index].model_fit_temp_c = fit_temp_c;
    s_writes[zone_index].model_fit_ambient_c = fit_ambient_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_model_fit_context_no_save(uint8_t zone_index, float fit_temp_c, float fit_ambient_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    /* mirrors the real setter: a stored loss model needs its anchor inside its own range */
    if (!zone_loss_fit_temp_ok(s_writes[zone_index].loss_source, s_writes[zone_index].loss_t_amb_c,
                               s_writes[zone_index].loss_t_hi_c, fit_temp_c)) return false;
    s_writes[zone_index].set_model_fit_context_called = true;
    s_writes[zone_index].model_fit_temp_c = fit_temp_c;
    s_writes[zone_index].model_fit_ambient_c = fit_ambient_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_coil_power_w(uint8_t zone_index, float power_w)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_coil_power_w_called = true;
    s_writes[zone_index].coil_power_w = power_w;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_coil_power_w_no_save(uint8_t zone_index, float power_w)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_coil_power_w_called = true;
    s_writes[zone_index].coil_power_w = power_w;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_autotune_baseline_k_dc(uint8_t zone_index, float k_dc)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_autotune_baseline_k_dc_called = true;
    s_writes[zone_index].autotune_baseline_k_dc = k_dc;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_autotune_baseline_k_dc_no_save(uint8_t zone_index, float k_dc)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_autotune_baseline_k_dc_called = true;
    s_writes[zone_index].autotune_baseline_k_dc = k_dc;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_adaptive_tune_enabled(uint8_t zone_index, bool enabled)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_adaptive_tune_enabled_called = true;
    s_writes[zone_index].adaptive_tune_enabled = enabled;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_adaptive_tune_enabled_no_save(uint8_t zone_index, bool enabled)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_adaptive_tune_enabled_called = true;
    s_writes[zone_index].adaptive_tune_enabled = enabled;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_tuning_quality(uint8_t zone_index, const zone_tuning_quality_t *q)
{
    if (!q || zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_tuning_quality_called = true;
    s_writes[zone_index].tuning_quality = *q;
    s_writes[zone_index].tuning_seq++;
    /* Also feed test_profile_feasibility.c's storage -- that file owns the
     * one zones_config_get_tuning_quality() definition in this binary (see
     * this file's forward-declared hook above), so a test seeding a zone's
     * tuning quality before calling run_export() needs the GETTER to answer
     * with it too, not just this observability copy. */
    test_stub_zones_set_full_tuning_quality(zone_index, q);
    g_total_write_calls++;
    return true;
}
bool zones_config_reinstate_tuning_quality_no_save(uint8_t zone_index)
{
    zone_tuning_quality_t cur;
    if (zone_index >= STUB_ZONE_COUNT || !zones_config_get_tuning_quality(zone_index, &cur)) return false;
    cur.valid = true; /* no seq bump, no other field touched -- mirrors the real accessor */
    test_stub_zones_set_full_tuning_quality(zone_index, &cur);
    return true;
}
bool zones_config_set_tuning_quality_no_save(uint8_t zone_index, const zone_tuning_quality_t *q)
{
    if (!q || zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_tuning_quality_called = true;
    s_writes[zone_index].tuning_quality = *q;
    s_writes[zone_index].tuning_seq++;
    /* Also feed test_profile_feasibility.c's storage -- that file owns the
     * one zones_config_get_tuning_quality() definition in this binary (see
     * this file's forward-declared hook above), so a test seeding a zone's
     * tuning quality before calling run_export() needs the GETTER to answer
     * with it too, not just this observability copy. */
    test_stub_zones_set_full_tuning_quality(zone_index, q);
    g_total_write_calls++;
    return true;
}
bool zones_config_set_failsafe_state(uint8_t zone_index, bool on_state)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_failsafe_state_called = true;
    s_writes[zone_index].failsafe_state = on_state;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_failsafe_state_no_save(uint8_t zone_index, bool on_state)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_failsafe_state_called = true;
    s_writes[zone_index].failsafe_state = on_state;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_hyst_c(uint8_t zone_index, float hyst_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_hyst_c_called = true;
    s_writes[zone_index].hyst_c = hyst_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_hyst_c_no_save(uint8_t zone_index, float hyst_c)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_hyst_c_called = true;
    s_writes[zone_index].hyst_c = hyst_c;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_min_on_s(uint8_t zone_index, uint16_t min_on_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_min_on_s_called = true;
    s_writes[zone_index].min_on_s = min_on_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_min_on_s_no_save(uint8_t zone_index, uint16_t min_on_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_min_on_s_called = true;
    s_writes[zone_index].min_on_s = min_on_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_min_off_s(uint8_t zone_index, uint16_t min_off_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_min_off_s_called = true;
    s_writes[zone_index].min_off_s = min_off_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_min_off_s_no_save(uint8_t zone_index, uint16_t min_off_s)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_min_off_s_called = true;
    s_writes[zone_index].min_off_s = min_off_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_timing_profile_index(uint8_t zone_index, uint8_t index)
{
    if (zone_index >= STUB_ZONE_COUNT || index >= s_timing_profile_count) return false;
    s_writes[zone_index].set_timing_profile_index_called = true;
    s_writes[zone_index].timing_profile_index = index;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_timing_profile_index_no_save(uint8_t zone_index, uint8_t index)
{
    if (zone_index >= STUB_ZONE_COUNT || index >= s_timing_profile_count) return false;
    s_writes[zone_index].set_timing_profile_index_called = true;
    s_writes[zone_index].timing_profile_index = index;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_timing_profile_raw(uint8_t profile_index, const char *name,
                                         float progress_duty_min, float progress_window_s,
                                         float drift_hysteresis_c, float frozen_eps_c,
                                         float cross_zone_period_s, float bangbang_hysteresis_c,
                                         float cooling_limited_margin_c, float cooling_limited_hold_s,
                                         float ramp_lock_band_c)
{
    if (!name || profile_index > s_timing_profile_count || profile_index >= STUB_ZONE_COUNT) return false;
    timing_profile_write_t *tp = &s_timing_profiles[profile_index];
    strncpy(tp->name, name, sizeof(tp->name) - 1);
    tp->name[sizeof(tp->name) - 1] = '\0';
    tp->progress_duty_min = progress_duty_min;
    tp->progress_window_s = progress_window_s;
    tp->drift_hysteresis_c = drift_hysteresis_c;
    tp->frozen_eps_c = frozen_eps_c;
    tp->cross_zone_period_s = cross_zone_period_s;
    tp->bangbang_hysteresis_c = bangbang_hysteresis_c;
    tp->cooling_limited_margin_c = cooling_limited_margin_c;
    tp->cooling_limited_hold_s = cooling_limited_hold_s;
    tp->ramp_lock_band_c = ramp_lock_band_c;
    if (profile_index == s_timing_profile_count) {
        s_timing_profile_count = (uint8_t)(profile_index + 1);
    }
    s_set_timing_profile_raw_calls++;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_timing_profile_raw_no_save(uint8_t profile_index, const char *name,
                                         float progress_duty_min, float progress_window_s,
                                         float drift_hysteresis_c, float frozen_eps_c,
                                         float cross_zone_period_s, float bangbang_hysteresis_c,
                                         float cooling_limited_margin_c, float cooling_limited_hold_s,
                                         float ramp_lock_band_c)
{
    if (!name || profile_index > s_timing_profile_count || profile_index >= STUB_ZONE_COUNT) return false;
    timing_profile_write_t *tp = &s_timing_profiles[profile_index];
    strncpy(tp->name, name, sizeof(tp->name) - 1);
    tp->name[sizeof(tp->name) - 1] = '\0';
    tp->progress_duty_min = progress_duty_min;
    tp->progress_window_s = progress_window_s;
    tp->drift_hysteresis_c = drift_hysteresis_c;
    tp->frozen_eps_c = frozen_eps_c;
    tp->cross_zone_period_s = cross_zone_period_s;
    tp->bangbang_hysteresis_c = bangbang_hysteresis_c;
    tp->cooling_limited_margin_c = cooling_limited_margin_c;
    tp->cooling_limited_hold_s = cooling_limited_hold_s;
    tp->ramp_lock_band_c = ramp_lock_band_c;
    if (profile_index == s_timing_profile_count) {
        s_timing_profile_count = (uint8_t)(profile_index + 1);
    }
    s_set_timing_profile_raw_calls++;
    g_total_write_calls++;
    return true;
}
/* zone_normals_set() -- the owner's own named example (CT calibration),
 * a separate NVS store (zone_normals_cfg_t) from zone_cfg_t on real
 * firmware, but modeled here in the same s_writes[] table since this
 * stub file's only job is observing what backup_import_apply() commits,
 * not replicating the real store split. */
/* BACKUP-GAPS F7: a kiln configuration switch forgets the measured heater currents. */
static int s_normals_invalidate_calls;
bool zone_normals_invalidate_mask(uint8_t zone_mask)
{
    s_normals_invalidate_calls++;
    for (uint8_t zi = 0; zi < STUB_ZONE_COUNT; zi++) {
        if (zone_mask & (1u << zi)) {
            s_writes[zi].normal_current_measured = false;
            s_writes[zi].normal_current_a = 0.0f;
        }
    }
    return true;
}
int zone_normals_invalidate_calls_for_test(void) { return s_normals_invalidate_calls; }
/* AGEFW-1R3 M1: a different kiln deletes the element measurement (the real one deletes the file and posts the clear). */
static int s_ew_clear_calls;
esp_err_t element_watch_store_erase_for_reset(void) { s_ew_clear_calls++; return ESP_OK; }
int element_watch_clear_calls_for_test(void) { return s_ew_clear_calls; }
bool zone_normals_set(uint8_t zone_index, float amps)
{
    if (zone_index >= STUB_ZONE_COUNT) return false;
    s_writes[zone_index].set_normal_current_called = true;
    s_writes[zone_index].normal_current_a = amps;
    s_writes[zone_index].normal_current_measured = true;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_coupling(uint8_t zone_index, const float row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= STUB_ZONE_COUNT || !row) return false;
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        s_writes[zone_index].set_coupling_cell_called[j] = true;
        s_writes[zone_index].coupling_coeff[j] = row[j];
    }
    g_total_write_calls++;
    return true;
}
/* backup_import_apply() commits per-cell now -- see zone_write_t's own
 * comment for why this stub tracks a called-flag PER CELL. */
bool zones_config_set_coupling_cell(uint8_t zone_index, uint8_t neighbor_index, float coeff, float tau_s,
                                     float dead_time_s)
{
    if (zone_index >= STUB_ZONE_COUNT || neighbor_index >= MAX31856_CHANNEL_COUNT) return false;
    s_writes[zone_index].set_coupling_cell_called[neighbor_index] = true;
    s_writes[zone_index].coupling_coeff[neighbor_index] = coeff;
    s_writes[zone_index].coupling_tau_s[neighbor_index] = tau_s;
    s_writes[zone_index].coupling_dead_time_s[neighbor_index] = dead_time_s;
    g_total_write_calls++;
    return true;
}
bool zones_config_set_coupling_cell_no_save(uint8_t zone_index, uint8_t neighbor_index, float coeff, float tau_s,
                                     float dead_time_s)
{
    if (zone_index >= STUB_ZONE_COUNT || neighbor_index >= MAX31856_CHANNEL_COUNT) return false;
    s_writes[zone_index].set_coupling_cell_called[neighbor_index] = true;
    s_writes[zone_index].coupling_coeff[neighbor_index] = coeff;
    s_writes[zone_index].coupling_tau_s[neighbor_index] = tau_s;
    s_writes[zone_index].coupling_dead_time_s[neighbor_index] = dead_time_s;
    g_total_write_calls++;
    return true;
}
/* Faithful to zones_http.c's real (checked) zones_config_set_settings_source():
 * bounds, self-reference, AND the chain-walk against the LIVE (s_writes[])
 * config via the same shared zone_settings_source_chain_has_cycle() the real
 * setter uses -- not just bounds/self-reference like the sibling _unchecked
 * stub below. This is deliberately the STRICTER of the two doors: it exists
 * so a break-proof (or a future regression) that makes backup_http.c's
 * commit loop call this checked door instead of the _unchecked one shows up
 * as a real, chain-walk-driven refusal here too, the same way it would on
 * real hardware -- not silently pass because this stub used to write
 * unconditionally. */
bool zones_config_set_settings_source(uint8_t zone_index, uint8_t group, uint8_t settings_source)
{
    if (zone_index >= STUB_ZONE_COUNT || group >= SRC_GROUP_COUNT) return false;
    if (settings_source != ZONE_SETTINGS_SOURCE_CUSTOM && settings_source >= MAX31856_CHANNEL_COUNT) return false;
    if (settings_source == zone_index) return false;
    uint8_t probe[STUB_ZONE_COUNT];
    for (uint8_t i = 0; i < STUB_ZONE_COUNT; i++) {
        probe[i] = s_writes[i].settings_source[group];
    }
    probe[zone_index] = settings_source;
    uint8_t thermo_count = zones_config_get_thermo_count();
    if (zone_settings_source_chain_has_cycle(probe, zone_index, thermo_count)) return false;
    s_writes[zone_index].set_settings_source_called[group] = true;
    s_writes[zone_index].settings_source[group] = settings_source;
    g_total_write_calls++;
    return true;
}
/* Stub for zones_http.c's real zones_config_set_settings_source_unchecked()
 * (zones_http.h) -- backup_http.c's pass-2 commit loop calls THIS, not the
 * checked setter above, precisely BECAUSE it must not fail once pass 1 (the
 * zones_config_settings_source_import_has_cycle() call earlier in this same
 * commit loop) has already accepted the full proposed set: see
 * backup_http.c's comment on this call site for the concrete
 * half-applied-restore scenario the checked setter used to hit. Mirrors the
 * real function's semantics exactly -- bounds and self-reference only, no
 * chain-walk against s_writes[] -- so a test that removes/weakens the real
 * check would show up here as well if this stub regressed to match. */
bool zones_config_set_settings_source_unchecked(uint8_t zone_index, uint8_t group, uint8_t settings_source)
{
    if (zone_index >= STUB_ZONE_COUNT || group >= SRC_GROUP_COUNT) return false;
    if (settings_source != ZONE_SETTINGS_SOURCE_CUSTOM && settings_source >= MAX31856_CHANNEL_COUNT) return false;
    if (settings_source == zone_index) return false;
    s_writes[zone_index].set_settings_source_called[group] = true;
    s_writes[zone_index].settings_source[group] = settings_source;
    g_total_write_calls++;
    return true;
}

/* Item 3 (Opus review of 5672719): no-save counterpart, matching the real
 * accessor's split -- writes the value but does NOT count as a persisted
 * save; test_backup_import_settings_source_single_save_per_import() below
 * checks the pairing (a nvs-save stand-in counter, g_settings_source_save_calls)
 * increments exactly once per import regardless of zone/group count. */
/* opus review finding (LOW-MEDIUM), restore-on-failure test: lets a test
 * force this call to fail for one specific (zone, group) pair without
 * needing an input pass 1's own checks would already reject -- backup_import.c
 * must restore every zone's pre-import settings_source[] when THIS call
 * fails mid-batch, and the only way to prove that is to make a call fail
 * that pass 1 could not have caught (all real rejection paths below are
 * exactly the ones pass 1 already re-validates). Off (0xFF, no zone matches)
 * by default. */
static uint8_t s_force_fail_settings_source_zone = 0xFFu;
static uint8_t s_force_fail_settings_source_group = 0xFFu;

bool zones_config_set_settings_source_unchecked_no_save(uint8_t zone_index, uint8_t group, uint8_t settings_source)
{
    if (zone_index >= STUB_ZONE_COUNT || group >= SRC_GROUP_COUNT) return false;
    if (settings_source != ZONE_SETTINGS_SOURCE_CUSTOM && settings_source >= MAX31856_CHANNEL_COUNT) return false;
    if (settings_source == zone_index) return false;
    if (zone_index == s_force_fail_settings_source_zone && group == s_force_fail_settings_source_group) {
        return false;
    }
    s_writes[zone_index].set_settings_source_called[group] = true;
    s_writes[zone_index].settings_source[group] = settings_source;
    return true;
}

int g_settings_source_save_calls;

int g_tc_apply_calls;
bool g_force_save_fail; /* test hook: zones_config_save_now() fails */
void zones_config_apply_channel_tc_types(void) { g_tc_apply_calls++; }
/* OT-01: the live-zone J7 normaliser the restore runs over the full merged view before its save. */
int g_normalize_j7_calls;
bool g_normalize_j7_result; /* what the stubbed normaliser reports (live zone changed) */
int g_call_seq;             /* monotonic order stamp shared by the normaliser and save stubs */
int g_normalize_j7_seq;
int g_save_seq;
bool zones_config_normalize_tc_j7_no_save(void)
{
    g_normalize_j7_calls++;
    g_normalize_j7_seq = ++g_call_seq;
    return g_normalize_j7_result;
}
bool zones_config_save_now(void)
{
    g_save_seq = ++g_call_seq;
    g_settings_source_save_calls++;
    g_total_write_calls++;
    return !g_force_save_fail;
}

/* Batched-save follow-up (2026-09-28): backup_import.c now snapshots the
 * WHOLE live config once before its per-zone/timing-profile commit loop
 * (zones_config_get_full_copy()) and restores it wholesale
 * (zones_config_restore_snapshot_no_save()) if any setter in that loop
 * fails partway through, instead of the narrower per-field restore this
 * file used to model. The real functions (zones_config_accessors.c) copy a
 * live zones_cfg_t struct; this stub's "live config" is s_writes[]/
 * s_timing_profiles[]/s_timing_profile_count instead, so it snapshots THOSE
 * into a private static buffer rather than *out -- backup_import.c only
 * ever holds `out`/`snapshot` opaquely (declares a local zones_cfg_t,
 * passes its address to both calls, never reads or writes through it
 * itself), so a stub that never touches *out is exactly as faithful as one
 * that does, and sidesteps a real problem: zone_write_t alone is far larger
 * per zone than zones_cfg_t's real ~896 B ceiling once STUB_ZONE_COUNT
 * copies of it are included, so memcpy-ing this stub's state into a
 * zones_cfg_t-sized buffer would overflow it. Single static slot is
 * correct because backup_import.c only ever takes one snapshot per import
 * attempt and never nests a second one inside it (single in-flight
 * http_async_job, and this whole call sequence runs on that one job's own
 * task, synchronously, start to finish). */
typedef struct {
    zone_write_t writes[STUB_ZONE_COUNT];
    timing_profile_write_t timing_profiles[STUB_ZONE_COUNT];
    uint8_t timing_profile_count;
} test_zones_snapshot_t;
static test_zones_snapshot_t s_test_snapshot; /* see reset_stub_state()'s comment on why this is not cleared there */

void zones_config_get_full_copy(zones_cfg_t *out)
{
    (void)out;
    memcpy(s_test_snapshot.writes, s_writes, sizeof(s_writes));
    memcpy(s_test_snapshot.timing_profiles, s_timing_profiles, sizeof(s_timing_profiles));
    s_test_snapshot.timing_profile_count = s_timing_profile_count;
}

void zones_config_restore_snapshot_no_save(const zones_cfg_t *snapshot)
{
    (void)snapshot;
    memcpy(s_writes, s_test_snapshot.writes, sizeof(s_writes));
    memcpy(s_timing_profiles, s_test_snapshot.timing_profiles, sizeof(s_timing_profiles));
    s_timing_profile_count = s_test_snapshot.timing_profile_count;
}

/* Spare-relay aux ownership (docs/SPARE_RELAY_ONOFF_PLAN.md WP-2): backup_import.c checks the
 * post-batch zone relay masks against the enabled aux mask. zones_config_json.c is not linked into
 * this executable, so this settable stand-in plays the provider-backed accessor. */
static uint8_t g_fake_aux_enabled_mask = 0;
void zones_config_json_relay_label(uint8_t relay_1based, char *out, size_t cap)
{
    static const char *const k[] = {"K3/J8", "K5/J11", "K2/J4", "K1/J3"};
    snprintf(out, cap, "%s", (relay_1based >= 1 && relay_1based <= 4) ? k[relay_1based - 1] : "relay ?");
}
uint8_t zones_config_json_aux_enabled_mask(void)
{
    return g_fake_aux_enabled_mask;
}

/* relay_cycles fakes (relay_cycles.c is not linked into this executable): live counts, with the
 * real restore_all's monotonic clamp + ceiling check so backup_import's use of it is exercised. */
uint32_t g_fake_rc_counts[RELAY_CYCLES_COUNT];
int g_fake_rc_restore_calls;
bool g_fake_rc_restore_fail;

void relay_cycles_get_all(uint32_t *out)
{
    memcpy(out, g_fake_rc_counts, sizeof(g_fake_rc_counts));
}

bool relay_cycles_restore_all(const uint32_t counts[RELAY_CYCLES_COUNT], uint8_t allow_lower_mask,
                              relay_cycles_restore_result_t *out_result)
{
    (void)out_result;
    g_fake_rc_restore_calls++;
    if (counts == NULL || g_fake_rc_restore_fail) {
        return false;
    }
    for (unsigned i = 0; i < RELAY_CYCLES_COUNT; i++) {
        if (counts[i] > RELAY_CYCLES_RESTORE_MAX_COUNT) {
            return false;
        }
    }
    for (unsigned i = 0; i < RELAY_CYCLES_COUNT; i++) {
        if (counts[i] >= g_fake_rc_counts[i] || (allow_lower_mask & (1u << i))) {
            g_fake_rc_counts[i] = counts[i];
        }
    }
    return true;
}

/* zones_config_push_relay_type() -- zones_http_internal.h declares this
 * (relay_cycles_set_type() push-out, defined for real in
 * zones_config_store.c); backup_import.c now calls it itself, once per
 * zone whose relay_type actually changed, only AFTER the single batched
 * zones_config_save_now() above succeeds (see backup_import.c's
 * relay_type_changed[] comment). Recorded per-zone plus a total count so
 * a host test can assert it fires exactly once per changed zone and never
 * before the save. */
bool s_relay_type_pushed[STUB_ZONE_COUNT];
int g_relay_type_push_calls;

void zones_config_push_relay_type(uint8_t zone_index)
{
    if (zone_index >= STUB_ZONE_COUNT) {
        return;
    }
    s_relay_type_pushed[zone_index] = true;
    g_relay_type_push_calls++;
}
/* Stub for zones_http.c's real zones_config_settings_source_import_has_cycle()
 * (zones_http.h) -- backup_http.c's pass-1 cross-entry cycle check calls
 * this. Used to be a hand-maintained re-implementation of the chain-walk
 * (found by 2026-08-31 opus review: it could drift from, or simply be wrong
 * relative to, the shipped algorithm with nothing here noticing -- both
 * backup-import cycle tests passed identically with the shipped check
 * deleted). Now calls zone_settings_source_chain_import_has_cycle() from
 * zone_settings_source_chain.h, the SAME shared code zones_http.c's real
 * implementation calls -- this stub's only remaining job is adapting this
 * file's own s_writes[]/zones_config_get_thermo_count() state into that
 * shared function's plain-array calling convention. */
bool zones_config_settings_source_import_has_cycle(uint8_t group,
                                                    const bool has_override[MAX31856_CHANNEL_COUNT],
                                                    const uint8_t override_source[MAX31856_CHANNEL_COUNT],
                                                    uint8_t thermo_count, uint8_t *out_cycle_zone)
{
    if (group >= SRC_GROUP_COUNT) return true;
    uint8_t chain[STUB_ZONE_COUNT];
    for (uint8_t i = 0; i < STUB_ZONE_COUNT; i++) {
        chain[i] = s_writes[i].settings_source[group];
    }

    return zone_settings_source_chain_import_has_cycle(chain, has_override, override_source, thermo_count,
                                                        zones_config_get_thermo_count(), out_cycle_zone);
}

bool zones_config_set_safety_tc_type(uint8_t tc_type)
{
    s_safety_tc_set = true;
    s_safety_tc_type = tc_type;
    g_total_write_calls++;
    return true;
}

// ---- profiles_http.h stubs -------------------------------------------------

// Export-side control: backup_export_get_handler() reads every profile slot
// through this getter. Every earlier test in this file only ever drives
// backup_import_apply(), which never calls it -- "false for every id" was
// fine for them. The export tests below need at least one real slot to
// answer, so this is now driven by the small settable table declared above
// (s_profile_present/s_profile_slots) rather than a flat refusal;
// reset_stub_state() clears it back to "nothing saved" so import-only tests
// are unaffected.
static void test_stub_profiles_set(uint8_t id, const profile_t *p)
{
    if (id >= PROFILES_MAX_COUNT) {
        return;
    }
    s_profile_present[id] = true;
    s_profile_slots[id] = *p;
}

bool profiles_http_get(uint8_t id, profile_t *out)
{
    if (id >= PROFILES_MAX_COUNT || !s_profile_present[id]) {
        return false;
    }
    if (out) *out = s_profile_slots[id];
    return true;
}

// PROFILESFX11: backup_import.c's pass 1 reads the real rev-unknown marks; this file stubs profiles_http.c, so it
// owns the array (extern in profiles_http_internal.h).
bool s_profile_rev_unknown[PROFILES_MAX_COUNT];

bool profiles_http_save(uint8_t requested_id, const profile_t *candidate, uint8_t *out_id,
                        uint8_t *out_warning_count, char *err_msg, size_t err_cap)
{
    char local_err[160];
    if (err_msg == NULL || err_cap == 0) {
        err_msg = local_err;
        err_cap = sizeof(local_err);
    }
    for (uint8_t si = 0; si < candidate->segment_count; si++) {
        if (candidate->segments[si].seg_kind == PROFILE_SEG_KIND_RELAY_IO &&
            !validate_io_segment(&candidate->segments[si], (uint8_t)(si + 1u), err_msg, err_cap)) {
            g_profile_save_refusals++;
            return false;
        }
    }
    if (!validate_on_off_rules(candidate, err_msg, err_cap)) {
        g_profile_save_refusals++;
        return false;
    }
    g_profile_save_calls++;
    g_total_write_calls++;
    uint8_t id = (requested_id < PROFILES_MAX_COUNT) ? requested_id : 0;
    g_last_saved_profile_id = id;
    g_last_saved_profile = *candidate;
    if (out_id) *out_id = id;
    if (out_warning_count) *out_warning_count = 0;
    return true;
}

/* BACKUP-GAPS F6: favourite profiles. */
static profiles_slot_bitmap_t s_fav_user_stub;
static uint32_t s_fav_builtin_stub;
static int s_fav_set_masks_calls;
static bool s_fav_set_masks_fail;
bool profiles_slot_used(uint8_t id) { return id < PROFILES_MAX_COUNT && s_profile_present[id]; }
bool profiles_favorites_is(uint8_t id)
{
    if (id < PROFILES_MAX_COUNT) {
        return profiles_slot_bitmap_test(&s_fav_user_stub, id);
    }
    return id >= PROFILE_BUILTIN_ID_BASE && id < PROFILE_BUILTIN_ID_BASE + 32 && (s_fav_builtin_stub & (1u << (id - PROFILE_BUILTIN_ID_BASE))) != 0;
}
esp_err_t profiles_favorites_set_masks(const profiles_slot_bitmap_t *user, uint32_t builtin)
{
    s_fav_user_stub = *user;
    s_fav_builtin_stub = builtin;
    s_fav_set_masks_calls++;
    return s_fav_set_masks_fail ? ESP_FAIL : ESP_OK;
}

/* The restore save: same recording as profiles_http_save() above, but only the checks that do not depend on today's settings. */
bool profiles_http_save_restore(uint8_t requested_id, const profile_t *candidate, uint8_t *out_id, uint8_t *out_warning_count,
                                char *err_msg, size_t err_cap)
{
    static const profile_validate_state_t k_lenient = { .lenient = true };
    char local_err[160];
    if (err_msg == NULL || err_cap == 0) {
        err_msg = local_err;
        err_cap = sizeof(local_err);
    }
    for (uint8_t si = 0; si < candidate->segment_count; si++) {
        if (candidate->segments[si].seg_kind == PROFILE_SEG_KIND_RELAY_IO &&
            !validate_io_segment_in_state(&candidate->segments[si], (uint8_t)(si + 1u), &k_lenient, err_msg, err_cap)) {
            g_profile_save_refusals++;
            return false;
        }
    }
    if (!validate_on_off_rules_in_state(candidate, &k_lenient, err_msg, err_cap)) {
        g_profile_save_refusals++;
        return false;
    }
    g_profile_restore_saves++;
    g_profile_save_calls++;
    g_total_write_calls++;
    uint8_t id = (requested_id < PROFILES_MAX_COUNT) ? requested_id : 0;
    g_last_saved_profile_id = id;
    g_last_saved_profile = *candidate;
    if (out_id) *out_id = id;
    if (out_warning_count) *out_warning_count = 0;
    return true;
}

static int g_profile_delete_calls;
bool profiles_http_delete(uint8_t id)
{
    (void)id;
    g_profile_delete_calls++;
    return false;
}

void profiles_http_get_bounds(float *out_target_c_min, float *out_target_c_max, float *out_ramp_c_per_hr_min,
                              float *out_ramp_c_per_hr_max, uint32_t *out_dwell_min_max)
{
    if (out_target_c_min) *out_target_c_min = 0.0f;
    if (out_target_c_max) *out_target_c_max = 1400.0f;
    if (out_ramp_c_per_hr_min) *out_ramp_c_per_hr_min = 0.0f;
    if (out_ramp_c_per_hr_max) *out_ramp_c_per_hr_max = 1000.0f;
    if (out_dwell_min_max) *out_dwell_min_max = 600;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

static void test_malformed_body_writes_nothing(void)
{
    TEST_SECTION("backup_import_apply -- malformed/truncated body writes nothing");
    reset_stub_state();

    char err[160];
    bool ok = test_backup_import_apply("{", err, sizeof(err));

    TEST_CHECK(!ok, "a truncated/malformed body must be refused, not crash or silently accept");
    TEST_CHECK(g_total_write_calls == 0, "no setter may run when the body cannot even be parsed for \"kind\"");
    TEST_CHECK(g_profile_save_calls == 0, "no profile may be saved either");
}

// Review fix, 2026-09-25: the mode-gate check used to live INSIDE
// backup_import_apply() (a sentinel-prefixed err_msg,
// "MODE_GATE_REFUSED:", that backup_import_post_handler() stripped before
// sending a 409). It has since moved to the top of
// backup_import_post_handler() itself, ahead of ota_http_check_interlocks(),
// so the dead-code ordering bug found in review (mode gate answering AFTER
// the OTA interlock, never reached) is fixed the same way as
// zones_http_post.c's. backup_import_apply() no longer contains any
// mode-gate logic at all -- the old test here (asserting the sentinel
// prefix) tested code that no longer exists and has been removed.
//
// Task 1c (docs/SYSTEM_MODE_GATE.md known test gaps): the handler-level
// harness this comment used to say was out of scope now exists, following
// test_zones_http.c's run_zones_post() pattern exactly -- a staged
// httpd_req_t driving the real backup_import_post_handler() (#included above)
// directly, with content_len=0 for every test below since all three prove a
// refusal that happens before the handler ever reads the body.
static esp_err_t run_backup_import_post(void)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = 0;
    return backup_import_post_handler(&req);
}

static void reset_backup_import_post_stubs(void)
{
    s_test_profile_running_for_mode_gate = false;
    s_test_autotune_running_for_mode_gate = false;
    g_stub_ota_interlock_result = OTA_INTERLOCK_OK;
    g_stub_ota_interlock_reason[0] = '\0';
    g_stub_ota_interlock_call_count = 0;
    g_stub_ota_last_refusal_reason[0] = '\0';
    s_post_last_status[0] = '\0';
    s_post_last_body[0] = '\0';
    g_stub_drain_calls = 0;
}

// Proves the ordering fix itself, not just its presence in the source: the
// mode gate must refuse and return BEFORE ota_http_check_interlocks() is ever
// called, same convention as
// test_zones_post_refused_by_mode_gate_before_interlock() in test_zones_http.c.
static void test_backup_import_post_refused_by_mode_gate_before_interlock(void)
{
    TEST_SECTION("backup_import_post_handler -- system_mode_gate refuses BEFORE "
                 "ota_http_check_interlocks() is even called, while profile_executor "
                 "reports RUNNING");
    reset_backup_import_post_stubs();
    s_test_profile_running_for_mode_gate = true;

    esp_err_t err = run_backup_import_post();

    TEST_CHECK(err == ESP_OK, "backup_import_post_handler must always return ESP_OK");
    TEST_CHECK(g_stub_ota_interlock_call_count == 0,
              "ota_http_check_interlocks() must never be reached once system_mode_gate has already refused");
    TEST_CHECK(strncmp(s_post_last_status, "409", 3) == 0,
              "the refusal must be the mode gate's own 409, not some other early exit");
    // Every later test in this combined executable shares these stubs
    // (kiln_cfg_store_delete()/save_current() consult the same
    // ota_http_check_interlocks() stub), so leave them at their defaults.
    reset_backup_import_post_stubs();
}

/* HTTP audit group A findings 1-4. */
static bool backup_zone_refused(const char *entry_tail, const char *needle)
{
    char body[1024];
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":0,%s}]}", entry_tail);
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    if (ok || g_total_write_calls != 0) {
        return false;
    }
    return needle == NULL || strstr(err, needle) != NULL;
}

static void test_group_a_pass1_range_checks(void)
{
    TEST_SECTION("backup_import_apply -- non-finite/over-ceiling gains and tuning fields refuse in pass 1");
    reset_stub_state();
    TEST_CHECK(backup_zone_refused("\"pid_kp\":1e300,\"pid_ki\":0,\"pid_kd\":0", "gain ceiling"), "kp 1e300 refused");
    TEST_CHECK(backup_zone_refused("\"pid_kp\":1001,\"pid_ki\":0,\"pid_kd\":0", "gain ceiling"), "kp > max refused");
    TEST_CHECK(backup_zone_refused("\"pid_kp\":1,\"pid_ki\":1001,\"pid_kd\":0", "gain ceiling"), "ki > max refused");
    TEST_CHECK(backup_zone_refused("\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":2000000", "gain ceiling"), "kd > max refused");
    const char *tv = "\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"tuning_valid\":1,\"tuning_settled\":1,"
                     "\"tuning_extrapolation_converged\":1,\"tuning_tau_consistent\":1,";
    char tail[600];
    snprintf(tail, sizeof(tail), "%s\"tuning_method\":256,\"tuning_rule\":0,\"tuning_baseline_c\":20,"
             "\"tuning_step_ambient_c\":20,\"tuning_raw_rise_c\":5,\"tuning_rise_inf_c\":6", tv);
    TEST_CHECK(backup_zone_refused(tail, "tuning_*"), "tuning_method 256 refused (no uint8 wrap)");
    snprintf(tail, sizeof(tail), "%s\"tuning_method\":0,\"tuning_rule\":4,\"tuning_baseline_c\":20,"
             "\"tuning_step_ambient_c\":20,\"tuning_raw_rise_c\":5,\"tuning_rise_inf_c\":6", tv);
    TEST_CHECK(backup_zone_refused(tail, "tuning_*"), "tuning_rule 4 refused");
    snprintf(tail, sizeof(tail), "%s\"tuning_method\":0,\"tuning_rule\":0,\"tuning_baseline_c\":1e300,"
             "\"tuning_step_ambient_c\":20,\"tuning_raw_rise_c\":5,\"tuning_rise_inf_c\":6", tv);
    TEST_CHECK(backup_zone_refused(tail, "tuning_*"), "tuning_baseline_c 1e300 refused");
    snprintf(tail, sizeof(tail), "%s\"tuning_method\":0,\"tuning_rule\":0,\"tuning_baseline_c\":20,"
             "\"tuning_step_ambient_c\":20,\"tuning_raw_rise_c\":5,\"tuning_rise_inf_c\":1e39", tv);
    TEST_CHECK(backup_zone_refused(tail, "tuning_*"), "tuning_rise_inf_c beyond float range refused");
    TEST_CHECK(backup_zone_refused("\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"model_fit_temp_c\":1e300,"
                                   "\"model_fit_ambient_c\":20", "model fit"), "model_fit_temp_c 1e300 refused");
    TEST_CHECK(backup_zone_refused("\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"model_fit_temp_c\":500,"
                                   "\"model_fit_ambient_c\":5000", "model fit"), "model_fit_ambient_c 5000 refused");
    /* C3: a loss model needs a fit temperature inside [ambient + 5, loss_t_hi_c], refused in pass 1 (the commit cannot fail). */
    const char *loss = "\"loss_source\":1,\"loss_alpha\":0.0002,\"loss_beta\":1e-13,\"loss_t_amb_c\":20,"
                       "\"loss_t_lo_c\":300,\"loss_t_hi_c\":1100";
    char lt[700];
    snprintf(lt, sizeof(lt), "\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,%s", loss);
    TEST_CHECK(backup_zone_refused(lt, "model_fit_temp_c"), "a loss model with no model fit context is refused");
    snprintf(lt, sizeof(lt), "\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"model_fit_temp_c\":1200,\"model_fit_ambient_c\":20,%s", loss);
    TEST_CHECK(backup_zone_refused(lt, "model_fit_temp_c"), "a loss model whose fit temperature is above loss_t_hi_c is refused");
}

static void test_group_a_prefs_bool_exact(void)
{
    TEST_SECTION("backup_prefs_bool -- exact match only");
    bool b = false;
    TEST_CHECK(!backup_prefs_bool("trueXYZ,", &b), "trueXYZ refused");
    TEST_CHECK(!backup_prefs_bool("falsey", &b), "falsey refused");
    TEST_CHECK(backup_prefs_bool("true}", &b) && b, "true accepted");
    TEST_CHECK(backup_prefs_bool("false,", &b) && !b, "false accepted");
}

static void test_kiln_cfg_json_field_bool_exact(void)
{
    TEST_SECTION("kiln_cfg_json_field_bool -- exact true/false only (is_active, enabled)");
    bool b = false;
    TEST_CHECK(!kiln_cfg_json_field_bool("{\"is_active\": trueXYZ}", "is_active", &b), "trueXYZ is not true");
    TEST_CHECK(!kiln_cfg_json_field_bool("{\"enabled\":falsey}", "enabled", &b), "falsey is not false");
    TEST_CHECK(kiln_cfg_json_field_bool("{\"is_active\": true}", "is_active", &b) && b, "true accepted");
    TEST_CHECK(kiln_cfg_json_field_bool("{\"enabled\":false,\"x\":1}", "enabled", &b) && !b, "false accepted");
}

static const char *s_hdr_dry = NULL, *s_hdr_mode = NULL, *s_hdr_ack = NULL;
static bool s_hdr_dry_trunc = false, s_hdr_mode_trunc = false, s_hdr_ack_trunc = false;
extern esp_err_t (*g_test_get_hdr_hook)(const char *field, char *val, size_t val_size);
static esp_err_t test_hdr_hook(const char *field, char *val, size_t n)
{
    const char *v = NULL;
    bool trunc = false;
    if (strcmp(field, "X-Kiln-Config-Dry-Run") == 0) {
        v = s_hdr_dry; trunc = s_hdr_dry_trunc;
    } else if (strcmp(field, "X-Kiln-Config-Mode") == 0) {
        v = s_hdr_mode; trunc = s_hdr_mode_trunc;
    } else if (strcmp(field, "X-Kiln-Config-Ack-Delete") == 0) {
        v = s_hdr_ack; trunc = s_hdr_ack_trunc;
    }
    if (!v) {
        return ESP_ERR_NOT_FOUND;
    }
    snprintf(val, n, "%s", v);
    return trunc ? ESP_ERR_HTTPD_RESULT_TRUNC : ESP_OK;
}

static bool header_case_refused_400(void)
{
    reset_backup_import_post_stubs();
    g_total_write_calls = 0;
    s_send_last_err_msg[0] = 0;
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = 10;
    g_test_get_hdr_hook = test_hdr_hook;
    esp_err_t err = backup_import_post_handler(&req);
    g_test_get_hdr_hook = NULL;
    bool r = err == ESP_OK && strncmp(s_send_last_err_msg, "X-Kiln-Config-", 14) == 0 &&
             g_total_write_calls == 0;
    s_hdr_dry = s_hdr_mode = s_hdr_ack = NULL;
    s_hdr_dry_trunc = s_hdr_mode_trunc = s_hdr_ack_trunc = false;
    reset_backup_import_post_stubs();
    return r;
}

// RS-02: a refusal sent before the body is read must drain the body (else the close carries
// unread RX data, lwIP sends RST, and a Windows client sees WinError 10054 instead of the status).
static void test_backup_import_post_refusals_drain_unread_body(void)
{
    TEST_SECTION("RS-02: backup_import_post_handler drains the unread body after an early refusal");
    httpd_req_t req;

    reset_backup_import_post_stubs();
    s_test_profile_running_for_mode_gate = true;
    memset(&req, 0, sizeof(req));
    req.content_len = 23000;
    esp_err_t err = backup_import_post_handler(&req);
    TEST_CHECK(err == ESP_OK && strncmp(s_post_last_status, "409", 3) == 0, "mode-gate 409 still sent");
    TEST_CHECK(g_stub_drain_calls == 1, "mode-gate refusal drains the 23 KB body");

    reset_backup_import_post_stubs();
    g_stub_ota_interlock_result = OTA_INTERLOCK_REFUSED;
    req.content_len = 23000;
    err = backup_import_post_handler(&req);
    TEST_CHECK(err == ESP_OK && g_stub_drain_calls == 1, "interlock refusal drains the body");

    reset_backup_import_post_stubs();
    s_hdr_dry = "x";
    req.content_len = 23000;
    g_test_get_hdr_hook = test_hdr_hook;
    err = backup_import_post_handler(&req);
    g_test_get_hdr_hook = NULL;
    s_hdr_dry = NULL;
    TEST_CHECK(err == ESP_OK && g_stub_drain_calls == 1, "bad-header 400 drains the body");

    reset_backup_import_post_stubs();
    s_test_profile_running_for_mode_gate = true;
    req.content_len = BACKUP_BODY_MAX + 1;
    err = backup_import_post_handler(&req);
    TEST_CHECK(err == ESP_FAIL && g_stub_drain_calls == 0, "an oversized body is not drained: httpd closes instead");

    reset_backup_import_post_stubs();
    s_test_profile_running_for_mode_gate = true;
    req.content_len = 0;
    err = backup_import_post_handler(&req);
    TEST_CHECK(err == ESP_OK && g_stub_drain_calls == 0, "no body: nothing to drain");
    reset_backup_import_post_stubs();
}

static void test_group_a_header_fail_closed(void)
{
    TEST_SECTION("backup_import_post_handler -- Dry-Run/Mode/Ack-Delete headers fail closed");
    s_hdr_dry = "1234567"; s_hdr_dry_trunc = true;
    TEST_CHECK(header_case_refused_400(), "truncated Dry-Run header refused 400, nothing written");
    s_hdr_dry = "yes";
    TEST_CHECK(header_case_refused_400(), "Dry-Run value other than 1/0 refused 400");
    s_hdr_mode = "mirrorx"; s_hdr_mode_trunc = true;
    TEST_CHECK(header_case_refused_400(), "truncated Mode header refused 400 (no merge fallback)");
    s_hdr_ack = "123456789012345"; s_hdr_ack_trunc = true;
    TEST_CHECK(header_case_refused_400(), "truncated Ack-Delete header refused 400");
}

// Proves the interlock IS reached once the mode gate passes (so the fix
// didn't just move the dead-code problem one level down).
static void test_backup_import_post_refused_by_interlock_after_mode_gate_passes(void)
{
    TEST_SECTION("backup_import_post_handler -- ota_http_check_interlocks() is reached and can "
                 "still refuse once the mode gate itself passes");
    reset_backup_import_post_stubs();
    g_stub_ota_interlock_result = OTA_INTERLOCK_REFUSED;

    esp_err_t err = run_backup_import_post();

    TEST_CHECK(err == ESP_OK, "backup_import_post_handler must always return ESP_OK");
    TEST_CHECK(g_stub_ota_interlock_call_count == 1, "the interlock must be reached once the gate passes");
    // Must not leak OTA_INTERLOCK_REFUSED into later suites: kiln_cfg_store's
    // delete/save paths call this same stub and would refuse every later
    // slot operation (43 setup failures in the kiln_configs tests below).
    reset_backup_import_post_stubs();
}

// Backup/sweep review follow-up 1 (2026-09-28): backup_import.c never wrote
// a zone-current-sweep-specific check of its own -- it reuses
// ota_http_check_interlocks(), which already refuses unconditionally
// (ota_http.c's own "B2, opus review 2026-08-27" check, ahead of every other
// precondition in that function) whenever zones_current_sweep_is_active()
// is true, with the reason "a zone current sweep is running". Since this
// file's own ota_http_check_interlocks() stub is a total pass-through (any
// result/reason it's told to report, it reports), this test documents that
// wiring rather than re-deriving ota_http.c's own sweep logic (already
// covered end-to-end, with the real function, by test_ota_http.c's
// s_test_sweep_active tests): the exact reason a live sweep produces flows
// through backup_import_post_handler() unmodified and un-swallowed, at the
// same call site test_backup_import_post_refused_by_interlock_after_mode_
// gate_passes() above already proves is reached once the mode gate passes.
static void test_backup_import_post_refused_by_sweep_reason_via_interlock(void)
{
    TEST_SECTION("backup_import_post_handler -- a zone current sweep's own interlock reason "
                 "passes through unmodified");
    reset_backup_import_post_stubs();
    g_stub_ota_interlock_result = OTA_INTERLOCK_REFUSED;
    snprintf(g_stub_ota_interlock_reason, sizeof(g_stub_ota_interlock_reason), "a zone current sweep is running");

    esp_err_t err = run_backup_import_post();

    TEST_CHECK(err == ESP_OK, "backup_import_post_handler must always return ESP_OK");
    TEST_CHECK(g_stub_ota_interlock_call_count == 1, "the interlock (which owns the sweep check) is reached");
    TEST_CHECK(strcmp(g_stub_ota_last_refusal_reason, "a zone current sweep is running") == 0,
              "the sweep's own reason reaches the refusal sender unmodified");
    reset_backup_import_post_stubs();
}

// A4 review (2026-09-28): backup_import_job() runs on the async task after
// httpd_worker's own mode-gate/interlock checks, so a firing started in
// between must still be refused before anything is written. Drives the
// static job body directly (this file #includes backup_import.c) with a real
// body fed through the httpd_req_recv() stub.
static const char *k_job_body =
    "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
    "\"zones\":[{\"index\":0,\"pid_kp\":2,\"pid_ki\":0,\"pid_kd\":0}]}";

static void run_backup_import_job_with_body_mode(const char *body, kiln_cfg_restore_mode_t mode)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    backup_import_job_ctx_t *ctx = malloc(sizeof(*ctx));
    TEST_CHECK(ctx != NULL, "ctx allocation");
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->mode = mode;
    ctx->ack_delete_count = -1;
    ctx->content_len = strlen(body);
    s_recv_feed = body;
    s_recv_feed_off = 0;
    backup_import_job(&req, ctx); /* frees ctx */
    s_recv_feed = NULL;
    s_recv_feed_off = 0;
}

static void run_backup_import_job_with_body(const char *body)
{
    run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
}

static void test_backup_import_job_rechecks_mode_gate_before_writing(void)
{
    TEST_SECTION("backup_import_job -- a firing that started after the handler's checks is "
                 "refused by the job's own re-check, before any write");
    reset_stub_state();
    reset_backup_import_post_stubs();

    /* Positive control: with nothing running the same body DOES write, so
     * the refusal below is not vacuous. */
    g_total_write_calls = 0;
    run_backup_import_job_with_body(k_job_body);
    TEST_CHECK(g_total_write_calls > 0, "control: the job reaches backup_import_apply() and writes");

    reset_stub_state();
    reset_backup_import_post_stubs();
    s_test_profile_running_for_mode_gate = true;
    g_total_write_calls = 0;
    run_backup_import_job_with_body(k_job_body);
    TEST_CHECK(strncmp(s_post_last_status, "409", 3) == 0, "the job's re-check sends the mode gate's 409");
    TEST_CHECK(g_total_write_calls == 0, "nothing written once the re-check refuses");
    TEST_CHECK(g_stub_ota_interlock_call_count == 0, "mode gate refuses before the interlock, same order");

    reset_backup_import_post_stubs();
    g_stub_ota_interlock_result = OTA_INTERLOCK_REFUSED;
    g_total_write_calls = 0;
    run_backup_import_job_with_body(k_job_body);
    TEST_CHECK(g_stub_ota_interlock_call_count == 1, "the job re-runs the interlock");
    TEST_CHECK(g_total_write_calls == 0, "nothing written once the interlock re-check refuses");

    reset_backup_import_post_stubs();
    reset_stub_state();
}

// A4 review follow-up A (2026-09-28): backup_import_restore_in_flight() must
// read false before/after the job and (observably) true while it runs, so
// profile_executor_run()/autotune_begin_run_locked() can refuse a start that
// lands during the commit pass. The relay_authority_heat_run_active() stub
// samples it at the job-side re-check (it must already be set there), and
// this checks it is false before and false again after the job returns
// (every exit path clears it).
static void test_backup_import_job_clears_restore_in_flight_flag(void)
{
    TEST_SECTION("backup_import_job -- restore_in_flight flag is false before and after the job runs");
    reset_stub_state();
    reset_backup_import_post_stubs();

    TEST_CHECK(!backup_import_restore_in_flight(), "flag starts clear");
    s_test_restore_flag_seen_set_at_heat_read = false;
    run_backup_import_job_with_body(k_job_body);
    TEST_CHECK(s_test_restore_flag_seen_set_at_heat_read,
               "flag is already set when the job's re-check reads the heat claim");
    TEST_CHECK(!backup_import_restore_in_flight(), "flag is cleared once the job returns (success path)");

    /* Same check on a refused-by-recheck exit path -- an early return out of
     * backup_import_job_inner() must still clear it. */
    s_test_profile_running_for_mode_gate = true;
    run_backup_import_job_with_body(k_job_body);
    TEST_CHECK(!backup_import_restore_in_flight(), "flag is cleared even when the job's re-check refuses");
    s_test_profile_running_for_mode_gate = false;

    reset_backup_import_post_stubs();
    reset_stub_state();
}

// Same reused wiring, at the job's TOCTOU re-check point: a sweep that
// starts after the handler's own checks but before the job's re-check must
// still be caught, same as the firing/autotune case
// test_backup_import_job_rechecks_mode_gate_before_writing() already proves.
// Ordering note: backup_import_job() sets s_backup_restore_in_flight BEFORE
// this re-check reads zones_current_sweep_is_active(). That is only half of
// the race closure: zones_current_sweep_start() must likewise publish
// s_sweep.active BEFORE its own post-claim re-read of the flag -- proven by
// test_zones_current_sweep_start_restore_in_flight_refused_during_refetch()
// in test_zones_http.c.
static void test_backup_import_job_recheck_refused_by_sweep_reason_via_interlock(void)
{
    TEST_SECTION("backup_import_job -- a sweep that started after the handler's checks is refused "
                 "by the job's own re-check, before any write");
    reset_stub_state();
    reset_backup_import_post_stubs();
    g_stub_ota_interlock_result = OTA_INTERLOCK_REFUSED;
    snprintf(g_stub_ota_interlock_reason, sizeof(g_stub_ota_interlock_reason), "a zone current sweep is running");
    g_total_write_calls = 0;

    run_backup_import_job_with_body(k_job_body);

    TEST_CHECK(g_stub_ota_interlock_call_count == 1, "the job re-runs the interlock, which owns the sweep check");
    TEST_CHECK(g_total_write_calls == 0, "nothing written once the sweep-carrying interlock re-check refuses");
    TEST_CHECK(strcmp(g_stub_ota_last_refusal_reason, "a zone current sweep is running") == 0,
              "the job's re-check sends the sweep's own reason unmodified");

    reset_backup_import_post_stubs();
    reset_stub_state();
}

// The third leg of this order (http_async_job_busy(), checked after the
// interlock passes) is deliberately NOT driven end-to-end here -- see the
// comment above ota_http_req_ack_no_safety()/http_async_job_busy's home in
// this file for why forcing the one real, shared instance busy would leak
// into dozens of unrelated suites that run later in this same combined
// executable. Covered by direct code inspection instead.

static void test_backup_import_job_refused_when_reset_mark_set(void)
{
    TEST_SECTION("backup_import_job -- reset mark set after the flag is published refuses before any write, flag cleared");
    reset_stub_state();
    reset_backup_import_post_stubs();
    g_total_write_calls = 0;
    g_test_reset_in_flight = true;
    run_backup_import_job_with_body(k_job_body);
    g_test_reset_in_flight = false;
    TEST_CHECK(g_total_write_calls == 0, "nothing written while a factory reset is in flight");
    TEST_CHECK(g_stub_ota_interlock_call_count == 0, "refused before the interlock re-check");
    TEST_CHECK(!backup_import_restore_in_flight(), "restore flag cleared after the refusal");
    reset_backup_import_post_stubs();
    reset_stub_state();
}

static void test_wrong_kind_refused(void)
{
    TEST_SECTION("backup_import_apply -- wrong \"kind\" is refused");
    reset_stub_state();

    const char *body = "{\"kind\":\"something_else\",\"version\":2,\"profiles\":[],\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a body whose \"kind\" isn't kilnctl_backup must be refused");
    TEST_CHECK(strstr(err, "kilnCtl backup") != NULL, "error names the actual problem (wrong kind)");
    TEST_CHECK(g_total_write_calls == 0, "nothing written for a wrong-kind body");
}

static void test_unknown_version_refused(void)
{
    TEST_SECTION("backup_import_apply -- unknown (too new) version is refused");
    reset_stub_state();

    /* 2026-08-30 (ZONES_CFG_VERSION 10->11): BACKUP_FORMAT_VERSION moved
     * 3 -> 4 (coupling_coeff/coupling_neighbor_zone -> indexed
     * coupling_c0..coupling_cN-1), so 4 is now a real, supported version --
     * this test moved to version 5, the new too-new boundary. Task 9
     * (bkfinish_assessment.md): BACKUP_FORMAT_VERSION moved 4 -> 5 (top-level
     * kiln_configs[] array, safety_tc_type key), so 5 is now real/supported
     * too -- this test moves again, to version 6, the new too-new boundary.
     * 5 -> 6 (profile segment kinds, io fields, on_off_rules): the boundary is now 7. */
    const char *body = "{\"kind\":\"kilnctl_backup\",\"version\":8,\"profiles\":[],\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "version 8 is newer than this firmware's BACKUP_FORMAT_VERSION (7) -- must be refused");
    TEST_CHECK(strstr(err, "unsupported backup version") != NULL, "refused by the version check, not a topology error");
    TEST_CHECK(g_total_write_calls == 0, "nothing written for an unsupported version");
}

static void test_fractional_and_huge_version_refused(void)
{
    TEST_SECTION("backup_import_apply -- fractional / out-of-range version is refused (LOW-1)");
    const char *bodies[] = {
        "{\"kind\":\"kilnctl_backup\",\"version\":7.9,\"profiles\":[],\"zones\":[]}",
        "{\"kind\":\"kilnctl_backup\",\"version\":1.5,\"profiles\":[],\"zones\":[]}",
        "{\"kind\":\"kilnctl_backup\",\"version\":1e300,\"profiles\":[],\"zones\":[]}",
        "{\"kind\":\"kilnctl_backup\",\"version\":-1e300,\"profiles\":[],\"zones\":[]}",
        "{\"kind\":\"kilnctl_backup\",\"version\":0,\"profiles\":[],\"zones\":[]}",
    };
    for (size_t i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++) {
        reset_stub_state();
        char err[160];
        TEST_CHECK(!test_backup_import_apply(bodies[i], err, sizeof(err)), "non-integer/huge version refused");
        TEST_CHECK(strstr(err, "unsupported backup version") != NULL, "refused by the version check itself");
        TEST_CHECK(g_total_write_calls == 0, "nothing written");
    }
    reset_stub_state();
    char err[160];
    TEST_CHECK(test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[]}",
                                        err, sizeof(err)),
               "integer version 7 still accepted");
}

static void test_plan_cap_reports_dropped_lines(void)
{
    TEST_SECTION("kiln_cfg_plan -- lines past the cap are counted and rendered as a footer (LOW-2)");
    kiln_cfg_plan_t *plan = calloc(1, sizeof(*plan));
    char *out = malloc(KILN_CFG_PLAN_RENDER_CAP);
    TEST_CHECK(plan && out, "alloc");
    TEST_CHECK(KILN_CFG_PLAN_MAX_LINES >= 40, "cap holds the 30 worst-case kiln_configs lines plus topology/prefs/aux lines");
    for (size_t i = 0; i < KILN_CFG_PLAN_MAX_LINES; i++) {
        kiln_cfg_plan_add(plan, "line %u", (unsigned)i);
    }
    TEST_CHECK(plan->count == KILN_CFG_PLAN_MAX_LINES && plan->dropped == 0, "at the cap nothing dropped");
    size_t n = kiln_cfg_plan_render(plan, out, KILN_CFG_PLAN_RENDER_CAP);
    TEST_CHECK(strstr(out, "more lines not shown") == NULL, "no footer when nothing dropped");
    kiln_cfg_plan_add(plan, "extra A");
    kiln_cfg_plan_add(plan, "extra B");
    kiln_cfg_plan_add(plan, "extra C");
    TEST_CHECK(plan->count == KILN_CFG_PLAN_MAX_LINES && plan->dropped == 3, "three dropped counted");
    n = kiln_cfg_plan_render(plan, out, KILN_CFG_PLAN_RENDER_CAP);
    TEST_CHECK(strstr(out, "... 3 more lines not shown\n") != NULL, "footer names the dropped count");
    TEST_CHECK(strstr(out, "extra A") == NULL, "dropped line not rendered");
    TEST_CHECK(n == strlen(out) && n < KILN_CFG_PLAN_RENDER_CAP, "render length consistent and within cap");
    free(plan);
    free(out);
}

static void test_version1_body_imports_under_v2_reader(void)
{
    TEST_SECTION("backup_import_apply -- a version 1 body still imports under the v2 reader");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":1,"
        "\"profiles\":[{\"id\":0,\"name\":\"P1\",\"zone_mask\":1,"
        "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a version-1-shaped body (no v2-only keys) must import cleanly");
    TEST_CHECK(s_writes[0].set_pid_called, "zone 0's PID gains were committed");
    TEST_CHECK_NEAR(s_writes[0].kp, 1.5, 1e-6, "kp round-trips");
    TEST_CHECK_NEAR(s_writes[0].ki, 0.2, 1e-6, "ki round-trips");
    TEST_CHECK_NEAR(s_writes[0].kd, 0.05, 1e-6, "kd round-trips");
    TEST_CHECK(!s_writes[0].set_model_called, "no model keys were present -- setter must not run");
    TEST_CHECK(!s_writes[0].set_name_called, "no v2-only \"name\" key was present -- setter must not run");
    TEST_CHECK(g_profile_save_calls == 1, "the one profile entry was committed");
}

static void test_out_of_range_model_rejected(void)
{
    TEST_SECTION("backup_import_apply -- plant model over ZONE_MODEL_K_MAX is rejected, nothing written");
    reset_stub_state();

    char body[512];
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
             "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
             "\"model_k_dc\":%.1f,\"model_tau_s\":100,\"model_dead_time_s\":30}]}",
             (double)(ZONE_MODEL_K_MAX + 1000.0f));
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "model_k_dc over ZONE_MODEL_K_MAX must be rejected in validation");
    TEST_CHECK(g_total_write_calls == 0,
              "pass 1 validates the WHOLE entry before pass 2 commits ANY of it -- even pid_kp/ki/kd, "
              "which were themselves in range, must not have been written");
}

static void test_overlong_zone_name_rejected(void)
{
    TEST_SECTION("backup_import_apply -- an overlong zone name is rejected, nothing written");
    reset_stub_state();

    // ZONE_NAME_MAX_LEN is 15; this name is well past it.
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"name\":\"ThisNameIsWayTooLongForOneZone\"}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a zone name over ZONE_NAME_MAX_LEN must be rejected in validation");
    TEST_CHECK(g_total_write_calls == 0, "nothing written -- not even pid_kp/ki/kd from the same entry");
}

// 2026-08-21, item 2 of the owner-report pass: backup_http.c's export used to
// emit a junk "_":0 trailing-comma-guard key as the last key of every zone
// object (removed now that the comma is emitted before each field after the
// first instead). Two directions must both still import cleanly under THIS
// build: a v2 body that never had the sentinel (what this build now
// exports), and a v2 body that DOES still carry it (what firmware already
// live on the bench exported before this fix, and may still be handed to

/* A1/A3: a zone thermo_mask of exactly bit 3 (J7 safety thermocouple) imports; J7 mixed with a
 * channel, J7 with a nonzero cal, and two J7 zones are all refused with nothing written. */
static void test_j7_thermo_mask_import(void)
{
    TEST_SECTION("backup_import_apply -- J7 zone thermo_mask (bit 3): accepted alone, refused mixed/with cal/twice");
    static const char head[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[";
    static const char zfmt[] =
        "{\"index\":%d,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,"
        "\"name\":\"Z\",\"relay_mask\":%d,\"thermo_mask\":%d,"
        "\"cal_offset_c\":%s,\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
        "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0}";
    struct { int m0; const char *c0; int m1; bool want_ok; const char *what; bool peer_ok; } cases[] = {
        {8, "0", -1, true, "J7 alone with zero cal imports", true},
        {9, "0", -1, false, "J7 mixed with channel 0 refused", true},
        {8, "2.5", -1, false, "J7 with nonzero cal refused", true},
        {8, "0", 8, false, "two J7 zones refused", true},
        {8, "0", 2, true, "J7 on zone 0 and an ESP channel on zone 1 imports", true},
        {4, "0", 1, true, "A6: zone 0 = channel 2, zone 1 = channel 0 (out of order) imports", true},
        {4, "0", 8, true, "A6: zone 0 = channel 2, zone 1 = J7 imports", true},
        {4, "0", 4, false, "A6: two zones on channel 2 refused", true},
        {3, "0", 4, true, "OT-01 M1: a legacy multi-channel mask restores (warned)", true},
        {0, "0", 2, true, "OT-01 M1: legacy mask 0 restores (warned)", true},
        {6, "0", 1, true, "OT-01 M1: legacy channels 1+2 restore (warned)", true},
        {16, "0", 2, false, "OT-01 M1: a stray bit above 3 stays refused", true},
        {3, "0", 2, false, "OT-01 M1: a legacy mask sharing a channel with another zone stays refused", true},
        {2, "0", -2, false, "MED-1: zone 0 takes channel 1, which the untouched live zone 1 owns, refused", true},
        {8, "0", -1, false, "INFO-9: J7 zone refused while the safety peer is unknown or pre-19", false},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_stub_state();
        s_j7_peer_ok = cases[i].peer_ok;
        s_writes[2].thermo_mask = 0; /* zone 2 is not part of these cases; do not let it own channel 2 */
        char body[3200];
        char z0[1500], z1[1500];
        snprintf(z0, sizeof(z0), zfmt, 0, 1, cases[i].m0, cases[i].c0);
        size_t n = (size_t)snprintf(body, sizeof(body), "%s%s", head, z0);
        if (cases[i].m1 == -2) {
            s_writes[1].thermo_mask = 2; /* live zone 1 (not in the backup) owns channel 1 */
        }
        if (cases[i].m1 >= 0) {
            snprintf(z1, sizeof(z1), zfmt, 1, 2, cases[i].m1, "0");
            n += (size_t)snprintf(body + n, sizeof(body) - n, ",%s", z1);
        }
        snprintf(body + n, sizeof(body) - n, "]}");
        char err[160] = "";
        bool ok = test_backup_import_apply(body, err, sizeof(err));
        TEST_CHECK(ok == cases[i].want_ok, cases[i].what);
        if (!cases[i].want_ok) {
            TEST_CHECK(g_total_write_calls == 0, "a refused J7 entry writes nothing");
        } else {
            TEST_CHECK(s_writes[0].set_thermo_mask_called && s_writes[0].thermo_mask == cases[i].m0,
                       "mask committed on zone 0");
        }
    }
    s_j7_peer_ok = true;
}

/* HWINDOW-G3: a backup made before the 60 s use limit may hold a longer window (up to the 600 s load limit);
 * the restore must accept it (it is clamped at use by zones_config_get_heater_cfg), never fail or reset. */
static void test_hwindow_longer_window_restores(void)
{
    TEST_SECTION("backup_import_apply -- HWINDOW-G3: a 180 s window restores, 600001 ms is refused");
    static const char zfmt[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1.5,"
        "\"pid_ki\":0.2,\"pid_kd\":0.05,\"name\":\"Z\",\"relay_mask\":1,\"thermo_mask\":1,\"cal_offset_c\":0,"
        "\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":%d,"
        "\"heater_min_on_ms\":30000,\"heater_min_off_ms\":2000,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0}]}";
    char body[1500];
    char err[200] = "";
    reset_stub_state();
    snprintf(body, sizeof(body), zfmt, 180000);
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "a backup with heater_window_ms 180000 restores");
    TEST_CHECK(s_writes[0].set_heater_called && s_writes[0].heater_window_ms == 180000.0f,
               "the stored window is committed unchanged (clamped at use, not at restore)");
    reset_stub_state();
    snprintf(body, sizeof(body), zfmt, 600001);
    TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "a window above the 600 s load limit is refused");
    TEST_CHECK(g_total_write_calls == 0, "and nothing is written");
}

/* OT-01 L1: thermo_count 0 with no zone entries restores (zone section skipped); with zone entries it is refused. */
static void test_ot01_backup_thermo_count_zero_refused(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 L1: thermo_count 0 without zone entries restores, with entries refused");
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    char err[200] = "";
    bool ok = test_backup_import_apply(
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":0,\"relay_count\":0,\"profiles\":[],\"zones\":[]}",
        err, sizeof(err));
    TEST_CHECK(ok, "thermo_count 0 and no zone entries restores");
    TEST_CHECK(g_total_write_calls == 0, "no zone written");
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    err[0] = 0;
    ok = test_backup_import_apply(
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":0,\"relay_count\":0,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"relay_mask\":1,\"thermo_mask\":1}]}",
        err, sizeof(err));
    TEST_CHECK(!ok, "thermo_count 0 plus zone entries refused");
    TEST_CHECK(strstr(err, "at least one zone is required") != NULL, "refusal text");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");
    test_stub_zones_set_thermo_count(3);
}

/* A backup carrying only ONE of thermo_count/relay_count is refused ("must both be present"), at live thermo 0 and 3. */
static void test_backup_only_one_count_key_refused(void)
{
    TEST_SECTION("backup_import_apply -- thermo_count-only / relay_count-only bodies are refused, nothing written");
    static const char *const bodies[] = {
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"profiles\":[],\"zones\":[]}",
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"relay_count\":4,\"profiles\":[],\"zones\":[]}",
    };
    static const uint8_t live[] = {0, 3};
    for (unsigned b = 0; b < 2; b++) {
        for (unsigned l = 0; l < 2; l++) {
            reset_stub_state();
            test_stub_zones_set_thermo_count(live[l]);
            char err[240] = "";
            bool ok = test_backup_import_apply(bodies[b], err, sizeof(err));
            char lbl[120];
            snprintf(lbl, sizeof(lbl), "body %u live thermo_count %u: single count key refused", b, (unsigned)live[l]);
            TEST_CHECK(!ok, lbl);
            snprintf(lbl, sizeof(lbl), "body %u live thermo_count %u: refusal says both must be present", b, (unsigned)live[l]);
            TEST_CHECK(strstr(err, "must both be present") != NULL, lbl);
            snprintf(lbl, sizeof(lbl), "body %u live thermo_count %u: nothing written", b, (unsigned)live[l]);
            TEST_CHECK(g_total_write_calls == 0, lbl);
            snprintf(lbl, sizeof(lbl), "body %u live thermo_count %u: live thermo_count unchanged", b, (unsigned)live[l]);
            TEST_CHECK(zones_config_get_thermo_count() == live[l], lbl);
        }
    }
    test_stub_zones_set_thermo_count(3);
}

/* OT-01 M1: a legacy-mask backup restores and the plan carries a per-zone warning. */
static void test_ot01_backup_legacy_mask_warns(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 M1: legacy zone masks restore with a per-zone warning in the plan");
    static const char zfmt[] =
        "{\"index\":%d,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,"
        "\"name\":\"Z\",\"relay_mask\":%d,\"thermo_mask\":%d,"
        "\"cal_offset_c\":0,\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
        "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0}";
    reset_stub_state();
    s_writes[2].thermo_mask = 0;
    char z0[1500], z1[1500], body[3400];
    snprintf(z0, sizeof(z0), zfmt, 0, 1, 3);
    snprintf(z1, sizeof(z1), zfmt, 1, 2, 4);
    snprintf(body, sizeof(body), "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[%s,%s]}", z0, z1);
    char err[160] = "";
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "legacy multi-channel mask restores");
    char *out = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
    if (out != NULL) {
        kiln_cfg_plan_render(&s_test_backup_plan, out, KILN_CFG_PLAN_RENDER_CAP);
        TEST_CHECK(strstr(out, "zone 1 must use exactly one thermocouple -- fix it on the zones page before firing") != NULL,
                   "the plan warns about zone 1");
        TEST_CHECK(strstr(out, "zone 2 must use exactly one thermocouple") == NULL, "a valid single-channel zone is not warned");
        free(out);
    }
    TEST_CHECK(s_writes[0].thermo_mask == 3, "the legacy mask was committed unchanged");
    /* The commit response carries the same warning in its "warnings" array. */
    s_send_last_body[0] = '\0';
    run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
    TEST_CHECK(strstr(s_send_last_body, "\"ok\":true") != NULL, "job commit succeeded");
    TEST_CHECK(strstr(s_send_last_body,
                      "\"warnings\":[\"zone 1 must use exactly one thermocouple -- fix it on the zones page before firing\"") != NULL,
               "the commit response lists exactly the zone 1 warning");
}

/* OT-01 M1: a kiln slot package with thermo_count 0 is skipped with a warning; the rest of the restore proceeds. */
static void test_ot01_backup_zero_zone_slot_skipped(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 M1: a kiln_configs slot with thermo_count 0 is skipped with a warning");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    int32_t id_a = -1;
    char reason[160] = {0};
    test_stub_kiln_cfg_export_content_ensure_zone();
    TEST_CHECK(kiln_cfg_store_save_current("Zero Src", -1, &id_a, reason, sizeof(reason)), "setup: source slot saved");
    test_stub_kiln_cfg_export_content_clear_zones();
    int32_t id_b = -1;
    TEST_CHECK(kiln_cfg_store_save_current("Zero Pkg", -1, &id_b, reason, sizeof(reason)), "setup: zero-zone slot saved");
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    size_t plen = 0;
    TEST_CHECK(pkg != NULL && kiln_cfg_store_export_package_json(id_b, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason,
                                                                 sizeof(reason)),
               "setup: zero-zone package exports");
    test_stub_kiln_cfg_export_content_ensure_zone();
    int32_t id_c = -1; /* saved last, so it (not the zero-zone slot) is the active one */
    TEST_CHECK(kiln_cfg_store_save_current("Zero Act", -1, &id_c, reason, sizeof(reason)), "setup: active slot saved");
    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);
    if (pkg != NULL) {
        char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
        snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
                 "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
                 "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
        char err[160] = "";
        TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "the restore proceeds despite the zero-zone slot");
        char *out = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
        if (out != NULL) {
            kiln_cfg_plan_render(&s_test_backup_plan, out, KILN_CFG_PLAN_RENDER_CAP);
            TEST_CHECK(strstr(out, "WARNING: 1 saved kiln config(s)") != NULL && strstr(out, "thermo_count 0") != NULL,
                       "the skipped slot is reported as a warning");
            free(out);
        }
        kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
        uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
        TEST_CHECK(n_after == n_before, "no slot was created for the skipped package");
        /* MIRROR: the board's own matching zero-zone slot is not queued for deletion. */
        kiln_cfg_plan_t *mp = (kiln_cfg_plan_t *)calloc(1, sizeof(*mp));
        bool partial = false;
        err[0] = '\0';
        if (mp != NULL) {
            bool mok = backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, true, -1, true, mp, &partial, err, sizeof(err));
            TEST_CHECK(mok, "MIRROR dry run proceeds");
            char *mo = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
            if (mo != NULL) {
                kiln_cfg_plan_render(mp, mo, KILN_CFG_PLAN_RENDER_CAP);
                TEST_CHECK(strstr(mo, "delete \"Zero Pkg\"") == NULL, "MIRROR does not delete the matching skipped slot");
                TEST_CHECK(strstr(mo, "keep \"Zero Pkg\"") != NULL, "MIRROR names the kept slot");
                TEST_CHECK(strstr(mo, "delete \"Zero Src\"") != NULL, "an unrelated unmatched slot is still queued (non-vacuous)");
                free(mo);
            }
            free(mp);
        }
        free(body);
    }
    free(pkg);
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    for (int32_t del = 0; del < 3; del++) { /* clean up this test's slots */
        int32_t id = del == 0 ? id_a : (del == 1 ? id_b : id_c);
        if (id >= 0) {
            (void)kiln_cfg_store_delete(id, true, reason, sizeof(reason));
        }
    }
}

/* OT-01 review: a slot package carrying a legacy zone mask restores, with a per-slot warning in the plan and in
 * the commit response. */
static void test_ot01_backup_legacy_slot_warns(void)
{
    TEST_SECTION("backup_import_apply -- OT-01: a kiln slot package with a legacy zone mask carries a per-slot warning");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_set_zone_mask(0, 3); /* zone 1: two channels */
    test_stub_kiln_cfg_export_content_set_zone_mask(1, 1); /* zone 2 valid (single channel) */
    test_stub_kiln_cfg_export_content_set_zone_mask(2, 3); /* zone 3 too: collapsed into one line */
    int32_t id = -1;
    char reason[160] = {0};
    const int32_t active0 = kiln_cfg_store_get_active_id();
    TEST_CHECK(kiln_cfg_store_save_current("Legacy Slot", -1, &id, reason, sizeof(reason)), "setup: slot saved");
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    size_t plen = 0;
    TEST_CHECK(pkg != NULL && kiln_cfg_store_export_package_json(id, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason,
                                                                 sizeof(reason)),
               "setup: package exports");
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    TEST_CHECK(kiln_cfg_store_delete(id, true, reason, sizeof(reason)), "setup: source slot removed");
    (void)kiln_cfg_store_set_active_id_raw(active0, reason, sizeof(reason));
    if (pkg != NULL) {
        char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
        snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
                 "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
                 "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
        char err[160] = "";
        TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "the restore proceeds");
        char *out = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
        if (out != NULL) {
            kiln_cfg_plan_render(&s_test_backup_plan, out, KILN_CFG_PLAN_RENDER_CAP);
            TEST_CHECK(strstr(out, "WARNING: kiln slot Legacy Slot: zones 1, 3 must use exactly one thermocouple -- fix it "
                                   "before applying the slot") != NULL,
                       "the plan carries the per-slot warning");
            free(out);
        }
        s_send_last_body[0] = '\0';
        run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
        TEST_CHECK(strstr(s_send_last_body, "\"kiln slot Legacy Slot: zones 1, 3 must use exactly one "
                                            "thermocouple -- fix it before applying the slot\"") != NULL,
                   "the commit response carries the per-slot warning");
        free(body);
    }
    free(pkg);
    {
        kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
        uint8_t n = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
        for (uint8_t i = 0; i < n; i++) {
            if (strcmp(rows[i].name, "Legacy Slot") == 0 && !rows[i].is_active) {
                (void)kiln_cfg_store_delete(rows[i].id, true, reason, sizeof(reason));
            }
        }
    }
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
}

/* Owner 2026-11-29: relay_count is informational, so a relay-only topology difference is never refused
 * (older exports carry relay_count 1..3); a zone-count difference still is. The stub getter returns the fixed 4 like production. */
static void test_backup_relay_only_topology_mismatch_accepted(void)
{
    TEST_SECTION("backup_import_apply -- a relay-only topology mismatch is accepted; a thermo mismatch is still refused");
    static const char relay_only[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":1,\"profiles\":[],\"zones\":[]}";
    static const char thermo_diff[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":2,\"relay_count\":4,\"profiles\":[],\"zones\":[]}";
    char err[200] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(3);
    TEST_CHECK(zones_config_get_relay_count() == 4, "stub getter reports the fixed hardware count");
    TEST_CHECK(test_backup_import_apply(relay_only, err, sizeof(err)), "backup relay_count 1 vs board 4 is accepted");
    reset_stub_state();
    test_stub_zones_set_thermo_count(3);
    err[0] = '\0';
    TEST_CHECK(!test_backup_import_apply(thermo_diff, err, sizeof(err)) && strstr(err, "differs") != NULL,
               "a zone-count difference is still refused");
    test_stub_zones_set_thermo_count(3);
}

/* OT-01 review M1: a configured board REFUSES a backup with thermo_count 0 and no zone entries (topology differs);
 * a never-configured board accepts it; thermo_count 0 plus zone entries is refused separately (see
 * test_ot01_backup_thermo_count_zero_refused). */
static void test_ot01_backup_zero_topology_on_configured_board(void)
{
    TEST_SECTION("backup_import_apply -- OT-01: thermo_count 0 backup without zone entries is refused on a configured board");
    static const char body[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":0,\"relay_count\":0,\"profiles\":[],\"zones\":[]}";
    char err[200] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(3); /* configured */
    TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "configured board refuses it (M1)");
    TEST_CHECK(strstr(err, "differs") != NULL, "refusal is the topology-differs text");
    TEST_CHECK(g_total_write_calls == 0, "no zone written on the configured board");
    reset_stub_state();
    test_stub_zones_set_thermo_count(0); /* never configured */
    err[0] = '\0';
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "never-configured board accepts it");
    test_stub_zones_set_thermo_count(3);
}

/* Backup-package LOW: a file that only sets the board's topology (a never-configured board, thermo_count 3, no zones) has no zones: it must not mark the zones configuration valid. */
static void test_topology_only_restore_does_not_mark_zones_valid(void)
{
    TEST_SECTION("backup_import_apply -- a topology-only file (no zone entries) does not note a zones commit");
    static const char body[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[]}";
    char err[200] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(0); /* never configured: the restore sets the topology */
    g_batch_committed_calls = 0;
    const int t0 = g_topology_set_calls;
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "the topology-only file restores onto a never-configured board");
    TEST_CHECK(g_topology_set_calls > t0, "the topology was applied");
    TEST_CHECK(g_batch_committed_calls == 0, "but with no zones in the file the zones configuration is not marked valid");
    test_stub_zones_set_thermo_count(3);
}

/* OT-01 review MED-1: a keyless backup (any version, e.g. a cfg_convert.py upgrade) keeps the live counts when it has
 * zones, is refused on a configured board without zones, and a wrong-typed count is refused as such. */
static void test_ot01_keyless_backup_rules(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 MED-1: keyless v7 with zones accepted, without zones refused, wrong type refused");
    char err[200] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(2); /* not the default 3, so "kept" can fail */
    TEST_CHECK(test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":7,\"profiles\":[],"
                                        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}",
                                        err, sizeof(err)),
               "keyless v7 with zones accepted");
    TEST_CHECK(zones_config_get_thermo_count() == 2, "live thermo_count kept");
    reset_stub_state();
    test_stub_zones_set_thermo_count(3);
    err[0] = '\0';
    TEST_CHECK(!test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":7,\"profiles\":[],\"zones\":[]}", err,
                                         sizeof(err)),
               "keyless v7 without zones refused on a configured board");
    TEST_CHECK(strstr(err, "differs") != NULL, "refusal is the topology-differs text");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");
    reset_stub_state();
    test_stub_zones_set_thermo_count(3);
    err[0] = '\0';
    TEST_CHECK(!test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":\"3\","
                                         "\"relay_count\":4,\"profiles\":[],\"zones\":[]}",
                                         err, sizeof(err)),
               "string thermo_count refused");
    TEST_CHECK(strstr(err, "thermo_count must be a number") != NULL, "refusal names the wrong-typed key");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");
}

/* OT-01 review LOW-B: each wrong-typed count names ITS key. */
static void test_ot01_wrong_typed_count_names_key(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 LOW-B: wrong-typed count refusal names the right key");
    static const struct {
        const char *body;
        const char *key;
    } k[] = {
        {"{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":\"4\",\"profiles\":[],\"zones\":[]}",
         "relay_count must be a number"},
        {"{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":null,\"profiles\":[],\"zones\":[]}",
         "relay_count must be a number"},
        {"{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":{},\"relay_count\":4,\"profiles\":[],\"zones\":[]}",
         "thermo_count must be a number"},
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        char err[200] = "";
        reset_stub_state();
        test_stub_zones_set_thermo_count(3);
        TEST_CHECK(!test_backup_import_apply(k[i].body, err, sizeof(err)), "wrong-typed count refused");
        TEST_CHECK(strstr(err, k[i].key) != NULL, "refusal names the wrong-typed key");
        TEST_CHECK(g_total_write_calls == 0, "nothing written");
    }
}

/* OT-01 review LOW-C: factory board (thermo_count 0) + keyless backup with a zone 0: refused, nothing written. */
static void test_ot01_factory_board_keyless_with_zones_refused(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 LOW-C: factory board + keyless backup with zones refused");
    char err[260] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    TEST_CHECK(!test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":7,\"profiles\":[],"
                                         "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}",
                                         err, sizeof(err)),
               "refused");
    TEST_CHECK(strstr(err, "not a configured zone") != NULL, "refusal is the not-a-configured-zone text");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");
    TEST_CHECK(zones_config_get_thermo_count() == 0, "live thermo_count still 0");
    test_stub_zones_set_thermo_count(3);
}

/* OT-01 review INFO: every refusal leaves an empty plan, even one that fires before the topology. */
static void test_ot01_refusal_leaves_empty_plan(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 INFO: stale plan + version refusal leaves an empty plan");
    char err[200] = "";
    kiln_cfg_plan_t *p = (kiln_cfg_plan_t *)calloc(1, sizeof(*p));
    if (p == NULL) {
        return;
    }
    reset_stub_state();
    kiln_cfg_plan_add(p, "stale line");
    kiln_cfg_plan_add(p, "stale line 2");
    p->dropped = 5;
    bool partial = false;
    TEST_CHECK(!backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":99,\"profiles\":[],\"zones\":[]}",
                                    KILN_CFG_RESTORE_MERGE, true, -1, true, p, &partial, err, sizeof(err)),
               "version refused");
    TEST_CHECK(p->count == 0 && p->dropped == 0, "plan is empty after the refusal");
    free(p);
}

/* OT-01 review LOW-A: pass 0 (name) must run before pass 1 (active identity). Active X(H), non-active B(H), one
 * skipped entry named "Empty B" with identity H: B is kept by name, active kept anyway, nothing deleted. */
static void test_ot01_mirror_skipped_name_pass_before_active_pass(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 LOW-A: MIRROR name match claims before the active-identity pass");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    char reason[160] = {0};
    int32_t id_a = -1, id_b = -1;
    test_stub_kiln_cfg_export_content_clear_zones();
    TEST_CHECK(kiln_cfg_store_save_current("Empty B", -1, &id_a, reason, sizeof(reason)), "setup: X slot");
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    size_t plen = 0;
    TEST_CHECK(pkg != NULL && kiln_cfg_store_export_package_json(id_a, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason,
                                                                 sizeof(reason)),
               "setup: X exports under the name Empty B");
    TEST_CHECK(kiln_cfg_store_rename_ex(id_a, "Empty Act", reason, sizeof(reason)), "setup: rename the active slot");
    TEST_CHECK(kiln_cfg_store_save_current("Empty B", -1, &id_b, reason, sizeof(reason)), "setup: B (same identity)");
    TEST_CHECK(kiln_cfg_store_set_active_id_raw(id_a, reason, sizeof(reason)), "setup: Empty Act is active");
    if (pkg != NULL) {
        char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
        snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
                 "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
                 "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
        kiln_cfg_plan_t *mp = (kiln_cfg_plan_t *)calloc(1, sizeof(*mp));
        bool partial = false;
        char err[160] = "";
        if (mp != NULL) {
            TEST_CHECK(backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, true, -1, true, mp, &partial, err, sizeof(err)),
                       "MIRROR dry run proceeds");
            char *mo = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
            if (mo != NULL) {
                kiln_cfg_plan_render(mp, mo, KILN_CFG_PLAN_RENDER_CAP);
                TEST_CHECK(strstr(mo, "keep active \"Empty Act\"") != NULL, "the active slot is kept");
                TEST_CHECK(strstr(mo, "keep \"Empty B\" (its backup copy was skipped") != NULL, "B is kept by name");
                TEST_CHECK(strstr(mo, "delete \"Empty") == NULL, "neither of this test's slots is deleted");
                free(mo);
            }
            free(mp);
        }
        free(body);
    }
    free(pkg);
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    int32_t ids[2] = {id_a, id_b};
    for (int i = 0; i < 2; i++) {
        if (ids[i] >= 0) {
            (void)kiln_cfg_store_delete(ids[i], true, reason, sizeof(reason));
        }
    }
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
}

/* OT-01: a pre-fix backup carrying a tc-group link to/from a J7 zone restores it as CUSTOM (so RAM equals what the
 * decoder yields) and a cycle running through J7 is not refused. */
/* JSON fragments at file scope: unbalanced braces inside a string literal inside a test body defeat check_test_has_assertions brace counting. */
static const char ot01j7_tail[] =
    "\"name\":\"Z\",\"relay_mask\":%u,%s\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
    "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
    "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
    "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
    "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
    "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
    "\"cross_zone_max_delta_c\":0}";
static const char ot01j7_head[] = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"profiles\":[],\"zones\":[";

static void test_ot01_backup_restore_normalises_j7_tc_links(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 J7 tc-group links are normalised before the cycle check and commit");
    char body[3600], ent[1600], t[1500], x[160];
    char err[160];
    size_t n;
    reset_stub_state();
    g_normalize_j7_calls = 0;
    s_writes[1].thermo_mask = 2;
    snprintf(x, sizeof(x), "\"thermo_mask\":8,\"settings_source_g%u\":1,", (unsigned)SRC_GROUP_TC);
    snprintf(t, sizeof(t), ot01j7_tail, 1u, x);
    snprintf(ent, sizeof(ent), "{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s", t);
    n = (size_t)snprintf(body, sizeof(body), "%s%s", ot01j7_head, ent);
    snprintf(x, sizeof(x), "\"thermo_mask\":2,\"settings_source_g%u\":0,", (unsigned)SRC_GROUP_TC);
    snprintf(t, sizeof(t), ot01j7_tail, 2u, x);
    snprintf(ent, sizeof(ent), ",{\"index\":1,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", t);
    snprintf(body + n, sizeof(body) - n, "%s", ent);
    err[0] = 0;
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "cycle through a J7 zone is not refused");
    TEST_CHECK(s_writes[0].settings_source[SRC_GROUP_TC] == ZONE_SETTINGS_SOURCE_CUSTOM,
               "J7 zone's own tc source committed as CUSTOM");
    TEST_CHECK(s_writes[1].settings_source[SRC_GROUP_TC] == ZONE_SETTINGS_SOURCE_CUSTOM,
               "link naming the J7 zone committed as CUSTOM");
    TEST_CHECK(g_normalize_j7_calls == 1, "full merged view normalised once before the save (live zones not in the backup)");
    TEST_CHECK(g_save_seq != 0 && g_normalize_j7_seq != 0 && g_normalize_j7_seq < g_save_seq,
               "the normaliser ran BEFORE the save (call order)");
}

/* OT-01 LOW-3: a restore that changes nothing else but whose normaliser rewrote a live zone must still save. */
static void test_ot01_backup_normaliser_change_alone_is_saved(void)
{
    TEST_SECTION("backup restore -- OT-01 LOW-3: normaliser-only change reaches the save");
    char body[160];
    char e[256] = "";
    reset_stub_state();
    snprintf(body, sizeof(body), "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4}",
             BACKUP_FORMAT_VERSION);
    g_normalize_j7_result = true;
    bool ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok && g_settings_source_save_calls == 1, "normaliser changed a live zone: exactly one save");
    TEST_CHECK(g_normalize_j7_seq != 0 && g_normalize_j7_seq < g_save_seq, "normaliser ran before that save");
    reset_stub_state();
    g_normalize_j7_result = false;
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok && g_settings_source_save_calls == 0, "normaliser unchanged and nothing else: no save");
    reset_stub_state();
}

/* OT-01 plan: a LIVE zone the backup does not name whose tc link the J7 normalise rewrites is listed in the dry-run
 * plan and the commit warnings alike; no line when nothing would be rewritten. */
static bool j7_plan_has_line(const kiln_cfg_plan_t *p, const char *needle)
{
    for (size_t i = 0; i < p->count; i++) {
        if (strstr(p->lines[i], needle) != NULL) {
            return true;
        }
    }
    return false;
}

static void test_ot01_backup_j7_rewrite_of_unnamed_zone_is_warned(void)
{
    TEST_SECTION("backup restore -- live unnamed zone linked to a zone the backup makes J7 is listed in the plan");
    static const char line[] = "WARNING: zone 3: TC type settings were linked to the safety thermocouple (J7) zone; changed to Custom";
    char body[512], e[200];
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
             "\"zones\":[{\"index\":0,\"thermo_mask\":%s,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}", "8");
    for (int commit = 0; commit < 2; commit++) {
        reset_stub_state();
        test_stub_zones_set_thermo_count(3);
        s_writes[2].settings_source[SRC_GROUP_TC] = 0; /* live zone 3 links its tc group to zone 1 */
        s_writes[1].settings_source[SRC_GROUP_TC] = ZONE_SETTINGS_SOURCE_CUSTOM;
        memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
        bool partial = false;
        e[0] = '\0';
        bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, commit == 0, -1, true, &s_test_backup_plan, &partial,
                                      e, sizeof(e));
        TEST_CHECK(ok, "restore accepted");
        TEST_CHECK(j7_plan_has_line(&s_test_backup_plan, line), commit ? "commit warnings carry the J7 rewrite line"
                                                                          : "dry-run plan carries the J7 rewrite line");
        TEST_CHECK(!j7_plan_has_line(&s_test_backup_plan, "zone 2: TC type") &&
                       !j7_plan_has_line(&s_test_backup_plan, "zone 1: TC type"),
                   "only the unnamed linked zone is listed");
    }
    /* no J7 anywhere: no line */
    reset_stub_state();
    test_stub_zones_set_thermo_count(3);
    s_writes[2].settings_source[SRC_GROUP_TC] = 0;
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
             "\"zones\":[{\"index\":0,\"thermo_mask\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}");
    memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
    bool partial = false;
    e[0] = '\0';
    TEST_CHECK(backup_import_apply(body, KILN_CFG_RESTORE_MERGE, true, -1, true, &s_test_backup_plan, &partial, e, sizeof(e)),
               "no-J7 restore accepted");
    TEST_CHECK(!j7_plan_has_line(&s_test_backup_plan, "(J7) zone; changed to Custom"), "no line when nothing changes");
    memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
    e[0] = '\0';
    TEST_CHECK(backup_import_apply(body, KILN_CFG_RESTORE_MERGE, true, -1, true, &s_test_backup_plan, &partial, e, sizeof(e)),
               "no-J7 dry-run accepted");
    TEST_CHECK(!j7_plan_has_line(&s_test_backup_plan, "(J7) zone; changed to Custom"), "dry-run: no line when nothing changes");
}

/* OT-01 named zone: a backup that names a zone and makes it J7 (or links it to a J7 zone) rewrites that zone's own
 * tc link to Custom; the plan carries the same WARNING line (dry-run and commit). */
static void test_ot01_backup_j7_rewrite_of_named_zone_is_warned(void)
{
    TEST_SECTION("backup restore -- a NAMED zone whose tc link is changed to Custom by J7 is listed in the plan");
    static const char line[] = "WARNING: zone 3: TC type settings were linked to the safety thermocouple (J7) zone; changed to Custom";
    char body[600], e[200];
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
             "\"zones\":[{\"index\":0,\"thermo_mask\":8,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0},"
             "{\"index\":2,\"thermo_mask\":4,\"settings_source_g%u\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}",
             (unsigned)SRC_GROUP_TC);
    for (int commit = 0; commit < 2; commit++) {
        reset_stub_state();
        test_stub_zones_set_thermo_count(3);
        memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
        bool partial = false;
        e[0] = '\0';
        bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, commit == 0, -1, true, &s_test_backup_plan, &partial,
                                      e, sizeof(e));
        TEST_CHECK(ok, "restore accepted");
        TEST_CHECK(j7_plan_has_line(&s_test_backup_plan, line), commit ? "commit warnings carry the named-zone J7 line"
                                                                          : "dry-run plan carries the named-zone J7 line");
    }
}

/* OT-01 LOW-1: a backup with neither thermo_count nor relay_count. a keyless backup of any version with
 * zone entries keeps the live counts (accepted, covered by test_ot01_backup_legacy_mask_warns); with no
 * zone entries on a configured board has nothing to judge the topology by (refused like a mismatch). */
static void test_ot01_backup_keyless_counts(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 LOW-1: backup without thermo_count/relay_count");
    char err[200] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(3);
    TEST_CHECK(!test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":7,\"profiles\":[],\"zones\":[]}", err,
                                         sizeof(err)),
               "v7 without the count keys and without zones refused on a configured board");
    TEST_CHECK(strstr(err, "differs") != NULL, "v7 refusal is the topology-differs text");
    TEST_CHECK(g_total_write_calls == 0, "v7 keyless: nothing written");
    err[0] = 0;
    TEST_CHECK(!test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":6,\"profiles\":[],\"zones\":[]}", err,
                                         sizeof(err)),
               "pre-v7 keyless, no zones, configured board refused");
    TEST_CHECK(strstr(err, "differs") != NULL, "topology-differs text");
    TEST_CHECK(g_total_write_calls == 0, "pre-v7 keyless: nothing written");
    test_stub_zones_set_thermo_count(0);
    err[0] = 0;
    TEST_CHECK(test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":6,\"profiles\":[],\"zones\":[]}", err,
                                        sizeof(err)),
               "pre-v7 keyless, no zones, never-configured board accepted");
    test_stub_zones_set_thermo_count(3);
}

/* OT-01 LOW-2: warnings are partitioned stably behind the ordinary plan lines (live first, per-slot last). */
static void test_ot01_plan_warning_order(void)
{
    TEST_SECTION("backup_import_plan_add_warnings -- OT-01 LOW-2: stable partition, dry-run text order");
    kiln_cfg_plan_t *p = (kiln_cfg_plan_t *)calloc(1, sizeof(*p));
    char *o = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
    if (p == NULL || o == NULL) {
        free(p);
        free(o);
        return;
    }
    s_restore_warn_zone_mask = (uint8_t)(1u << 1);
    s_restore_warn_slots_skipped = 0;
    kiln_cfg_plan_add(p, "create \"K1\"");
    kiln_cfg_plan_add(p, "WARNING: kiln slot K1: zones 1 must use exactly one thermocouple");
    kiln_cfg_plan_add(p, "create \"K2\"");
    kiln_cfg_plan_add(p, "WARNING: kiln slot K2: zones 3 must use exactly one thermocouple");
    kiln_cfg_plan_add(p, "delete \"K3\"");
    backup_import_plan_add_warnings(p);
    kiln_cfg_plan_render(p, o, KILN_CFG_PLAN_RENDER_CAP);
    const char *c1 = strstr(o, "create \"K1\"");
    const char *c2 = strstr(o, "create \"K2\"");
    const char *d3 = strstr(o, "delete \"K3\"");
    const char *zw = strstr(o, "WARNING: zone 2 must");
    const char *s1 = strstr(o, "WARNING: kiln slot K1");
    const char *s2 = strstr(o, "WARNING: kiln slot K2");
    TEST_CHECK(c1 && c2 && d3 && zw && s1 && s2, "all lines present");
    TEST_CHECK(c1 && c2 && d3 && zw && s1 && s2 && c1 < c2 && c2 < d3 && d3 < zw && zw < s1 && s1 < s2,
               "ordinary lines in original order, then live warning, then slot warnings in original order");
    s_restore_warn_zone_mask = 0;
    free(p);
    free(o);
}

/* OT-01 review L3: a dry run on a never-configured board shows the "board topology" line. */
static void test_ot01_dry_run_shows_topology_line(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 L3: dry run lists the board topology line");
    static const char body[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[]}";
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    kiln_cfg_plan_t *mp = (kiln_cfg_plan_t *)calloc(1, sizeof(*mp));
    bool partial = false;
    char err[200] = "";
    if (mp != NULL) {
        /* Plausible stale plan: apply must reset it, so the rendered plan starts with the topology line. */
        mp->count = 2;
        snprintf(mp->lines[0], sizeof(mp->lines[0]), "JUNK stale line zero");
        snprintf(mp->lines[1], sizeof(mp->lines[1]), "JUNK stale line one");
        mp->dropped = 3;
        bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, true, -1, true, mp, &partial, err, sizeof(err));
        TEST_CHECK(ok, "dry run accepted");
        char *o = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
        if (o != NULL) {
            kiln_cfg_plan_render(mp, o, KILN_CFG_PLAN_RENDER_CAP);
            TEST_CHECK(strstr(o, "board topology: set thermo_count 3, relay_count 4 first") != NULL, "topology line present");
            TEST_CHECK(strncmp(o, "board topology:", 15) == 0, "plan begins with the topology line");
            TEST_CHECK(strstr(o, "JUNK") == NULL, "no stale line survives");
            TEST_CHECK(strstr(o, "more lines not shown") == NULL, "stale dropped count reset");
            free(o);
        }
        free(mp);
    }
    test_stub_zones_set_thermo_count(3);
}

/* OT-01 review L2/L4: comma-collapsed slot warning, live-first order, truncation marker, JSON escaping. */
static void test_ot01_commit_warning_json(void)
{
    TEST_SECTION("backup_import_send_commit_ok -- OT-01 L2/L4: order, escaping, truncation marker");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    kiln_cfg_plan_t *p = (kiln_cfg_plan_t *)calloc(1, sizeof(*p));
    if (p == NULL) {
        return;
    }
    s_rc_kept_mask = 0;
    kiln_cfg_plan_add(p, "WARNING: kiln slot A\"q\\b: zones 1, 3 must use exactly one thermocouple");
    kiln_cfg_plan_add(p, "WARNING: zone 2 live");
    backup_import_plan_add_warnings(p);
    s_send_last_body[0] = '\0';
    backup_import_send_commit_ok(&req, p);
    const char *zl = strstr(s_send_last_body, "zone 2 live");
    const char *sl = strstr(s_send_last_body, "kiln slot A");
    TEST_CHECK(zl != NULL && sl != NULL && zl < sl, "live zone warning precedes the slot warning");
    TEST_CHECK(strstr(s_send_last_body, "A\\\"q\\\\b: zones 1, 3") != NULL, "quote and backslash are escaped");
    /* truncation */
    p = (kiln_cfg_plan_t *)calloc(1, sizeof(*p));
    if (p == NULL) {
        return;
    }
    for (int i = 0; i < 40; i++) {
        kiln_cfg_plan_add(p, "WARNING: line %02d %0120d", i, i);
    }
    s_send_last_body[0] = '\0';
    backup_import_send_commit_ok(&req, p);
    size_t bl = strlen(s_send_last_body);
    TEST_CHECK(bl < 4096 && strstr(s_send_last_body, " more warning(s)\"]}") != NULL, "truncated list ends with a N more marker");
    TEST_CHECK(bl >= 2 && s_send_last_body[bl - 1] == '}' && s_send_last_body[bl - 2] == ']', "JSON closed");
    TEST_CHECK(strstr(s_send_last_body, "line 00") != NULL, "first warning kept");
}

/* OT-01 review L1: two identical board slots, one skipped backup copy: keep the named one, delete the other. */
static void test_ot01_mirror_skipped_keeps_exactly_one(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 L1: MIRROR keeps one board slot per skipped entry");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    char reason[160] = {0};
    int32_t id_a = -1, id_b = -1, id_c = -1;
    test_stub_kiln_cfg_export_content_clear_zones();
    TEST_CHECK(kiln_cfg_store_save_current("Empty A", -1, &id_a, reason, sizeof(reason)), "setup: A");
    TEST_CHECK(kiln_cfg_store_save_current("Empty B", -1, &id_b, reason, sizeof(reason)), "setup: B");
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    size_t plen = 0;
    TEST_CHECK(pkg != NULL && kiln_cfg_store_export_package_json(id_a, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason,
                                                                 sizeof(reason)),
               "setup: A exports");
    test_stub_kiln_cfg_export_content_ensure_zone();
    TEST_CHECK(kiln_cfg_store_save_current("Empty Act", -1, &id_c, reason, sizeof(reason)), "setup: active slot");
    if (pkg != NULL) {
        char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
        snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
                 "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
                 "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
        kiln_cfg_plan_t *mp = (kiln_cfg_plan_t *)calloc(1, sizeof(*mp));
        bool partial = false;
        char err[160] = "";
        if (mp != NULL) {
            TEST_CHECK(backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, true, -1, true, mp, &partial, err, sizeof(err)),
                       "MIRROR dry run proceeds");
            char *mo = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
            if (mo != NULL) {
                kiln_cfg_plan_render(mp, mo, KILN_CFG_PLAN_RENDER_CAP);
                TEST_CHECK(strstr(mo, "keep \"Empty A\"") != NULL, "A is kept (name match)");
                TEST_CHECK(strstr(mo, "delete \"Empty B\"") != NULL, "B is queued for deletion");
                free(mo);
            }
            free(mp);
        }
        free(body);
    }
    free(pkg);
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    int32_t ids[3] = {id_a, id_b, id_c};
    for (int i = 0; i < 3; i++) {
        if (ids[i] >= 0) {
            (void)kiln_cfg_store_delete(ids[i], true, reason, sizeof(reason));
        }
    }
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
}

/* WEBUNIT review: the refusal text of a kiln package is sent as text/plain, past every JSON escaper: the restore page
 * must get the temperatures in the user's unit and never the marker byte. */
static void test_webunit_restore_refusal_uses_the_users_unit(void)
{
    TEST_SECTION("backup_import_job -- a refused kiln package names its temperatures in the user's unit, no marker byte");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    test_stub_kiln_cfg_export_content_ensure_zone();
    int32_t id = -1;
    char reason[200] = {0};
    const int32_t active0 = kiln_cfg_store_get_active_id();
    TEST_CHECK(kiln_cfg_store_save_current("Hot Ceiling", -1, &id, reason, sizeof(reason)), "setup: slot saved");
    static uint8_t blob[ZONES_CONFIG_BLOB_MAX_SIZE];
    static kiln_pkg_safety_t pico;
    uint16_t blen = 0, schema = 0;
    TEST_CHECK(kiln_cfg_store_get_full_package(id, blob, sizeof(blob), &blen, &pico, NULL, 0) &&
                   kiln_cfg_store_get_package_identity(id, NULL, &schema, NULL), "setup: slot read back");
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    TEST_CHECK(kiln_cfg_store_delete(id, true, reason, sizeof(reason)), "setup: slot removed again");
    (void)kiln_cfg_store_set_active_id_raw(active0, reason, sizeof(reason));

    /* the package asks for a 3000 C safety ceiling (the firmware allows 2500) */
    uint8_t at = 0;
    while (at < pico.count && pico.entries[at].param_id != 0x0104u) at++;
    if (at == pico.count) pico.count++;
    union { float f; uint32_t u; } v = {.f = 3000.0f};
    pico.entries[at].param_id = 0x0104u;
    pico.entries[at].type = KILNLINK_PARAM_TYPE_F32;
    pico.entries[at].flags = KILN_PKG_PARAM_FLAG_SET;
    pico.entries[at].value_bits = v.u;
    uint32_t hash = 0;
    char *pkg = (char *)malloc(KILN_PKG_JSON_MAX_LEN);
    char *body = (char *)malloc(KILN_PKG_JSON_MAX_LEN + 256);
    size_t plen = 0;
    TEST_CHECK(pkg && body && kiln_package_compute_hash(schema, blob, blen, &pico, &hash) &&
                   kiln_package_export_json("Hot Ceiling", schema, blob, blen, &pico, hash, 0x11223344u, pkg, KILN_PKG_JSON_MAX_LEN, &plen),
               "setup: package built");
    if (pkg && body) {
        snprintf(body, KILN_PKG_JSON_MAX_LEN + 256,
                 "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
                 "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
        const unit_pref_t unit0 = unit_pref_get();
        (void)unit_pref_set(UNIT_PREF_FAHRENHEIT);
        s_send_last_body[0] = '\0';
        run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
        TEST_CHECK(strstr(s_send_last_body, "(5432.0F)") != NULL && strstr(s_send_last_body, "4532.0F") != NULL,
                   "Fahrenheit chosen: 3000 C and 2500 C read 5432 F and 4532 F");
        TEST_CHECK(strchr(s_send_last_body, '\x01') == NULL, "no marker byte in the answer");
        (void)unit_pref_set(UNIT_PREF_CELSIUS);
        s_send_last_body[0] = '\0';
        run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
        TEST_CHECK(strstr(s_send_last_body, "(3000.0C)") != NULL && strstr(s_send_last_body, "2500.0C") != NULL &&
                       strchr(s_send_last_body, '\x01') == NULL, "Celsius chosen: plain Celsius, no marker byte");
        (void)unit_pref_set(unit0);
    }
    free(body);
    free(pkg);
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
}

/* BACKUP-GAPS F8: restoring onto the board that made the backup. */
static size_t f8_slot_count(void)
{
    kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
    return kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
}

static bool f8_restore_package(const char *pkg, char *err, size_t err_cap)
{
    char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
    if (body == NULL) {
        return false;
    }
    snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
             "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
    s_send_last_body[0] = '\0';
    run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
    bool ok = strstr(s_send_last_body, "\"ok\":true") != NULL;
    if (!ok) snprintf(err, err_cap, "%s", s_send_last_body);
    free(body);
    return ok;
}

static void test_f8_same_name_same_content_is_not_copied(void)
{
    TEST_SECTION("backup_import_apply -- BACKUP-GAPS F8: same name and same content (only the tuning counter differs) is not copied again; different content keeps the (2) copy");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    char reason[160] = {0};
    char err[200] = "";
    int32_t id_file = -1, id_board = -1;
    test_stub_kiln_cfg_export_content_clear_zones();
    test_stub_kiln_cfg_export_content_ensure_zone();
    test_stub_kiln_cfg_export_content_set_tuning_seq(0, 5);
    TEST_CHECK(kiln_cfg_store_save_current("Kiln B", -1, &id_file, reason, sizeof(reason)), "setup: the configuration as the file has it (counter 5)");
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    size_t plen = 0;
    TEST_CHECK(pkg != NULL && kiln_cfg_store_export_package_json(id_file, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason, sizeof(reason)),
               "setup: export the package under the name Kiln B");
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    TEST_CHECK(kiln_cfg_store_delete(id_file, true, reason, sizeof(reason)), "setup: the file's copy is gone from the board (the file still holds it), so only the content comparison can match the board's own Kiln B");
    test_stub_kiln_cfg_export_content_set_tuning_seq(0, 9);
    TEST_CHECK(kiln_cfg_store_save_current("Kiln B", -1, &id_board, reason, sizeof(reason)), "setup: the board's own Kiln B, autosaved since (counter 9)");
    const size_t before = f8_slot_count();
    if (pkg != NULL) {
        TEST_CHECK(f8_restore_package(pkg, err, sizeof(err)), "restore succeeds");
        TEST_CHECK(f8_slot_count() == before, "same name, same content: no copy was made");
    }
    /* Different content under the same name: the copy stays. */
    test_stub_kiln_cfg_export_content_set_zone_mask(0, 2);
    int32_t id_diff = -1;
    TEST_CHECK(kiln_cfg_store_save_current("Kiln D", -1, &id_diff, reason, sizeof(reason)), "setup: a different configuration");
    char *pkg2 = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    TEST_CHECK(pkg2 != NULL && kiln_cfg_store_export_package_json(id_diff, pkg2, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason, sizeof(reason)),
               "setup: export it under the name Kiln D");
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    TEST_CHECK(kiln_cfg_store_delete(id_diff, true, reason, sizeof(reason)), "setup: remove that slot, the file keeps the package");
    id_diff = -1;
    test_stub_kiln_cfg_export_content_set_zone_mask(0, 1);
    int32_t id_d2 = -1;
    TEST_CHECK(kiln_cfg_store_save_current("Kiln D", -1, &id_d2, reason, sizeof(reason)), "setup: the board's Kiln D with other content");
    const size_t before2 = f8_slot_count();
    if (pkg2 != NULL) {
        TEST_CHECK(f8_restore_package(pkg2, err, sizeof(err)), "second restore succeeds");
        printf("    F8 before %u after %u err [%s]\n", (unsigned)before2, (unsigned)f8_slot_count(), err);
        TEST_CHECK(f8_slot_count() == before2 + 1u, "same name, different content: the copy is made");
        char nm[KILN_CFG_NAME_MAX_LEN + 1];
        bool found_copy = false;
        kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
        size_t n = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
        for (size_t i = 0; i < n; i++) {
            snprintf(nm, sizeof(nm), "%s", rows[i].name);
            if (strcmp(nm, "Kiln D (2)") == 0) found_copy = true;
        }
        TEST_CHECK(found_copy, "and it is named with (2)");
    }
    free(pkg);
    free(pkg2);
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    int32_t ids[4] = {id_file, id_board, id_diff, id_d2};
    for (int i = 0; i < 4; i++) {
        if (ids[i] >= 0) (void)kiln_cfg_store_delete(ids[i], true, reason, sizeof(reason));
    }
    kiln_cfg_summary_t rows2[KILN_CFG_MAX_COUNT];
    size_t n2 = kiln_cfg_store_list(rows2, KILN_CFG_MAX_COUNT);
    for (size_t i = 0; i < n2; i++) (void)kiln_cfg_store_delete(rows2[i].id, true, reason, sizeof(reason));
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
}

/* OT-01 review LOW-1: active Act(X), non-active B(X), one skipped X entry named "Other": exactly one X slot is kept,
 * and it is the active one (kept anyway), so B is queued for deletion. */
static void test_ot01_mirror_skipped_claims_active_first(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 LOW-1: MIRROR skipped entry claims the active identity slot first");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    char reason[160] = {0};
    int32_t id_a = -1, id_b = -1;
    test_stub_kiln_cfg_export_content_clear_zones();
    TEST_CHECK(kiln_cfg_store_save_current("Other", -1, &id_a, reason, sizeof(reason)), "setup: X slot");
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    size_t plen = 0;
    TEST_CHECK(pkg != NULL && kiln_cfg_store_export_package_json(id_a, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &plen, reason,
                                                                 sizeof(reason)),
               "setup: X exports under the name Other");
    TEST_CHECK(kiln_cfg_store_rename_ex(id_a, "Empty Act", reason, sizeof(reason)), "setup: rename so no name matches");
    TEST_CHECK(kiln_cfg_store_save_current("Empty B", -1, &id_b, reason, sizeof(reason)), "setup: B (same identity)");
    TEST_CHECK(kiln_cfg_store_set_active_id_raw(id_a, reason, sizeof(reason)), "setup: Empty Act is active");
    {
        bool pa = false, pb = false;
        uint16_t sa = 0, sb = 1;
        uint32_t ha = 0, hb = 1;
        TEST_CHECK(kiln_cfg_store_get_package_identity(id_a, &pa, &sa, &ha) && pa &&
                       kiln_cfg_store_get_package_identity(id_b, &pb, &sb, &hb) && pb && sa == sb && ha == hb,
                   "setup: both slots carry the same populated package identity");
    }
    if (pkg != NULL) {
        char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
        snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
                 "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
                 "\"kiln_configs\":[{\"is_active\":false,\"package\":%s}]}", pkg);
        kiln_cfg_plan_t *mp = (kiln_cfg_plan_t *)calloc(1, sizeof(*mp));
        bool partial = false;
        char err[160] = "";
        if (mp != NULL) {
            TEST_CHECK(backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, true, -1, true, mp, &partial, err, sizeof(err)),
                       "MIRROR dry run proceeds");
            char *mo = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
            if (mo != NULL) {
                kiln_cfg_plan_render(mp, mo, KILN_CFG_PLAN_RENDER_CAP);
                TEST_CHECK(strstr(mo, "keep active \"Empty Act\"") != NULL, "the active slot is the one kept");
                TEST_CHECK(strstr(mo, "delete \"Empty B\"") != NULL, "B is queued for deletion");
                TEST_CHECK(strstr(mo, "its backup copy was skipped") == NULL, "no other slot is kept: exactly one board slot per skipped entry");
                free(mo);
            }
            free(mp);
        }
        free(body);
    }
    free(pkg);
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    int32_t ids[2] = {id_a, id_b};
    for (int i = 0; i < 2; i++) {
        if (ids[i] >= 0) {
            (void)kiln_cfg_store_delete(ids[i], true, reason, sizeof(reason));
        }
    }
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
}

/* F2/F4: merged-mask J7 cal refusal (both directions) and 1-based, J7-named sharing text. */
/* JSON fragments at file scope: unbalanced braces inside a string literal inside a test body defeat check_test_has_assertions brace counting. */
static const char j7mc_tail[] =
    "\"name\":\"Z\",\"relay_mask\":1,%s\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
    "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
    "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
    "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
    "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
    "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
    "\"cross_zone_max_delta_c\":0}";
static const char j7mc_head[] = "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[";

static void test_j7_merged_cal_and_share_text(void)
{
    TEST_SECTION("backup_import_apply -- F2 merged J7 cal refusal, F4 sharing message text");
    char body[3200], ent[1500], t[1400], t2[1400];
    char err[160];
    size_t n;
    /* Forward: no thermo_mask key, cal 2.0, live zone 0 is J7. */
    reset_stub_state();
    s_writes[0].thermo_mask = 8;
    snprintf(t, sizeof(t), j7mc_tail, "\"cal_offset_c\":2.0,");
    snprintf(body, sizeof(body), "%s{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", j7mc_head, t);
    err[0] = 0;
    TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "F2: cal on live J7 zone, no mask key, refused");
    TEST_CHECK(g_total_write_calls == 0, "F2: refused before any commit");
    TEST_CHECK(strstr(err, "J7") != NULL, "F2: refusal names J7");
    /* Reverse: mask 8, no cal key, live cal nonzero -> imports, cal zeroed. */
    reset_stub_state();
    s_writes[0].cal_offset_c = 3.0f;
    snprintf(t, sizeof(t), j7mc_tail, "\"thermo_mask\":8,");
    snprintf(body, sizeof(body), "%s{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", j7mc_head, t);
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "F2: J7 mask without cal key imports");
    TEST_CHECK(s_writes[0].thermo_mask == 8 && s_writes[0].cal_offset_c == 0.0f, "F2: live cal zeroed by J7 mask");
    /* F4: zone entries 1 and 2 (0-based) both claim channel 1 -> 1-based zones 1 and 2. */
    reset_stub_state();
    snprintf(t, sizeof(t), j7mc_tail, "\"thermo_mask\":2,");
    snprintf(ent, sizeof(ent), "{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s", t);
    n = (size_t)snprintf(body, sizeof(body), "%s%s", j7mc_head, ent);
    snprintf(ent, sizeof(ent), ",{\"index\":1,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", t);
    snprintf(body + n, sizeof(body) - n, "%s", ent);
    err[0] = 0;
    TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "F4: shared channel refused");
    TEST_CHECK(strstr(err, "TC1 is assigned to zone 1 and zone 2") != NULL, "F4: 1-based zone numbers");
    /* Merged: backup puts J7 on zone 0, live zone 1 already owns J7. */
    reset_stub_state();
    s_writes[1].thermo_mask = 8;
    snprintf(t, sizeof(t), j7mc_tail, "\"thermo_mask\":8,");
    snprintf(body, sizeof(body), "%s{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", j7mc_head, t);
    err[0] = 0;
    TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "F4: merged J7 overlap refused");
    TEST_CHECK(strstr(err, "the safety thermocouple (J7) would be assigned to zone 1 and zone 2") != NULL, "F4: J7 named, 1-based");
    /* LOW-5: live J7 zone 0 moves to channel 1 AND the entry sets cal 2.0 -> imports, cal ends at 2.0. */
    reset_stub_state();
    s_writes[0].thermo_mask = 8;
    s_writes[1].thermo_mask = 0; /* free channel 1 for the move */
    snprintf(t2, sizeof(t2), j7mc_tail, "\"thermo_mask\":2,\"cal_offset_c\":2.0,");
    snprintf(body, sizeof(body), "%s{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", j7mc_head, t2);
    err[0] = 0;
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "LOW-5: live J7 -> channel with cal imports");
    TEST_CHECK(s_writes[0].thermo_mask == 2 && s_writes[0].cal_offset_c == 2.0f, "LOW-5: cal ends at the new value");
    /* LOW-5: mask 8 plus nonzero cal in the same entry -> refused before any write. */
    reset_stub_state();
    snprintf(t2, sizeof(t2), j7mc_tail, "\"thermo_mask\":8,\"cal_offset_c\":2.0,");
    snprintf(body, sizeof(body), "%s{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,%s]}", j7mc_head, t2);
    err[0] = 0;
    TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "LOW-5: mask 8 + cal in one entry refused");
    TEST_CHECK(g_total_write_calls == 0, "LOW-5: refused before any write");
}

/* ZONES_CFG v28 (C1): model_source is optional on import (an older backup has none, so the
 * set_model default stands), committed after the model when present, refused outside 0..2 with
 * nothing written. */
static void test_model_source_optional_and_bounded(void)
{
    TEST_SECTION("backup_import_apply -- model_source optional, committed after the model, 0..2");
    static const char fmt[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,"
        "\"model_k_dc\":31.5,\"model_tau_s\":120,\"model_dead_time_s\":10,%s"
        "\"name\":\"Top\",\"relay_mask\":1,\"thermo_mask\":1,"
        "\"cal_offset_c\":0,\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
        "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0}]}";
    const char *cases[] = {"", "\"model_source\":2,", "\"model_source\":1,", "\"model_source\":3,",
                           "\"model_source\":-1,",
                           "\"model_source\":0,", "\"model_source\":2,"};
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_stub_state();
        char body[1600];
        snprintf(body, sizeof(body), fmt, cases[i]);
        if (i == 6) {
            char *kp = strstr(body, "\"model_k_dc\":31.5");
            if (kp) memcpy(kp, "\"model_k_dc\":0.00", 17); /* a source on a zone whose model k is 0 */
        }
        char err[160] = "";
        bool ok = test_backup_import_apply(body, err, sizeof(err));
        if (i == 6) {
            TEST_CHECK(ok && !s_writes[0].set_model_source_called,
                       "model_source 2 on a zone with k == 0 is coerced away in pass 1 (the setter would refuse it at commit)");
        } else if (i == 0) {
            TEST_CHECK(ok && !s_writes[0].set_model_source_called,
                       "absent model_source imports and leaves the set_model default alone");
        } else if (i == 1 || i == 2) {
            TEST_CHECK(ok && s_writes[0].set_model_source_called && s_writes[0].model_source == (i == 1 ? 2 : 1),
                       "in-range model_source is committed exactly");
        } else if (i == 5) {
            /* review fix: NONE on a model (k>0) is incoherent -> coerced, i.e. not applied over set_model's
             * ISOLATED default (the real setter refuses NONE with k>0) */
            TEST_CHECK(ok && !s_writes[0].set_model_source_called,
                       "model_source 0 on a model is coerced: the NONE override is never applied");
        } else {
            TEST_CHECK(!ok && g_total_write_calls == 0, "out-of-range model_source refused with nothing written");
        }
    }
}

/* ZONES_CFG v27: tc_sheath_tau_s is optional on import (older backups have
 * none and leave the live value alone), committed when present, and refused
 * out of range (0..600 s) before anything is written. */
static void test_sheath_tau_optional_and_bounded(void)
{
    TEST_SECTION("backup_import_apply -- tc_sheath_tau_s optional, committed, 0..600 s");
    static const char fmt[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,"
        "\"name\":\"Top\",\"relay_mask\":1,\"thermo_mask\":1,"
        "\"cal_offset_c\":0,%s\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
        "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0}]}";
    const char *cases[] = {"", "\"tc_sheath_tau_s\":240,", "\"tc_sheath_tau_s\":601,",
                           "\"tc_sheath_tau_s\":-1,", "\"tc_sheath_tau_s\":600,"};
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_stub_state();
        char body[1400];
        snprintf(body, sizeof(body), fmt, cases[i]);
        char err[160] = "";
        bool ok = test_backup_import_apply(body, err, sizeof(err));
        if (i == 0) {
            TEST_CHECK(ok && !s_writes[0].set_sheath_called, "absent tc_sheath_tau_s imports and leaves it alone");
        } else if (i == 1 || i == 4) {
            TEST_CHECK(ok && s_writes[0].set_sheath_called, "in-range tc_sheath_tau_s is committed");
            TEST_CHECK_NEAR(s_writes[0].tc_sheath_tau_s, i == 1 ? 240.0 : 600.0, 1e-6, "committed value exact");
        } else {
            TEST_CHECK(!ok && g_total_write_calls == 0, "out-of-range tc_sheath_tau_s refused with nothing written");
        }
    }
}

// this build as a restore file).
static void test_v2_body_without_sentinel_imports(void)
{
    TEST_SECTION("backup_import_apply -- v2 body with no \"_\" sentinel key imports cleanly (new export shape)");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,"
        "\"name\":\"Top\",\"relay_mask\":1,\"thermo_mask\":1,"
        "\"cal_offset_c\":0,\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
        "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    (void)err;
    TEST_CHECK(ok, "a well-formed v2 zone entry with no sentinel key must import");
    TEST_CHECK(s_writes[0].set_pid_called, "pid gains committed");
    TEST_CHECK(s_writes[0].set_xzone_called, "the real last key, cross_zone_max_delta_c, was reached and committed");
}

static void test_v2_body_with_stale_sentinel_still_imports(void)
{
    TEST_SECTION("backup_import_apply -- v2 body WITH the old \"_\":0 sentinel still imports (bench firmware's export)");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05,"
        "\"name\":\"Top\",\"relay_mask\":1,\"thermo_mask\":1,"
        "\"cal_offset_c\":0,\"max_ramp_c_per_hr\":100,\"sanity_rate_c_per_min\":0,\"control_mode\":0,"
        "\"max_temp_c\":1300,\"min_temp_c\":-20,\"heater_window_ms\":1000,"
        "\"heater_min_on_ms\":0,\"heater_min_off_ms\":0,"
        "\"guard_wrong_dir_window_s\":0,\"guard_wrong_dir_rate_c_per_min\":0,\"guard_off_settle_s\":0,"
        "\"guard_runaway_rate_c_per_min\":0,\"guard_runaway_margin_c\":0,\"guard_drift_period_s\":0,"
        "\"guard_sensor_fault_debounce_ticks\":0,\"guard_frozen_window_s\":0,"
        "\"cross_zone_max_delta_c\":0,\"_\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    (void)err;
    TEST_CHECK(ok, "an old-shaped v2 zone entry carrying the now-removed \"_\":0 sentinel must still import "
                  "under this build");
    TEST_CHECK(s_writes[0].set_pid_called, "pid gains committed even with the stale sentinel key present");
    TEST_CHECK(s_writes[0].set_xzone_called, "cross_zone_max_delta_c still committed despite the trailing junk key");
}

// FIX 3: json_field_str() silently truncates to cap-1 bytes with no way to
// tell the caller it did so -- before this fix, the profile-name buffer was
// sized exactly PROFILE_NAME_MAX_LEN+1, so an overlong name came back
// pre-truncated to a fit and there was no length check at all to catch it
// (the interactive POST /api/profile path rejects the identical input via
// http_form_find_field()'s -2 return -- import silently accepted what that
// path refuses). Modeled directly on test_overlong_zone_name_rejected()
// above, which solves the identical problem for zone names.
static void test_overlong_profile_name_rejected(void)
{
    TEST_SECTION("backup_import_apply -- an overlong profile name is rejected, nothing written (FIX 3)");
    reset_stub_state();

    // PROFILE_NAME_MAX_LEN is 15; this name is well past it.
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":[{\"id\":0,\"name\":\"ThisNameIsWayTooLongForOneProfile\",\"zone_mask\":1,"
        "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
        "\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "BACKUP-GAPS F1: an unreadable profile no longer refuses the whole file");
    TEST_CHECK(plan_has_line(&s_test_backup_plan, "name too long"), "the skipped profile is named with the reason");
    TEST_CHECK(g_profile_save_calls == 0, "the profile with the overlong name is never stored");
}

// Positive control, sibling to the rejection test above: a name whose length
// is EXACTLY PROFILE_NAME_MAX_LEN (the boundary, not one over it) must still
// import -- proves the fix's ">" check, not ">=", and that it isn't
// over-rejecting valid input at the limit.
static void test_profile_name_at_limit_accepted(void)
{
    TEST_SECTION("backup_import_apply -- a profile name exactly at PROFILE_NAME_MAX_LEN is accepted (FIX 3)");
    reset_stub_state();

    // PROFILE_NAME_MAX_LEN is 15 -- this name is exactly 15 characters.
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":[{\"id\":0,\"name\":\"ExactlyFifteenC\",\"zone_mask\":1,"
        "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
        "\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(strlen("ExactlyFifteenC") == PROFILE_NAME_MAX_LEN, "test setup sanity: name is exactly at the limit");
    TEST_CHECK(ok, "a name exactly at the limit must be accepted, not rejected as \"too long\"");
    TEST_CHECK(g_profile_save_calls == 1, "the profile was committed");
    TEST_CHECK(strcmp(g_last_saved_profile.name, "ExactlyFifteenC") == 0, "the full, untruncated name was written");
}

// PROFILE_SLOTS_100.md section 7 task 7: a backup carrying exactly
// PROFILES_MAX_COUNT profiles must import in full, and one carrying
// PROFILES_MAX_COUNT+1 must be refused BY NAME (the explicit
// "backup has more than %u profiles" count check a few lines above, not an
// overflow of the heap-allocated `candidates[]` array -- see
// backup_import_apply()'s comment for why that array is heap, not stack,
// allocated in the first place). Both counts are derived from the constant
// so this test passes unchanged whether PROFILES_MAX_COUNT is today's 8 or
// the 100 a sibling, concurrently-running worktree is raising it to.
//
// Builds a body with `count` profile entries, ids 0..count-1, each a
// minimal-but-valid profile (one segment, zone_mask 1 -- valid for the
// thermo_count=3 default reset_stub_state() below leaves in place).
static char *build_many_profiles_body(unsigned count)
{
    // "{\"id\":N,\"name\":\"pN\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,"
    //  "\"ramp_c_per_hr\":50,\"dwell_min\":30}]}," is comfortably under 128 B
    // even at 3-digit ids; +256 for the envelope.
    size_t cap = (size_t)count * 128 + 256;
    char *body = malloc(cap);
    TEST_CHECK(body != NULL, "test setup: malloc for many-profiles body must succeed");
    size_t off = 0;
    off += (size_t)snprintf(body + off, cap - off,
                            "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[");
    for (unsigned i = 0; i < count; i++) {
        off += (size_t)snprintf(body + off, cap - off,
                                "%s{\"id\":%u,\"name\":\"p%u\",\"zone_mask\":1,"
                                "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}",
                                i == 0 ? "" : ",", i, i);
    }
    snprintf(body + off, cap - off, "],\"zones\":[]}");
    return body;
}

static void test_import_exactly_max_count_profiles_succeeds(void)
{
    TEST_SECTION("backup_import_apply -- exactly PROFILES_MAX_COUNT profiles all import");
    reset_stub_state();

    char *body = build_many_profiles_body(PROFILES_MAX_COUNT);
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    free(body);

    TEST_CHECK(ok, "a backup with exactly PROFILES_MAX_COUNT profiles must be accepted");
    TEST_CHECK(g_profile_save_calls == PROFILES_MAX_COUNT,
              "every one of the PROFILES_MAX_COUNT profiles must be saved, none dropped");
}

static void test_import_over_max_count_profiles_refused(void)
{
    TEST_SECTION("backup_import_apply -- PROFILES_MAX_COUNT+1 profiles refused by name, nothing written");
    reset_stub_state();

    char *body = build_many_profiles_body(PROFILES_MAX_COUNT + 1);
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    free(body);

    TEST_CHECK(!ok, "a backup with PROFILES_MAX_COUNT+1 profiles must be refused");
    TEST_CHECK(strstr(err, "more than") != NULL,
              "refused by the explicit count check (\"backup has more than N profiles\"), "
              "not silently truncated or an overflow");
    TEST_CHECK(g_profile_save_calls == 0, "nothing written -- refusal happens in validation, before any commit");
    TEST_CHECK(g_total_write_calls == 0, "no other setter ran either");
}

// LIVE_EDIT_WORKING_SLOT_ID is defined as PROFILES_MAX_COUNT itself
// (live_profile.h) -- the reserved slot sits exactly one past the last real
// user id. An import naming that id, or any id further out, must be
// rejected by the same "id out of range (0-PROFILES_MAX_COUNT-1)" check a
// plain out-of-range id gets; it must never reach profiles_http_save().
static void test_import_live_edit_slot_id_rejected(void)
{
    TEST_SECTION("backup_import_apply -- an id naming the live-edit slot is rejected, not written");
    reset_stub_state();

    char body[256];
    snprintf(body, sizeof(body),
            "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
            "\"profiles\":[{\"id\":%u,\"name\":\"live\",\"zone_mask\":1,"
            "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
            "\"zones\":[]}",
            (unsigned)LIVE_EDIT_WORKING_SLOT_ID);
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "id == LIVE_EDIT_WORKING_SLOT_ID (== PROFILES_MAX_COUNT): the entry is skipped, the restore goes on");
    TEST_CHECK(plan_has_line(&s_test_backup_plan, "id out of range"), "skipped by the id-range check, naming the problem");
    TEST_CHECK(g_profile_save_calls == 0, "the live-edit slot is never written by a backup import");
}

static void test_import_id_past_max_count_rejected(void)
{
    TEST_SECTION("backup_import_apply -- an id well past PROFILES_MAX_COUNT is rejected, not written");
    reset_stub_state();

    char body[256];
    snprintf(body, sizeof(body),
            "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
            "\"profiles\":[{\"id\":%u,\"name\":\"far\",\"zone_mask\":1,"
            "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
            "\"zones\":[]}",
            (unsigned)PROFILES_MAX_COUNT + 5);
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "an id well past PROFILES_MAX_COUNT: the entry is skipped, the restore goes on");
    TEST_CHECK(plan_has_line(&s_test_backup_plan, "id out of range"), "skipped by the id-range check, naming the problem");
    TEST_CHECK(g_profile_save_calls == 0, "nothing written for an out-of-range id");
}

// Opus review of 5dd23944 finding B: backup_import_apply()'s pass 2 used to
// commit profiles one at a time, so a name collision discovered mid-batch
// (profiles_http_save() now runs live_edit_name_collides() too, same as the
// interactive POST /api/profile path) left entries 0..i-1 already written --
// a board holding two same-named slots, exported then re-imported, aborted
// half-applied instead of either fully applying or fully refusing. The three
// tests below drive the new pass-1 pre-check (backup_import.c, the
// "Pass 1a-dup" block) that refuses the WHOLE import up front instead.

static void test_import_intra_batch_duplicate_name_refused_nothing_written(void)
{
    TEST_SECTION("backup_import_apply -- two candidates with the same name in one import refused, nothing written");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":["
        "{\"name\":\"Bisque\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]},"
        "{\"name\":\"bisque\",\"zone_mask\":1,\"segments\":[{\"target_c\":200,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}"
        "],\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "two candidates normalizing to the same name (case-insensitive) must refuse the whole import");
    TEST_CHECK(strstr(err, "duplicate name within this import") != NULL,
              "error names the actual problem (intra-batch duplicate), not a generic failure");
    TEST_CHECK(g_profile_save_calls == 0, "neither candidate may be written -- refusal happens in pass 1, before pass 2 commits anything");
    TEST_CHECK(g_total_write_calls == 0, "no other setter ran either");
}

static void test_import_name_collides_with_existing_non_overwritten_slot_refused(void)
{
    TEST_SECTION("backup_import_apply -- candidate name collides with an existing slot this import will NOT overwrite -- refused");
    reset_stub_state();

    // Slot 3 already holds "Bisque" on the board. The import brings in a
    // new, unnumbered ("first free slot") candidate also named "Bisque" --
    // it will land in whichever slot is first free (not 3), so this is a
    // genuine collision with a slot the import leaves untouched, exactly
    // profiles_http_save()'s own interactive-path rule.
    profile_t existing;
    memset(&existing, 0, sizeof(existing));
    strncpy(existing.name, "Bisque", sizeof(existing.name) - 1);
    test_stub_profiles_set(3, &existing);

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":["
        "{\"name\":\"Bisque\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}"
        "],\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a candidate colliding with an existing, non-overwritten board slot must refuse the whole import");
    TEST_CHECK(g_profile_save_calls == 0, "nothing written -- refused in pass 1, before pass 2 commits anything");
}

static void test_import_name_overwriting_the_slot_holding_that_name_allowed(void)
{
    TEST_SECTION("backup_import_apply -- candidate overwrites the very slot already holding that name -- allowed");
    reset_stub_state();

    // Slot 3 already holds "Bisque". This import explicitly targets id 3
    // (has_id) with the SAME name -- exactly profiles_http_save()'s own
    // exclude_id rule: a slot is never a collision with its own current
    // contents.
    profile_t existing;
    memset(&existing, 0, sizeof(existing));
    strncpy(existing.name, "Bisque", sizeof(existing.name) - 1);
    test_stub_profiles_set(3, &existing);

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":["
        "{\"id\":3,\"name\":\"Bisque\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}"
        "],\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "overwriting the same slot that already holds this exact name must be allowed, not refused");
    TEST_CHECK(g_profile_save_calls == 1, "the one candidate must actually be written");
}

// Opus review of 5dd23944, finding 2: the pass-1 write_ids[] simulation used
// to mark EVERY has_id candidate's slot used FIRST, then allocate first-free
// slots for the remaining candidates in a SECOND pass -- but pass 2's real
// commit loop (backup_import_apply()'s "Pass 2: everything validated --
// commit") processes candidates in plain candidate ORDER, has_id and !has_id
// interleaved. That two-pass shape lets an unnumbered candidate appearing
// BEFORE a has_id candidate simulate landing on a DIFFERENT first-free slot
// than the one pass 2 will actually give it (pass 2's own first-free
// allocation, inside profiles_http_save(), only ever sees the has_id
// reservations of candidates already committed so far -- exactly what the
// single-loop simulation now matches, and the old two-pass one did not).
// This is the reviewer's own worked example: board slot 0 used, slot 1
// free, slot 3 holds "A". candidates[0] (no id, "A") would land on slot 1
// under the correct (and now real) simulation -- colliding with slot 3's
// existing "A" -- so this refuses in pass 1 with zero writes.
static void test_import_write_ids_sim_matches_pass2_commit_order(void)
{
    TEST_SECTION("backup_import_apply -- pass-1 write_ids[] simulation must match pass 2's exact commit "
                 "order (Opus review of 5dd23944, finding 2) -- reviewer's example refuses in pass 1, "
                 "zero writes");
    reset_stub_state();

    profile_t slot0;
    memset(&slot0, 0, sizeof(slot0));
    strncpy(slot0.name, "Other", sizeof(slot0.name) - 1);
    test_stub_profiles_set(0, &slot0); // "slot 0 used"
    // slot 1 left unset -- "slot 1 free"

    profile_t slot3;
    memset(&slot3, 0, sizeof(slot3));
    strncpy(slot3.name, "A", sizeof(slot3.name) - 1);
    test_stub_profiles_set(3, &slot3); // "slot 3 holds \"A\""

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":["
        "{\"name\":\"A\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]},"
        "{\"id\":1,\"name\":\"Q\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}"
        "],\"zones\":[]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "the reviewer's example (no-id \"A\" ahead of id:1 \"Q\", with slot 3 already \"A\") "
                    "must be refused in pass 1");
    TEST_CHECK(g_profile_save_calls == 0, "nothing may be written -- refused before pass 2 commits anything");
}

// PROFILESFX11 LOW-1: a target slot with an unreadable rev floor is refused in pass 1: no zones/aux/prefs/profile
// write lands first. A no-id candidate skips rev-unknown slots in the first-free simulation.
static void test_import_rev_unknown_target_refused_nothing_written(void)
{
    TEST_SECTION("PROFILESFX11 LOW-1: backup import naming a rev-unknown slot refuses in pass 1, zero writes");
    reset_stub_state();
    memset(s_profile_rev_unknown, 0, sizeof(s_profile_rev_unknown));
    s_profile_rev_unknown[2] = true;
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":["
        "{\"id\":2,\"name\":\"Q\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}"
        "],\"zones\":[]}";
    char err[160] = {0};
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(!ok, "import onto a rev-unknown slot is refused");
    TEST_CHECK(strcmp(err, PROFILES_SAVE_ERR_STORE_UNREADABLE) == 0, "refusal is the store-unreadable text");
    TEST_CHECK(g_profile_save_calls == 0, "no profile written");
    TEST_CHECK(g_total_write_calls == 0, "no zones/aux/prefs write landed before the refusal (no partial write)");

    // No-id candidate: slot 0 free but rev-unknown -> the first-free simulation skips it, so the import succeeds.
    reset_stub_state();
    memset(s_profile_rev_unknown, 0, sizeof(s_profile_rev_unknown));
    s_profile_rev_unknown[0] = true;
    const char *body2 =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":[{\"name\":\"Q\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
        "\"zones\":[]}";
    ok = test_backup_import_apply(body2, err, sizeof(err));
    TEST_CHECK(ok, "a no-id candidate imports when another slot is free");

    // Every slot rev-unknown -> "storage full" in pass 1, zero writes.
    reset_stub_state();
    for (uint8_t i = 0; i < PROFILES_MAX_COUNT; i++) s_profile_rev_unknown[i] = true;
    ok = test_backup_import_apply(body2, err, sizeof(err));
    TEST_CHECK(!ok && strstr(err, "storage full") != NULL, "all slots unreadable: refused as storage full");
    TEST_CHECK(g_profile_save_calls == 0 && g_total_write_calls == 0, "nothing written");
    memset(s_profile_rev_unknown, 0, sizeof(s_profile_rev_unknown));
}

// Opus review of 5dd23944, finding 1/BLOCKER: importing a backup containing
// a profile named after a builtin's code must succeed -- before this fix,
// backup_import.c's pass-1 dup-name check scanned the builtin catalogue
// unconditionally (via live_edit_name_collides()), so a backup taken from a
// board that had legitimately "Copy builtin"-ed a schedule (or was hand-
// edited/restored) refused the WHOLE restore, not just that one entry.
static void test_import_allows_profile_named_like_a_builtin(void)
{
    TEST_SECTION("backup_import_apply -- a profile named after a builtin's code imports successfully "
                 "(Opus review of 5dd23944, finding 1 -- this used to refuse the whole restore)");
    reset_stub_state();
    g_fake_builtin_on = true; // g_fake_builtin_entry's code is "C6DHSC" -- see the stub above

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":["
        "{\"name\":\"c6dhsc\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}"
        "],\"zones\":[]}";
    char err[160];
    const uint32_t epoch_before = live_profile_change_epoch();
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a candidate whose name matches a builtin's code must import, not be refused");
    TEST_CHECK(g_profile_save_calls == 1, "the one candidate must actually be written");
    TEST_CHECK(live_profile_change_epoch() != epoch_before, "WP10 follow-up: a restore that wrote profiles moves the profile change epoch (cached cone offer must not survive it)");

    g_fake_builtin_on = false;
}

// RELEASE_HARDENING.md item 7, "import of a deliberately hostile
// config": the individual rejection tests above (malformed body, wrong
// kind, too-new version, out-of-range model, overlong zone/profile name)
// each prove ONE shape is refused, but the actual release gate --
// "no such input can produce a bootable state that will command heat" --
// was never stated as its own assertion; it had to be inferred by reading
// all of them together (see docs/audits/
// release_hardening_plan_verify_1_2_5_7_8_2026-09-16.md, blocker 7). This
// test states that property directly, in one place, over every hostile
// shape this file already knows how to construct: for each, backup_import_
// apply() must both refuse (ok == false) AND leave the zero-write invariant
// intact -- g_total_write_calls and g_profile_save_calls (the two sinks
// that could otherwise persist a value a later boot would read back and
// command heat from) both stay at zero. A body that got this wrong
// (accepted, or partially committed before failing) would slip
// past the per-shape tests above only if a future edit added a new hostile
// shape without a matching rejection test for it -- this test is a single
// choke point that would still catch a REGRESSION in any of the shapes
// already listed here, which is exactly the gap the audit named.
// HTTP fuzz campaign part 2 (docs/audits/HTTP_PARSER_TEST_FINDINGS_2026-10-09.md): hostile body shapes
// the existing release-gate list does not cover -- every proper prefix of a valid body, wrong JSON types,
// huge arrays, very deep nesting, duplicate keys, out-of-range topology indices. All must be refused
// with nothing written.
static void bi_fuzz_expect_refused_with(const char *label, const char *body, const char *reason)
{
    char err[256] = "";
    reset_stub_state();
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    char msg[300];
    snprintf(msg, sizeof(msg), "fuzz: %s: refused", label);
    TEST_CHECK(!ok, msg);
    if (reason != NULL) {
        snprintf(msg, sizeof(msg), "fuzz: %s: refusal reason contains \"%s\"", label, reason);
        TEST_CHECK(strstr(err, reason) != NULL, msg);
    }
    snprintf(msg, sizeof(msg), "fuzz: %s: nothing written", label);
    TEST_CHECK(g_total_write_calls == 0 && g_profile_save_calls == 0, msg);
}

static void bi_fuzz_expect_refused(const char *label, const char *body)
{
    bi_fuzz_expect_refused_with(label, body, NULL);
}

static void test_fuzz_hostile_backup_shapes(void)
{
    TEST_SECTION("backup_import_apply -- fuzz: truncation, wrong types, huge arrays, deep nesting, duplicates");
    static const char valid[] =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[{\"id\":0,\"name\":\"P\",\"zone_mask\":1,"
        "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}";
    size_t vl = strlen(valid);
    static char pre[512];
    for (size_t n = 0; n < vl; n++) {
        memcpy(pre, valid, n);
        pre[n] = '\0';
        char label[48];
        snprintf(label, sizeof(label), "prefix of %zu/%zu bytes", n, vl);
        bi_fuzz_expect_refused(label, pre);
    }
    bi_fuzz_expect_refused("empty body", "");
    bi_fuzz_expect_refused("F5 profiles is an object",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":{},\"zones\":[]}");
    bi_fuzz_expect_refused("F5 zones is a string",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":\"x\"}");
    bi_fuzz_expect_refused("F6 duplicate kind",
        "{\"kind\":\"kilnctl_backup\",\"kind\":\"x\",\"version\":2,\"profiles\":[],\"zones\":[]}");
    bi_fuzz_expect_refused("F6 duplicate version",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"version\":9999,\"profiles\":[],\"zones\":[]}");
    bi_fuzz_expect_refused("trailing garbage after the document",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[]} x");
    bi_fuzz_expect_refused("zone entry is a number",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[5]}");
    bi_fuzz_expect_refused("zone index is a string",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":\"0\",\"pid_kp\":1}]}");
    bi_fuzz_expect_refused("pid_kp is a string",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":\"9\",\"pid_ki\":0,\"pid_kd\":0}]}");
    bi_fuzz_expect_refused("pid_kp is null",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":null,\"pid_ki\":0,\"pid_kd\":0}]}");
    bi_fuzz_expect_refused_with("version is a string",
        "{\"kind\":\"kilnctl_backup\",\"version\":\"2\",\"profiles\":[],\"zones\":[]}",
        "unsupported backup version");
    bi_fuzz_expect_refused("kind is a number", "{\"kind\":5,\"version\":2,\"profiles\":[],\"zones\":[]}");
    bi_fuzz_expect_refused("top level is an array", "[{\"kind\":\"kilnctl_backup\"}]");
    bi_fuzz_expect_refused("zone index 99999999999",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":99999999999,\"pid_kp\":1}]}");
    bi_fuzz_expect_refused("zone index -1",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":-1,\"pid_kp\":1}]}");
    bi_fuzz_expect_refused("pid_kp 1e999",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1e999,\"pid_ki\":0,\"pid_kd\":0}]}");
    bi_fuzz_expect_refused("ct_mask 256",
        "{\"kind\":\"kilnctl_backup\",\"version\":6,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"ct_mask\":256}]}");
    bi_fuzz_expect_refused("ct_mask -1",
        "{\"kind\":\"kilnctl_backup\",\"version\":6,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"ct_mask\":-1}]}");
    bi_fuzz_expect_refused("ct_mask string",
        "{\"kind\":\"kilnctl_backup\",\"version\":6,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"ct_mask\":\"3\"}]}");

    /* Review 15 LOW-4: positive controls. Each hostile shape above now carries all three gains, so it is refused
     * by the check its label names; these prove the same shapes with a GOOD value are accepted, i.e. the refusal is
     * about the one field, not a missing gain. */
    {
        char err[256] = "";
        reset_stub_state();
        TEST_CHECK(test_backup_import_apply(valid, err, sizeof(err)), "fuzz control: the full valid body is accepted");
        reset_stub_state();
        TEST_CHECK(test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
                                            "\"zones\":[{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0}]}",
                                            err, sizeof(err)),
                   "fuzz control: a numeric pid_kp with all three gains is accepted");
        reset_stub_state();
        TEST_CHECK(test_backup_import_apply("{\"kind\":\"kilnctl_backup\",\"version\":6,\"profiles\":[],"
                                            "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
                                            "\"ct_mask\":3}]}",
                                            err, sizeof(err)),
                   "fuzz control: an in-range ct_mask with all three gains is accepted");
    }

    /* huge zones array: 5000 entries of the same index (duplicate AND over any topology) */
    static char big[400000];
    size_t o = (size_t)snprintf(big, sizeof(big),
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[");
    for (int i = 0; i < 5000 && o + 80 < sizeof(big); i++) {
        o += (size_t)snprintf(big + o, sizeof(big) - o, "%s{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}",
                              i ? "," : "");
    }
    snprintf(big + o, sizeof(big) - o, "]}");
    bi_fuzz_expect_refused("5000 zone entries", big);

    /* deep nesting: must not blow the stack, must be refused */
    o = (size_t)snprintf(big, sizeof(big), "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[");
    for (int i = 0; i < 100000 && o + 8 < sizeof(big) / 2; i++) big[o++] = '[';
    for (int i = 0; i < 100000 && o + 8 < sizeof(big); i++) {
        if (big[o - 1] == '[' && i >= 0) { /* close as many as opened */ }
    }
    {
        size_t opened = o - strlen("{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[");
        for (size_t i = 0; i < opened; i++) big[o++] = ']';
        snprintf(big + o, sizeof(big) - o, "]}");
    }
    bi_fuzz_expect_refused("100000-deep nested arrays", big);
    o = (size_t)snprintf(big, sizeof(big), "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":[");
    for (int i = 0; i < 20000 && o + 16 < sizeof(big); i++) o += (size_t)snprintf(big + o, sizeof(big) - o, "{\"a\":");
    snprintf(big + o, sizeof(big) - o, "1");
    bi_fuzz_expect_refused("deep unterminated object nesting", big);

    /* duplicate keys at top level: the second must not smuggle a bad version past the first */
    /* F5/F6: "duplicate kind, second wrong" is accepted today; see findings doc. */
    /* F5/F6: "duplicate version, second future" is accepted today; see findings doc. */
    bi_fuzz_expect_refused("duplicate zone index in one import",
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0},{\"index\":0,\"pid_kp\":2,\"pid_ki\":0,\"pid_kd\":0}]}");
    bi_fuzz_expect_refused("embedded raw NUL after kind (string cut)",
        "{\"kind\":\"kilnctl_backup\"\0,\"version\":2,\"profiles\":[],\"zones\":[]}");
}

static void test_no_hostile_backup_input_produces_a_bootable_heat_commanding_state(void)
{
    TEST_SECTION("backup_import_apply -- release gate: no hostile input shape writes anything at all");

    static const char *const kHostileBodies[] = {
        // truncated / malformed JSON
        "{",
        // wrong "kind"
        "{\"kind\":\"something_else\",\"version\":2,\"profiles\":[],\"zones\":[]}",
        // version newer than this firmware's BACKUP_FORMAT_VERSION (7)
        "{\"kind\":\"kilnctl_backup\",\"version\":8,\"profiles\":[],\"zones\":[]}",
        // a version number "from the future", far past anything ever issued
        "{\"kind\":\"kilnctl_backup\",\"version\":9999,\"profiles\":[],\"zones\":[]}",
        // valid JSON, in-range "kind"/"version", but a value outside the
        // validated model range for one zone
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"model_k_dc\":999999,\"model_tau_s\":100,\"model_dead_time_s\":30}]}",
        // an overlong zone name, otherwise well-formed
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"name\":\"ThisNameIsWayTooLongForOneZone\"}]}",
        // a self-referencing settings_source -- structurally valid JSON,
        // individually in-range values, only wrong as a whole
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"settings_source\":1}]}",
    };
    /* Expected refusal reason per body (NULL = any refusal): the version bodies must hit the version check, the
     * profile-name body the name check (not a topology refusal that would shadow it). */
    static const char *const kHostileReasons[] = {
        NULL, "not a kilnCtl backup", "unsupported backup version", "unsupported backup version",
        "exceeds this firmware", "name too long", "settings_source",
    };
    _Static_assert(sizeof(kHostileReasons) / sizeof(kHostileReasons[0]) == 7, "one reason per hostile body");

    for (size_t i = 0; i < sizeof(kHostileBodies) / sizeof(kHostileBodies[0]); i++) {
        reset_stub_state();
        char err[160];
        bool ok = test_backup_import_apply(kHostileBodies[i], err, sizeof(err));

        char msg[256];
        snprintf(msg, sizeof(msg), "hostile body #%zu must be refused, not accepted", i);
        TEST_CHECK(!ok, msg);

        snprintf(msg, sizeof(msg),
                 "hostile body #%zu: no zone setter may have run -- a partial commit before "
                 "the refusal is exactly the shape that could leave a bootable-and-heat-"
                 "commanding config behind", i);
        TEST_CHECK(g_total_write_calls == 0, msg);

        if (kHostileReasons[i] != NULL) {
            snprintf(msg, sizeof(msg), "hostile body #%zu: refused for the expected reason", i);
            TEST_CHECK(strstr(err, kHostileReasons[i]) != NULL, msg);
        }

        snprintf(msg, sizeof(msg), "hostile body #%zu: no profile may have been saved", i);
        TEST_CHECK(g_profile_save_calls == 0, msg);
    }
}

// ---------------------------------------------------------------------------
// Version 3 (2026-08-30): PID_EXPANSION_PLAN.md Phase 2/4's four new fields
// -- fuzzy_strength_pct, coupling_coeff, coupling_neighbor_zone,
// settings_source.
//
// Version 4 (2026-08-30, same-day follow-up, ZONES_CFG_VERSION 10->11): the
// coupling_coeff/coupling_neighbor_zone pair is replaced by indexed
// coupling_c0..coupling_cN-1 keys -- see BACKUP_FORMAT_VERSION's own 3->4
// comment in backup_http.c.
// ---------------------------------------------------------------------------

static void test_bw04_malformed_present_coupling_cell_refuses_import(void)
{
    TEST_SECTION("BW-04 -- a coupling cell key that is present but not a valid number refuses the whole import");
    static const char *bad_vals[] = { "null", "\"3.3\"", "\"0.3x\"" };
    static const char *keys[] = { "coupling_c0", "coupling_tau_c0", "coupling_dead_time_c0" };
    for (unsigned k = 0; k < 3; k++) {
        for (unsigned v = 0; v < 3; v++) {
            reset_stub_state();
            char body[400];
            snprintf(body, sizeof(body),
                     "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
                     "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
                     "\"%s\":%s,\"coupling_c2\":3.332,\"settings_source\":0}]}",
                     keys[k], bad_vals[v]);
            char err[160];
            err[0] = 0;
            bool ok = test_backup_import_apply(body, err, sizeof(err));
            TEST_CHECK(!ok, "BW-04: malformed present coupling cell is refused, not silently kept");
            TEST_CHECK(strstr(err, keys[k]) != NULL, "BW-04: the refusal names the cell key");
            TEST_CHECK(!s_writes[1].set_coupling_cell_called[2], "BW-04: nothing of that entry was committed");
        }
    }
}

static void test_v4_new_fields_round_trip_distinct_values(void)
{
    TEST_SECTION("backup_import_apply -- fuzzy_strength_pct/coupling_c0../settings_source all set to "
                 "distinctive non-default values, committed exactly, per cell");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"fuzzy_strength_pct\":37.25,\"coupling_c0\":10.887,\"coupling_c2\":3.332,"
        "\"settings_source\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed version-4 zone entry must import");
    TEST_CHECK(s_writes[1].set_fuzzy_strength_called, "fuzzy_strength_pct was committed");
    TEST_CHECK_NEAR(s_writes[1].fuzzy_strength_pct, 37.25, 1e-6, "fuzzy_strength_pct comes back exactly");
    TEST_CHECK(s_writes[1].set_coupling_cell_called[0], "cell 0 was committed");
    TEST_CHECK(s_writes[1].set_coupling_cell_called[2], "cell 2 was committed");
    TEST_CHECK(!s_writes[1].set_coupling_cell_called[1], "the diagonal cell (1, zone 1's own index) was NOT touched");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[0], 10.887, 1e-6,
                    "coupling_coeff[0] comes back exactly -- the bench-measured c(1->0)");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[2], 3.332, 1e-6,
                    "coupling_coeff[2] comes back exactly, DISTINCT from coupling_coeff[0] -- the "
                    "whole point of the 10->11 widening, round-tripped through a real import");
    TEST_CHECK(s_writes[1].set_settings_source_called[SRC_GROUP_LIMITS], "settings_source was committed");
    TEST_CHECK(s_writes[1].settings_source[SRC_GROUP_LIMITS] == 0, "settings_source comes back exactly (zone 1 copies zone 0)");
}

// ZONES_CFG_VERSION 14->15 (PID_EXPANSION_PLAN.md 3.2 follow-up): the
// coupling identification's own diagonal cell, coupling_diag_k_dc -- ordinary
// optional-field convention, no BACKUP_FORMAT_VERSION bump (see backup_http.c's
// own comment on the matching parse/commit).
static void test_coupling_diag_k_dc_round_trips_distinct_value(void)
{
    TEST_SECTION("backup_import_apply -- coupling_diag_k_dc committed exactly, distinct from "
                 "fuzzy_strength_pct/coupling_c0 in the same entry");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"fuzzy_strength_pct\":37.25,\"coupling_c0\":10.887,"
        "\"coupling_diag_k_dc\":21.6,\"settings_source\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed coupling_diag_k_dc entry must import");
    TEST_CHECK(s_writes[1].set_coupling_diag_k_dc_called, "coupling_diag_k_dc was committed");
    TEST_CHECK_NEAR(s_writes[1].coupling_diag_k_dc, 21.6, 1e-6,
                    "coupling_diag_k_dc comes back exactly, DISTINCT from fuzzy_strength_pct/coupling_c0 "
                    "in the same entry");
}

static void test_v2_body_imports_new_fields_default_floats_zero_source_custom(void)
{
    TEST_SECTION("backup_import_apply -- an OLDER-format (v2) backup, with none of the four new keys, "
                 "must still import: the three floats land at 0, and settings_source lands at "
                 "ZONE_SETTINGS_SOURCE_CUSTOM (0xFF), NEVER 0 -- 0 is a real, different value "
                 "(\"copies zone 0's settings\")");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":2,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a version-2-shaped body (no v3-only keys) must import cleanly under the v3 reader");
    TEST_CHECK(!s_writes[0].set_fuzzy_strength_called, "no fuzzy_strength_pct key present -- setter must not run");
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        TEST_CHECK(!s_writes[0].set_coupling_cell_called[j], "no coupling keys present -- no cell setter must run");
    }
    TEST_CHECK(!s_writes[0].set_coupling_diag_k_dc_called,
              "no coupling_diag_k_dc key present -- setter must not run");
    /* settings_source is UNLIKE the three floats: it has no has_* flag and is
     * ALWAYS committed (see zone_candidate_t's own comment in backup_http.c)
     * -- this is the field the task brief calls out as "the identical trap
     * that nearly destroyed commissioned configs in the v9->v10 NVS migration
     * earlier today" if it defaulted to 0 instead. */
    TEST_CHECK(s_writes[0].set_settings_source_called[SRC_GROUP_LIMITS], "settings_source is ALWAYS committed, even when absent");
    TEST_CHECK(s_writes[0].settings_source[SRC_GROUP_LIMITS] == ZONE_SETTINGS_SOURCE_CUSTOM,
              "and lands at ZONE_SETTINGS_SOURCE_CUSTOM (0xFF) exactly -- asserted explicitly, not \"some value\"");
}

static void test_v3_fuzzy_strength_out_of_range_rejected(void)
{
    TEST_SECTION("backup_import_apply -- fuzzy_strength_pct over ZONE_FUZZY_STRENGTH_PCT_MAX is rejected, "
                 "nothing written");
    reset_stub_state();

    char body[256];
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
             "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"fuzzy_strength_pct\":%.1f}]}",
             (double)(ZONE_FUZZY_STRENGTH_PCT_MAX + 1.0f));
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "fuzzy_strength_pct over ZONE_FUZZY_STRENGTH_PCT_MAX must be rejected in validation");
    TEST_CHECK(g_total_write_calls == 0,
              "pass 1 validates the WHOLE entry before pass 2 commits ANY of it -- even pid_kp/ki/kd, "
              "which were themselves in range, must not have been written");
}

static void test_v3_coupling_neighbor_fractional_rejected(void)
{
    TEST_SECTION("backup_import_apply -- a fractional coupling_neighbor_zone (1.5, IN RANGE for 0-2) is "
                 "refused by the integrality rule, not masked by an earlier range check (LEGACY v3-shaped "
                 "pair, still readable under the v4 reader)");
    reset_stub_state();

    // MAX31856_CHANNEL_COUNT is 3, so the valid index range is 0-2 -- 1.5 is
    // deliberately IN that range so this can only fail on integrality, never
    // on the range check (2.7 would be out of range and mask the bug this
    // test exists to catch).
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_coeff\":1,\"coupling_neighbor_zone\":1.5}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a fractional, in-range coupling_neighbor_zone must be refused");
    TEST_CHECK(strstr(err, "coupling_neighbor_zone") != NULL, "the refusal names the field");
    TEST_CHECK(g_total_write_calls == 0, "nothing written for the whole entry, including pid_kp/ki/kd");
}

// THE lossless-backward-compat test BACKUP_FORMAT_VERSION's 3->4 comment
// promises: a genuine version-3 body's legacy pair, with no v4 indexed keys
// present at all, must still land in the right cell of the new row.
static void test_v3_legacy_pair_maps_into_row_cell(void)
{
    TEST_SECTION("backup_import_apply -- a LEGACY (version 3) coupling_coeff/coupling_neighbor_zone pair, "
                 "with no v4 coupling_c%u keys present, maps losslessly onto the matching cell");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_coeff\":6.75,\"coupling_neighbor_zone\":2}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a legacy version-3 pair must import cleanly under the v4 reader");
    TEST_CHECK(s_writes[0].set_coupling_cell_called[2], "the legacy pair committed cell 2 (the named neighbor)");
    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[2], 6.75, 1e-6, "and the coefficient is exact");
    TEST_CHECK(!s_writes[0].set_coupling_cell_called[0], "cell 0 (not the named neighbor) was left untouched");
    TEST_CHECK(!s_writes[0].set_coupling_cell_called[1], "cell 1 (the diagonal) was left untouched");
}

// 2026-08-31 defect fix: a LEGACY (version <=3) coupling_neighbor_zone
// pointing at the entry's OWN index must be rejected in PASS 1, same as
// every other coupling check in this function -- not deferred to pass 2's
// zones_config_set_coupling_cell(zc->index, zc->index, ...) call, which the
// setter refuses as a nonzero diagonal. Two zone entries here, in order,
// with zone 0's entry entirely well-formed and zone 1's entry carrying the
// self-referencing legacy pair: g_total_write_calls == 0 proves the defect
// is really fixed -- before the fix, zone 0 committed successfully in pass 2
// (its setters ran) and only zone 1's pass-2 call failed, leaving zone 0's
// write live. All-or-nothing means NEITHER zone may have been written.
static void test_v3_legacy_pair_self_reference_rejected_before_any_commit(void)
{
    TEST_SECTION("backup_import_apply -- a LEGACY coupling_neighbor_zone equal to the entry's OWN index "
                 "is refused in pass 1, before any earlier zone in the same import is committed");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_coeff\":4.0,\"coupling_neighbor_zone\":1}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a self-referencing legacy pair must be refused");
    TEST_CHECK(strstr(err, "coupling_neighbor_zone") != NULL, "the refusal names the field");
    TEST_CHECK(g_total_write_calls == 0,
              "NOTHING was written for either zone -- zone 0's well-formed entry must not have been "
              "committed before zone 1's pass-1 validation caught the self-reference");
}

// A body that carries BOTH the new indexed key and the legacy pair for the
// SAME cell must let the explicit v4 key win -- see zone_candidate_t's own
// "has_coupling_cell" comment in backup_http.c for why the legacy pair is
// ignored once the per-cell key has already claimed that cell.
static void test_v4_key_wins_over_legacy_pair_for_the_same_cell(void)
{
    TEST_SECTION("backup_import_apply -- an explicit coupling_c%u key wins over a legacy pair naming "
                 "the SAME cell, rather than the legacy pair silently overwriting it");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_c2\":9.0,\"coupling_coeff\":1.0,\"coupling_neighbor_zone\":2}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a body with both an explicit key and a legacy pair for the same cell must still import");
    TEST_CHECK(s_writes[0].set_coupling_cell_called[2], "cell 2 was committed");
    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[2], 9.0, 1e-6,
                    "the EXPLICIT coupling_c2 value (9.0) won, not the legacy pair's 1.0");
}

// 2026-08-30 (ZONES_CFG_VERSION 10->11): a diagonal cell posted nonzero must
// be refused at the import door -- same rule parse_zone_fields()'s
// z%u_coupling_c%u enforces at the POST layer.
static void test_v4_coupling_diagonal_rejected(void)
{
    TEST_SECTION("backup_import_apply -- a nonzero coupling_c%u for a zone's OWN index (the diagonal) "
                 "is rejected");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"coupling_c1\":2.5}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a nonzero diagonal cell must be rejected");
    TEST_CHECK(strstr(err, "coupling_c1") != NULL, "the refusal names the specific cell key");
    TEST_CHECK(g_total_write_calls == 0, "nothing written for the whole entry");
}

static void test_v3_settings_source_self_reference_rejected(void)
{
    TEST_SECTION("backup_import_apply -- settings_source pointing at its own zone index is rejected");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "zone 1 claiming settings_source=1 (itself) must be refused");
    TEST_CHECK(strstr(err, "settings_source") != NULL, "the refusal names the field");
    TEST_CHECK(g_total_write_calls == 0, "nothing written for the whole entry");
}

// Cross-entry cycle: neither zone's own settings_source entry is a
// self-reference, and neither cycles against the LIVE config on its own
// (both start Custom, per reset_stub_state()) -- the cycle only exists
// because BOTH entries close it TOGETHER, in the same import. Each entry's
// own per-entry checks (self-reference, range) have nothing to catch here;
// this is exactly the "hand-edited backup" gap the task brief calls out --
// without the pass-1 cross-entry check, zone 0's entry would commit first
// (a plain 0 -> 1 link, legal against the pre-import Custom/Custom live
// config), and only zone 1's entry, arriving second in pass 2's commit
// loop, would discover the cycle -- at zones_config_set_settings_source()
// itself, AFTER zone 0 was already written live. That is precisely the
// half-applied-import failure mode this file's two-pass split exists to
// prevent (see this function's own header comment, and the self-reference
// test above, which the same reasoning already protects against for the
// single-entry case).
static void test_settings_source_cross_entry_cycle_rejected_before_any_commit(void)
{
    TEST_SECTION("backup_import_apply -- two zone tuning entries that only close a settings_source "
                 "cycle TOGETHER (neither is a self-reference, neither cycles against the live config "
                 "alone) are refused in pass 1, before either is committed");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a 2-zone settings_source cycle spanning two entries in the same import must be "
              "refused");
    TEST_CHECK(strstr(err, "settings_source") != NULL, "the refusal names the field");
    TEST_CHECK(strstr(err, "cycle") != NULL, "and calls out the cycle specifically");
    TEST_CHECK(g_total_write_calls == 0,
              "NOTHING was written for either zone -- zone 0's individually-legal entry must not have "
              "been committed before zone 1's entry closed the cycle, and must not be committed at all "
              "once the whole import is refused");
    uint8_t s0 = 0xAA, s1 = 0xAA;
    TEST_CHECK(zones_config_get_settings_source(0, SRC_GROUP_LIMITS, &s0) && s0 == ZONE_SETTINGS_SOURCE_CUSTOM &&
              zones_config_get_settings_source(1, SRC_GROUP_LIMITS, &s1) && s1 == ZONE_SETTINGS_SOURCE_CUSTOM,
              "the live (stub) config is untouched -- still Custom/Custom, exactly as reset_stub_state() "
              "left it");
}

// Positive control for the cross-entry check above: a legal chain spanning
// two entries in the SAME import (zone 0 -> zone 1, zone 1 -> Custom) must
// still import cleanly -- proves the guard refuses only a genuine cycle,
// not any multi-entry settings_source import.
static void test_settings_source_cross_entry_legal_chain_still_imports(void)
{
    TEST_SECTION("backup_import_apply -- a legal (acyclic) settings_source chain spanning two entries "
                 "in the same import is still accepted");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a legal two-entry chain (0 -> 1 -> Custom) must import cleanly");
    uint8_t s0 = 0xAA, s1 = 0xAA;
    TEST_CHECK(zones_config_get_settings_source(0, SRC_GROUP_LIMITS, &s0) && s0 == 1, "zone 0's link committed as 1");
    TEST_CHECK(zones_config_get_settings_source(1, SRC_GROUP_LIMITS, &s1) && s1 == ZONE_SETTINGS_SOURCE_CUSTOM,
              "zone 1's link committed as Custom");
}

// MED-1: the import cycle walk is bounded by the EFFECTIVE thermo_count (the backup's topology when it is applied),
// not the live count, which is 0 on an unconfigured board and would skip the walk entirely.
// OT-AN: a link into a closed slot (thermo_count <= link < MAX31856_CHANNEL_COUNT) collapses to Custom with a warning
// (one-file restore must work); a link >= MAX31856_CHANNEL_COUNT is still refused.
static esp_err_t run_export(void); /* defined with the export tests below */
static bool otan_plan_has(const char *needle)
{
    bool found = false;
    char *out = (char *)malloc(KILN_CFG_PLAN_RENDER_CAP);
    if (out != NULL) {
        kiln_cfg_plan_render(&s_test_backup_plan, out, KILN_CFG_PLAN_RENDER_CAP);
        found = strstr(out, needle) != NULL;
        free(out);
    }
    return found;
}

static void test_settings_source_link_to_unopened_slot_collapses(void)
{
    TEST_SECTION("backup_import_apply -- a settings_source link to a closed slot collapses to Custom with a warning; "
                 "open-slot link and Custom accepted; link >= MAX still refused");
    char err[200];
    bool ok;
#define OTAN_BODY(z0src) "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":2,\"relay_count\":4,\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0," z0src "},{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}"
    const char *bad = OTAN_BODY("\"settings_source\":2");
    const char *open_link = OTAN_BODY("\"settings_source\":1");
    const char *custom = OTAN_BODY("\"settings_source\":255");
    const char *bad_group = OTAN_BODY("\"settings_source_g0\":255,\"settings_source_g1\":2");
    const char *two_group = OTAN_BODY("\"settings_source_g0\":2,\"settings_source_g2\":2");
    const char *three_group = OTAN_BODY("\"settings_source_g0\":2,\"settings_source_g1\":2,\"settings_source_g3\":2");
    const char *over_max = OTAN_BODY("\"settings_source\":3");
    const char *over_max_group = OTAN_BODY("\"settings_source_g1\":3");
#undef OTAN_BODY
    static const char warn_all[] = "WARNING: zone 1: all tuning settings were linked to a zone this board does not open; changed to Custom";
    static const char warn_g1[] = "WARNING: zone 1: Relay timing settings were linked to a zone this board does not open; changed to Custom";
    char w[160];

    for (int configured = 0; configured < 2; configured++) {
        reset_stub_state();
        test_stub_zones_set_thermo_count(configured ? 2 : 0);
        if (!configured) s_relay_count = 0;
        err[0] = '\0';
        ok = test_backup_import_apply(bad, err, sizeof(err));
        TEST_CHECK(ok, "legacy scalar link to closed slot 2 restores");
        for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
            TEST_CHECK(s_writes[0].settings_source[g] == ZONE_SETTINGS_SOURCE_CUSTOM, "legacy: every group stored as 255");
        }
        snprintf(w, sizeof(w), "%s", warn_all);
        TEST_CHECK(otan_plan_has(w), "legacy: plan carries the closed-link warning");

        reset_stub_state();
        test_stub_zones_set_thermo_count(configured ? 2 : 0);
        if (!configured) s_relay_count = 0;
        err[0] = '\0';
        ok = test_backup_import_apply(bad_group, err, sizeof(err));
        TEST_CHECK(ok, "per-group link to closed slot 2 restores");
        TEST_CHECK(s_writes[0].settings_source[1] == ZONE_SETTINGS_SOURCE_CUSTOM, "per-group: g1 stored as 255");
        snprintf(w, sizeof(w), "%s", warn_g1);
        TEST_CHECK(otan_plan_has(w), "per-group: plan names group g1");

        reset_stub_state();
        test_stub_zones_set_thermo_count(configured ? 2 : 0);
        if (!configured) s_relay_count = 0;
        err[0] = '\0';
        ok = test_backup_import_apply(two_group, err, sizeof(err));
        TEST_CHECK(ok, "two-group closed link restores");
        TEST_CHECK(otan_plan_has("WARNING: zone 1: Limits and Control settings were linked to a zone this board does not open; changed to Custom"), "two groups join with 'and'");

        reset_stub_state();
        test_stub_zones_set_thermo_count(configured ? 2 : 0);
        if (!configured) s_relay_count = 0;
        err[0] = '\0';
        ok = test_backup_import_apply(three_group, err, sizeof(err));
        TEST_CHECK(ok, "three-group closed link restores");
        TEST_CHECK(otan_plan_has("WARNING: zone 1: Limits, Relay timing and Guards settings were linked to a zone this board does not open; changed to Custom"), "three groups join with comma and 'and'");

        reset_stub_state();
        test_stub_zones_set_thermo_count(configured ? 2 : 0);
        if (!configured) s_relay_count = 0;
        err[0] = '\0';
        ok = test_backup_import_apply(over_max, err, sizeof(err));
        TEST_CHECK(!ok && strstr(err, "doesn't exist") != NULL, "scalar link >= MAX refused");
        TEST_CHECK(g_total_write_calls == 0, "scalar >= MAX: 0 writes");
        reset_stub_state();
        test_stub_zones_set_thermo_count(configured ? 2 : 0);
        if (!configured) s_relay_count = 0;
        err[0] = '\0';
        ok = test_backup_import_apply(over_max_group, err, sizeof(err));
        TEST_CHECK(!ok && strstr(err, "settings_source_g1") != NULL, "per-group link >= MAX refused");
        TEST_CHECK(g_total_write_calls == 0, "per-group >= MAX: 0 writes");
    }

    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    err[0] = '\0';
    ok = test_backup_import_apply(open_link, err, sizeof(err));
    TEST_CHECK(ok, "a link to an open slot is still accepted");
    TEST_CHECK(s_writes[0].settings_source[SRC_GROUP_LIMITS] == 1, "the open-slot link committed");
    TEST_CHECK(!otan_plan_has("does not open"), "no warning for an open link");

    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    err[0] = '\0';
    ok = test_backup_import_apply(custom, err, sizeof(err));
    TEST_CHECK(ok, "255 (Custom) is accepted");
    test_stub_zones_set_thermo_count(3);
}

static void test_settings_source_chain_header_guards_direct(void)
{
    TEST_SECTION("zone_settings_source_chain_has_cycle -- direct: start>=MAX and terminal src>=MAX guards");
    uint8_t b[4] = {3, 255, 255, 0};
    TEST_CHECK(!zone_settings_source_chain_has_cycle(b, 0, 4), "link >= MAX terminates (not a cycle)");
    b[3] = 255;
    TEST_CHECK(zone_settings_source_chain_has_cycle(b, 3, 4), "start >= MAX fails closed");
}

static void test_export_ct_map_informational_uses_relay_key(void)
{
    TEST_SECTION("backup export -- ct_map_informational_only labels the value a relay (B2), not a zone");
    reset_stub_state();
    test_stub_zones_set_thermo_count(2);
    TEST_CHECK(zones_config_set_pid(0, 5.0f, 0.6f, 0.02f), "seed zone 0 pid");
    TEST_CHECK(zones_config_set_pid(1, 5.0f, 0.6f, 0.02f), "seed zone 1 pid");
    s_ct_map_derived_mask = 0x03;
    s_ct_map_zone[0] = 3;
    s_ct_map_zone[1] = 1;
    TEST_CHECK(run_export() == ESP_OK, "export ok");
    TEST_CHECK(s_export_body != NULL && strstr(s_export_body, "{\"ct_channel\":0,\"relay\":3}") != NULL &&
                   strstr(s_export_body, "{\"ct_channel\":1,\"relay\":1}") != NULL,
               "CT map entries carry \"relay\":N");
    TEST_CHECK(s_export_body != NULL && strstr(s_export_body, "{\"ct_channel\":0,\"zone\"") == NULL,
               "CT map entries no longer say \"zone\"");
}

static void test_export_closed_link_exports_custom_and_reimports(void)
{
    TEST_SECTION("backup export -- a stale link to a closed slot exports 255 and the backup re-imports cleanly");
    reset_stub_state();
    test_stub_zones_set_thermo_count(2);
    for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
        s_writes[0].settings_source[g] = 2; /* stale: slot 2 closed */
    }
    TEST_CHECK(zones_config_set_pid(0, 5.0f, 0.6f, 0.02f), "seed zone 0 pid (export skips unconfigured zones)");
    TEST_CHECK(zones_config_set_pid(1, 5.0f, 0.6f, 0.02f), "seed zone 1 pid");
    TEST_CHECK(run_export() == ESP_OK, "export ok");
    TEST_CHECK(s_export_body != NULL && strstr(s_export_body, "\"settings_source_g0\":2,") == NULL &&
                   strstr(s_export_body, "\"settings_source\":2,") == NULL,
               "no raw link 2 in the export");
    TEST_CHECK(s_export_body != NULL && strstr(s_export_body, "\"settings_source_g0\":255") != NULL, "exports 255");
    char err[200] = "";
    char *copy = s_export_body ? strdup(s_export_body) : NULL;
    TEST_CHECK(copy != NULL, "copy export");
    if (copy) {
        reset_stub_state();
        test_stub_zones_set_thermo_count(2);
        TEST_CHECK(test_backup_import_apply(copy, err, sizeof(err)), "own export re-imports cleanly");
        free(copy);
    }
    test_stub_zones_set_thermo_count(3);
}

static void test_settings_source_cycle_bounded_by_effective_thermo_count(void)
{
    TEST_SECTION("backup_import_apply -- OT-01 MED-1: settings_source cycle checked against the backup's thermo_count "
                 "on an unconfigured board");
    char err[200];
    bool ok;
    const char *cyc =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":2,\"relay_count\":4,\"profiles\":[],\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":0}]}";
    const char *chain =
        "{\"kind\":\"kilnctl_backup\",\"version\":7,\"thermo_count\":2,\"relay_count\":4,\"profiles\":[],\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}";

    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    err[0] = '\0';
    ok = test_backup_import_apply(cyc, err, sizeof(err));
    TEST_CHECK(!ok, "cycle restored onto a thermo_count-0 board is refused");
    TEST_CHECK(strstr(err, "cycle") != NULL, "the refusal names the cycle");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");
    TEST_CHECK(s_writes[0].settings_source[SRC_GROUP_LIMITS] != 1 && s_writes[1].settings_source[SRC_GROUP_LIMITS] != 0,
               "no link reached the live config");

    reset_stub_state();
    test_stub_zones_set_thermo_count(2);
    err[0] = '\0';
    ok = test_backup_import_apply(cyc, err, sizeof(err));
    TEST_CHECK(!ok && strstr(err, "cycle") != NULL, "the same cycle on a configured board is still refused");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");

    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    err[0] = '\0';
    ok = test_backup_import_apply(chain, err, sizeof(err));
    TEST_CHECK(ok, "a valid chain on a factory board is accepted");
    TEST_CHECK(s_writes[0].settings_source[SRC_GROUP_LIMITS] == 1, "zone 0's link committed");
    test_stub_zones_set_thermo_count(3);
}

// The BLOCKING defect from the 2026-08-31 opus review of commit b69b74a:
// pass 1 (the cross-entry check exercised above) only ever validated the
// FINAL assembled state, but pass 2 used to commit settings_source one zone
// at a time through the CHECKED setter, which chain-walks against the
// PARTIALLY APPLIED live config while the commit loop is still mid-flight --
// a state pass 1 never sees and never validates. Concrete, ordinary
// scenario -- restoring a valid backup (exported from a properly-configured
// board, so its own settings_source set is internally acyclic) onto a
// DIFFERENTLY-configured live board:
//   Live:   zone 0 = Custom, zone 1 -> 0
//   Backup: zone 0 -> 1, zone 1 -> Custom (export emits in index order, so
//           entry order here is 0 then 1, same as the real exporter)
// Pass 1 probes the FINAL state {0->1, 1->Custom} together -- acyclic,
// accepted. Committing entry 0 first with the OLD checked setter walks the
// then-live {0->1, 1->0} -- a genuine cycle -- and refuses, AFTER zone 0's
// other fields (pid_kp here, standing in for name/PID/masks/cal/ramp/limits/
// heater cfg/coupling cells in the real handler) were already committed this
// same pass. This is the test the fix's own commit-loop comment in
// backup_http.c cites by name.
static void test_settings_source_restore_onto_differently_configured_board_succeeds(void)
{
    TEST_SECTION("backup_import_apply -- BLOCKING FIX: restoring a valid (acyclic) backup onto a "
                 "live board whose CURRENT settings_source links differ succeeds end-to-end, nothing "
                 "half-applied, even though committing entry-by-entry against the live config would "
                 "transiently cycle");
    reset_stub_state();
    // Seed the live (stub) config to zone 0 = Custom, zone 1 -> 0 -- the
    // "differently configured board" the backup is being restored onto.
    TEST_CHECK(zones_config_set_settings_source(1, SRC_GROUP_LIMITS, 0), "live seed: zone 1 -> zone 0");
    uint8_t seeded = 0xAA;
    TEST_CHECK(zones_config_get_settings_source(0, SRC_GROUP_LIMITS, &seeded) && seeded == ZONE_SETTINGS_SOURCE_CUSTOM,
              "live seed: zone 0 is Custom");
    g_total_write_calls = 0; // only count what the import itself does

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "the restore succeeds end-to-end -- pass 1 already proved the FINAL state "
              "(0->1, 1->Custom) is acyclic, so pass 2 must not be able to fail committing it one "
              "entry at a time against the old live state");
    uint8_t s0 = 0xAA, s1 = 0xAA;
    TEST_CHECK(zones_config_get_settings_source(0, SRC_GROUP_LIMITS, &s0) && s0 == 1,
              "zone 0's settings_source landed as the backup's value (1), not left at the refused "
              "intermediate state");
    TEST_CHECK(zones_config_get_settings_source(1, SRC_GROUP_LIMITS, &s1) && s1 == ZONE_SETTINGS_SOURCE_CUSTOM,
              "zone 1's settings_source landed as the backup's value (Custom) too -- nothing half-applied");
    TEST_CHECK(s_writes[0].set_settings_source_called[SRC_GROUP_LIMITS] && s_writes[1].set_settings_source_called[SRC_GROUP_LIMITS],
              "both entries' settings_source were actually committed, not just accepted on paper");
}

// opus review finding (LOW-MEDIUM): a _no_save() settings_source commit
// failing mid-batch used to leave every (zone, group) pair already
// committed THIS pass sitting mutated in RAM, unpersisted (settings_source_
// dirty never reaches zones_config_save_now() because the loop returns
// early). Fixed by snapshotting every zone's settings_source[] before the
// commit loop and restoring it on the failure arm. Proven here with a
// failure the stub injects (zone 1, group SRC_GROUP_LIMITS) that pass 1's
// own re-validation could never catch on its own -- exactly the kind of
// failure the restore exists for.
static void test_settings_source_commit_failure_restores_pre_import_values(void)
{
    TEST_SECTION("backup_import_apply -- opus review finding (LOW-MEDIUM): a settings_source "
                 "commit failure partway through the batch restores every zone's pre-import "
                 "settings_source[], not just refuses -- zone 0's commit (which succeeded before "
                 "zone 1's forced failure) must not survive the refusal");
    reset_stub_state();
    // Live seed: both zones start at Custom (reset_stub_state()'s own default).
    uint8_t seeded0 = 0xAA;
    TEST_CHECK(zones_config_get_settings_source(0, SRC_GROUP_LIMITS, &seeded0) && seeded0 == ZONE_SETTINGS_SOURCE_CUSTOM,
              "live seed: zone 0 starts at Custom");

    s_force_fail_settings_source_zone = 1;
    s_force_fail_settings_source_group = SRC_GROUP_LIMITS;

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    s_force_fail_settings_source_zone = 0xFFu;
    s_force_fail_settings_source_group = 0xFFu;

    TEST_CHECK(!ok, "the injected commit failure on zone 1 is refused, not silently swallowed");
    uint8_t s0 = 0xAA;
    TEST_CHECK(zones_config_get_settings_source(0, SRC_GROUP_LIMITS, &s0) && s0 == ZONE_SETTINGS_SOURCE_CUSTOM,
              "zone 0's settings_source is restored to its pre-import value (Custom), not left at "
              "the imported value (1) the commit wrote before zone 1's failure");
}

static void test_backup_import_batched_save_fires_exactly_once(void)
{
    TEST_SECTION("backup_import_apply -- a successful multi-zone import commits every zone's "
                 "settings through the batched _no_save setters and persists with exactly one "
                 "zones_config_save_now() call, not one per zone/field");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":2,\"pid_kd\":3},"
        "{\"index\":1,\"pid_kp\":4,\"pid_ki\":5,\"pid_kd\":6}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "multi-zone import with no forced failure succeeds");
    TEST_CHECK(g_settings_source_save_calls == 1,
              "zones_config_save_now() fires exactly once for the whole batch, not per zone");
    TEST_CHECK(g_tc_apply_calls == 1, "the restore applies channel tc_types exactly once after the commit");
}

static void test_backup_import_save_failure_still_applies_tc_types(void)
{
    TEST_SECTION("backup_import_apply -- a failed flash save still applies channel tc_types (RAM and hardware match)");
    reset_stub_state();
    g_force_save_fail = true;
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_temp_c\":1000,\"min_temp_c\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(!ok, "the import reports the failed save");
    TEST_CHECK(g_tc_apply_calls == 1, "channel tc_types applied despite the save failure");
    g_force_save_fail = false;
}

static void test_backup_import_success_tracks_pico_ceiling_down_to_new_max(void)
{
    TEST_SECTION("backup_import_apply -- a successful import that LOWERS a zone max_temp_c calls "
                 "safety_ceiling_sync_apply_lower() once, after the save, with the new live max, so "
                 "the Pico ceiling does not stay above the ESP target (divergence disables heat)");
    reset_stub_state();
    TEST_CHECK(zones_config_set_temp_limits(0, 1200.0f, 0.0f), "seed zone 0 max 1200 C");

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_temp_c\":1000,\"min_temp_c\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    if (!ok) {
        printf("    import refused: %s\n", err);
    }
    TEST_CHECK(ok, "the lowering import succeeds");
    TEST_CHECK(g_settings_source_save_calls == 1, "the batch saved once");
    TEST_CHECK(g_apply_lower_calls == 1, "apply_lower() ran exactly once");
    TEST_CHECK(g_apply_lower_last_max[0] == 1000.0f,
              "apply_lower() was handed the NEW live zone 0 max (1000), not the old 1200");
}

static void test_backup_import_refuses_max_temp_below_live_reading(void)
{
    TEST_SECTION("backup_import_apply -- a ceiling below the live reading is refused, dry run included, nothing written (HOTSAVE)");
    reset_stub_state();
    TEST_CHECK(zones_config_set_temp_limits(0, 1200.0f, 0.0f), "seed zone 0 max 1200 C");
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_temp_c\":1000,\"min_temp_c\":0}]}";
    char err[160];
    float cur_max = 0.0f, cur_min = 0.0f;

    g_stub_ceiling_lowered_refuse = true;
    g_stub_ceiling_check_calls = 0;
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(!ok, "the real import is refused");
    TEST_CHECK(strstr(err, "The kiln is at 883 F now.") != NULL, "the refusal carries the plain sentence");
    TEST_CHECK(g_settings_source_save_calls == 0, "nothing was saved");
    zones_config_get_temp_limits(0, &cur_max, &cur_min);
    TEST_CHECK(cur_max == 1200.0f, "zone 0 max is unchanged");
    TEST_CHECK(g_apply_lower_calls == 0, "the Pico ceiling was not lowered");

    memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
    bool partial = false;
    err[0] = '\0';
    ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, true, -1, true, &s_test_backup_plan, &partial, err, sizeof(err));
    TEST_CHECK(!ok && strstr(err, "The kiln is at 883 F now.") != NULL, "the DRY RUN refuses the same value");

    g_stub_ceiling_lowered_refuse = false;
    ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, "control: with the check passing, the same import saves");
    g_stub_ceiling_lowered_refuse = false;
}

static void test_backup_import_rollback_tracks_pico_ceiling_back_to_restored_max(void)
{
    TEST_SECTION("backup_import_apply -- a mid-batch failure AFTER guard_raise() raised the Pico "
                 "ceiling rolls RAM back and then calls apply_lower() with the RESTORED (pre-import) "
                 "max, so the raised Pico ceiling is brought back down to the ESP target");
    reset_stub_state();
    TEST_CHECK(zones_config_set_temp_limits(1, 1200.0f, 0.0f), "seed zone 1 max 1200 C");
    g_total_write_calls = 0;

    s_force_fail_settings_source_zone = 1;
    s_force_fail_settings_source_group = SRC_GROUP_LIMITS;
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_temp_c\":1250,\"min_temp_c\":0,"
        "\"settings_source\":255}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    s_force_fail_settings_source_zone = 0xFFu;
    s_force_fail_settings_source_group = 0xFFu;

    float mx = 0.0f, mn = 0.0f;
    printf("    refusal: %s\n", ok ? "(none)" : err);
    TEST_CHECK(g_total_write_calls > 0,
              "control: the import got past pass-1 validation into the commit loop (a pass-1 "
              "refusal would reach apply_lower() too and make this test vacuous)");
    TEST_CHECK(!ok, "the injected commit failure is refused");
    TEST_CHECK(zones_config_get_temp_limits(1, &mx, &mn) && mx == 1200.0f,
              "zone 1's max rolled back to its pre-import 1200 C");
    TEST_CHECK(g_settings_source_save_calls == 0, "no save on a rolled-back batch");
    TEST_CHECK(g_apply_lower_calls == 1, "apply_lower() still ran on the failure path");
    TEST_CHECK(g_apply_lower_last_max[1] == 1200.0f,
              "apply_lower() was handed the RESTORED max (1200), not the refused 1250");
}

static void test_backup_import_refuses_zone_relay_claimed_by_aux(void)
{
    TEST_SECTION("backup_import_apply -- a zone relay_mask that claims a relay an enabled aux output owns "
                 "is refused and the WHOLE batch rolls back (nothing saved)");
    reset_stub_state();
    TEST_CHECK(zones_config_set_relay_mask(0, 0x01), "seed zone 0 relay_mask 0x01");
    g_total_write_calls = 0;
    g_fake_aux_enabled_mask = 0x04; /* relay 3 is an enabled aux output */
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"relay_mask\":4,"
        "\"settings_source\":255}]}";
    char err[200];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    printf("    refusal: %s\n", ok ? "(none)" : err);
    TEST_CHECK(g_total_write_calls > 0, "control: the import reached the commit loop (not a pass-1 refusal)");
    TEST_CHECK(!ok, "zone claiming an aux-owned relay is refused");
    TEST_CHECK(strstr(err, "aux") != NULL, "refusal names the aux conflict");
    TEST_CHECK(s_writes[0].relay_mask == 0x01, "zone 0 relay_mask rolled back to 0x01");
    float kp = 0.0f, ki = 0.0f, kd = 0.0f;
    TEST_CHECK(!(zones_config_get_pid(0, &kp, &ki, &kd) && kp == 9.0f), "unrelated imported field rolled back too");
    TEST_CHECK(g_settings_source_save_calls == 0, "no save on a refused batch");

    /* Control: same import, aux owns a different relay -> accepted. */
    reset_stub_state();
    g_fake_aux_enabled_mask = 0x08;
    ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, "control: disjoint aux mask imports");
    TEST_CHECK(s_writes[0].relay_mask == 0x04, "control: relay_mask committed");
    g_fake_aux_enabled_mask = 0;
}

static void test_backup_import_failure_restores_whole_batch_not_just_settings_source(void)
{
    TEST_SECTION("backup_import_apply -- a mid-batch commit failure rolls back the WHOLE RAM "
                 "snapshot, not just the settings_source field the failure was injected on: an "
                 "unrelated already-committed field (zone 0's pid) on a different zone must also "
                 "revert, and the batched save/relay-push must never fire");
    reset_stub_state();

    float seed_kp = 0.0f, seed_ki = 0.0f, seed_kd = 0.0f;
    TEST_CHECK(zones_config_set_pid(0, 11.0f, 22.0f, 33.0f), "seed zone 0's pre-import pid");
    TEST_CHECK(zones_config_get_pid(0, &seed_kp, &seed_ki, &seed_kd) &&
                  seed_kp == 11.0f && seed_ki == 22.0f && seed_kd == 33.0f,
              "live seed: zone 0's pid reads back as seeded before import");

    s_force_fail_settings_source_zone = 1;
    s_force_fail_settings_source_group = SRC_GROUP_LIMITS;

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":99,\"pid_ki\":99,\"pid_kd\":99,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    s_force_fail_settings_source_zone = 0xFFu;
    s_force_fail_settings_source_group = 0xFFu;

    TEST_CHECK(!ok, "the injected commit failure on zone 1 is refused");

    float kp = 0.0f, ki = 0.0f, kd = 0.0f;
    TEST_CHECK(zones_config_get_pid(0, &kp, &ki, &kd) &&
                  kp == 11.0f && ki == 22.0f && kd == 33.0f,
              "zone 0's pid (committed earlier in the same failed batch, unrelated to the "
              "injected settings_source failure) is rolled back to its pre-import seed, not "
              "left at the imported value (99/99/99) -- proves the snapshot restore is "
              "whole-config, not field-specific");
    TEST_CHECK(g_settings_source_save_calls == 0,
              "a refused batch never reaches the single batched zones_config_save_now() call");
    TEST_CHECK(g_relay_type_push_calls == 0,
              "a refused batch never pushes relay_type hardware changes either");
}

// ---------------------------------------------------------------------------
// Export coverage (PID_EXPANSION_PLAN.md line ~715): backup_export_get_
// handler() was completely untested before this -- a silent no-op or a
// malformed field would have passed every test above, none of which ever
// call it. These drive the real handler (through the #include of
// backup_http.c above, same as backup_import_apply()) with httpd_resp_send_
// chunk() captured into s_export_body by the stub above, and check the
// emitted JSON shape directly, then round-trip it back through
// backup_import_apply() to prove export and import agree on the wire format.
// ---------------------------------------------------------------------------

static esp_err_t run_export(void)
{
    test_export_capture_reset();
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    return backup_export_get_handler(&req);
}

/* HWINDOW-G3 L1: the export reads the clamped getter, so a stored 180 s / 30 s / 45 s heater config is exported
 * as the values the kiln uses (60000 / 20000 / 20000). Ruled intentional: the backup carries the values in use. */
static void test_export_heater_cfg_is_the_clamped_value(void)
{
    TEST_SECTION("backup_export_get_handler -- HWINDOW-G3: a stored 180000/30000/45000 heater config exports clamped");
    reset_stub_state();
    TEST_CHECK(zones_config_set_pid(1, 5.0f, 0.6f, 0.02f), "seed zone 1 pid");
    TEST_CHECK(zones_config_set_name(1, "Mid"), "seed zone 1 name");
    TEST_CHECK(zones_config_set_relay_mask(1, 0x02), "seed zone 1 relay_mask");
    TEST_CHECK(zones_config_set_thermo_mask(1, 0x02), "seed zone 1 thermo_mask");
    TEST_CHECK(zones_config_set_heater_cfg_no_save(1, 180000.0f, 30000.0f, 45000.0f), "seed stored 180000/30000/45000");
    TEST_CHECK(run_export() == ESP_OK, "export ok");
    TEST_CHECK(s_export_body != NULL &&
                   strstr(s_export_body, "\"heater_window_ms\":60000,\"heater_min_on_ms\":20000,\"heater_min_off_ms\":20000") != NULL,
               "export carries the clamped 60000/20000/20000, not the stored values");
}

static void test_export_emits_expected_keys_and_values_for_a_known_config(void)
{
    TEST_SECTION("backup_export_get_handler -- emits the expected top-level shape, a known profile, "
                 "and a known zone with all v2-v4 fields, exact values");
    reset_stub_state();

    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "Cone6", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x03;
    p.segment_count = 1;
    p.segments[0].target_c = 1200.0f;
    p.segments[0].ramp_c_per_hr = 100.0f;
    p.segments[0].dwell_min = 10;
    test_stub_profiles_set(0, &p);

    TEST_CHECK(zones_config_set_pid(1, 5.0f, 0.6f, 0.02f), "seed zone 1 pid");
    TEST_CHECK(zones_config_set_tc_type(1, 4), "seed zone 1 tc_type");
    TEST_CHECK(zones_config_set_name(1, "Mid"), "seed zone 1 name");
    TEST_CHECK(zones_config_set_relay_mask(1, 0x02), "seed zone 1 relay_mask");
    TEST_CHECK(zones_config_set_thermo_mask(1, 0x02), "seed zone 1 thermo_mask");
    TEST_CHECK(zones_config_set_ct_mask(1, 0x02), "seed zone 1 ct_mask");
    TEST_CHECK(zones_config_set_cal_offset(1, 0.75f), "seed zone 1 cal_offset_c");
    s_writes[1].tc_sheath_tau_s = 120.0f; /* get_tc_sheath_tau reads this stub field */
    test_stub_zones_set_max_ramp(1, true, 150.0f); /* export's get_max_ramp is this hook, not the setter below */
    TEST_CHECK(zones_config_set_sanity_rate(1, 2.5f), "seed zone 1 sanity_rate_c_per_min");
    TEST_CHECK(zones_config_set_control_mode(1, 3), "seed zone 1 control_mode (PID_FUZZY)");
    TEST_CHECK(zones_config_set_temp_limits(1, 1250.0f, -15.0f), "seed zone 1 temp limits");
    TEST_CHECK(zones_config_set_heater_cfg(1, 60000.0f, 200.0f, 200.0f), "seed zone 1 heater cfg");
    TEST_CHECK(zones_config_set_fuzzy_strength_pct(1, 42.25f), "seed zone 1 fuzzy_strength_pct");
    TEST_CHECK(zones_config_set_coupling_cell(1, 0, 10.5f, 0.0f, 0.0f), "seed zone 1 coupling cell (1,0)");
    TEST_CHECK(zones_config_set_coupling_cell(1, 2, 3.25f, 0.0f, 0.0f), "seed zone 1 coupling cell (1,2)");
    TEST_CHECK(zones_config_set_settings_source(1, SRC_GROUP_LIMITS, 2), "seed zone 1 settings_source (copies zone 2)");
    TEST_CHECK(zones_config_set_coupling_diag_k_dc(1, 33.5f), "seed zone 1 coupling_diag_k_dc");

    /* Model is the one field this stub setup cannot control from this file
     * (zones_config_get_model() is defined in test_profile_feasibility.c,
     * against its OWN backing array -- see this file's header comment on why
     * that split exists). Read the real answer the export handler will get,
     * so this test proves export forwards it correctly without guessing or
     * depending on run order. */
    float exp_k_dc = 0, exp_tau_s = 0, exp_dead_time_s = 0;
    bool have_model = zones_config_get_model(1, &exp_k_dc, &exp_tau_s, &exp_dead_time_s);

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "backup_export_get_handler must return ESP_OK");
    TEST_CHECK(s_export_body != NULL && s_export_len > 0, "the handler must have streamed something");

    TEST_CHECK(strstr(s_export_body, "\"kind\":\"kilnctl_backup\"") != NULL, "top-level kind key");
    TEST_CHECK(strstr(s_export_body, "\"version\":7") != NULL, "top-level version is the CURRENT BACKUP_FORMAT_VERSION (7)");

    TEST_CHECK(strstr(s_export_body, "\"id\":0,\"name\":\"Cone6\",\"zone_mask\":3") != NULL,
              "the seeded profile's id/name/zone_mask are emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"target_c\":1200,\"ramp_c_per_hr\":100,\"dwell_min\":10") != NULL,
              "the seeded profile's one segment is emitted exactly");

    TEST_CHECK(strstr(s_export_body, "\"index\":1,\"pid_kp\":5,\"pid_ki\":0.600000024,\"pid_kd\":0.0199999996") != NULL,
              "zone 1's pid gains are emitted exactly (%.9g, 2026-09-28)");
    TEST_CHECK(strstr(s_export_body, "\"tc_type\":4") != NULL, "zone 1's tc_type is emitted");
    TEST_CHECK(strstr(s_export_body, "\"name\":\"Mid\"") != NULL, "zone 1's name is emitted");
    TEST_CHECK(strstr(s_export_body, "\"relay_mask\":2,\"thermo_mask\":2,\"ct_mask\":2") != NULL,
              "zone 1's masks are emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"cal_offset_c\":0.75,") != NULL, "zone 1's cal_offset_c is emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"tc_sheath_tau_s\":120,") != NULL, "zone 1's tc_sheath_tau_s is emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"max_ramp_c_per_hr\":150,") != NULL,
              "zone 1's max_ramp_c_per_hr is emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"sanity_rate_c_per_min\":2.5,") != NULL,
              "zone 1's sanity_rate_c_per_min is emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"control_mode\":3") != NULL, "zone 1's control_mode is emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"max_temp_c\":1250,\"min_temp_c\":-15,") != NULL,
              "zone 1's temp limits are emitted exactly");
    TEST_CHECK(strstr(s_export_body, "\"heater_window_ms\":60000,\"heater_min_on_ms\":200,\"heater_min_off_ms\":200") != NULL,
              "zone 1's heater cfg is emitted exactly");
    /* The three newer fields the task brief specifically calls out. */
    TEST_CHECK(strstr(s_export_body, "\"fuzzy_strength_pct\":42.25") != NULL,
              "fuzzy_strength_pct is emitted exactly (Phase 2/4 field)");
    TEST_CHECK(strstr(s_export_body, "\"coupling_c0\":10.5") != NULL,
              "coupling_c0 (indexed key, version 4) is emitted exactly (%.9g, 2026-09-28)");
    TEST_CHECK(strstr(s_export_body, "\"coupling_c1\":0,") != NULL,
              "the diagonal cell coupling_c1 (zone 1's own index) is emitted as 0, never omitted "
              "(%.9g, 2026-09-28)");
    TEST_CHECK(strstr(s_export_body, "\"coupling_c2\":3.25") != NULL,
              "coupling_c2 is emitted exactly, DISTINCT from coupling_c0 (%.9g, 2026-09-28)");
    TEST_CHECK(strstr(s_export_body, "\"coupling_diag_k_dc\":33.5") != NULL,
              "coupling_diag_k_dc is emitted exactly (ZONES_CFG_VERSION 14->15 field) (%.9g, 2026-09-28)");
    TEST_CHECK(strstr(s_export_body, "\"settings_source\":2") != NULL,
              "settings_source is emitted exactly");

    char model_needle[96];
    if (have_model) {
        snprintf(model_needle, sizeof(model_needle), "\"model_k_dc\":%.9g,\"model_tau_s\":%.9g,\"model_dead_time_s\":%.9g",
                 (double)exp_k_dc, (double)exp_tau_s, (double)exp_dead_time_s);
        TEST_CHECK(strstr(s_export_body, model_needle) != NULL,
                  "when the model getter answers, export emits its exact values");
    } else {
        TEST_CHECK(strstr(s_export_body, "\"model_k_dc\"") == NULL,
                  "when the model getter cannot answer, export must skip the key entirely, not emit zeros");
    }
}

// Task 2 (bkfinish_assessment.md): backup_export_get_handler's kiln_configs[]
// loop used to pass sizeof(pkg_json_scratch) -- a heap POINTER, not the
// KILN_CFG_EXPORT_JSON_MAX_LEN buffer it actually allocated -- as the output
// capacity to kiln_cfg_store_export_package_json(). sizeof(char*) is far
// smaller than any real package JSON, so every populated slot's package was
// silently refused and replaced with an "omitted":"export_failed: ..." entry
// instead of its real content. This proves a populated slot's package now
// actually appears with real content.
static void test_backup_export_kiln_config_package_present(void)
{
    TEST_SECTION("backup_export_get_handler -- a populated kiln config slot's \"package\" is "
                 "the real package JSON, not an export_failed omission (task 2 sizeof-pointer fix)");
    reset_stub_state();

    int32_t id1 = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("Pkg-Present-Test", -1, &id1, reason, sizeof(reason)),
              "setup: save a kiln config slot from the current (stubbed) board state");

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "backup_export_get_handler must return ESP_OK");
    TEST_CHECK(s_export_body != NULL && s_export_len > 0, "the handler must have streamed something");

    TEST_CHECK(strstr(s_export_body, "\"omitted\":\"export_failed") == NULL,
              "no kiln_configs[] entry is silently omitted as export_failed");
    char *needle = strstr(s_export_body, "\"name\":\"Pkg-Present-Test\"");
    TEST_CHECK(needle != NULL, "the saved slot appears in kiln_configs[]");
    if (needle) {
        // The slot's own "package" key should follow shortly after its name
        // within the same object -- look for it in a small window rather
        // than scanning the whole body, so a DIFFERENT slot's package
        // (there is only one here, but keep the test honest about what it's
        // actually checking) can't accidentally satisfy this.
        char window[256] = {0};
        strncpy(window, needle, sizeof(window) - 1);
        TEST_CHECK(strstr(window, "\"package\":{") != NULL,
                  "the slot's own package is present as real, non-empty JSON, not an omission");
    }
}

// Task 4 (bkfinish_assessment.md): backup_import_kiln_configs()'s three
// documented restore-side contracts for the "kiln_configs" array itself,
// none of which had any test coverage before this.
static void test_kiln_configs_absent_key_is_a_no_op(void)
{
    TEST_SECTION("backup_import_apply -- an absent \"kiln_configs\" key behaves exactly like today's "
                 "pre-item-17 backups: a pre-existing kiln config slot must survive untouched");
    reset_stub_state();

    // kiln_cfg_store.c is linked as a real, once-loaded module shared by
    // every test in this executable (unlike test_kiln_cfg_store.c, this file
    // has no access to its file-static reset_to_defaults() -- it only
    // #includes the header, not the .c), so slots saved by earlier tests in
    // this run may already be present. Snapshot the count/name-set BEFORE
    // this test's own save rather than assuming a fresh store.
    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);

    int32_t id1 = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("Untouched Marker Slot", -1, &id1, reason, sizeof(reason)),
              "setup: one kiln config slot already exists on the board");

    const char *body = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[]}";
    char err[160] = {0};
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, "a body with no \"kiln_configs\" key at all must still import cleanly");

    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before + 1,
              "the count is exactly one more than before this test's own setup save -- nothing added, "
              "nothing removed, by the restore itself");
    bool found = false;
    for (uint8_t i = 0; i < n_after; i++) {
        if (strcmp(after[i].name, "Untouched Marker Slot") == 0) {
            found = true;
            break;
        }
    }
    TEST_CHECK(found, "this test's own slot is exactly as it was named -- untouched, not renamed");
}

// C1 review fix: restoring a backup taken by a pre-v28 firmware (kiln package hashed WITHOUT model_source,
// stale padding in the blob) after the update must match the board's slot by identity -- no CREATE.
extern void test_stub_kiln_cfg_export_content_make_v27_padded(void);
extern void test_stub_kiln_cfg_export_content_restore(void);
static void test_kiln_configs_pre_v28_package_restore_matches_identity(void)
{
    TEST_SECTION("backup_import_apply -- a v27 kiln package (legacy pkg_hash, stray model_source padding) "
                 "matches the board's slot by identity: nothing is CREATEd or renamed");
    reset_stub_state();
    test_stub_zones_set_thermo_count(1);
    test_stub_kiln_cfg_export_content_make_v27_padded();
    int32_t id1 = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("V27Restore", -1, &id1, reason, sizeof(reason)), "setup: v27 slot");
    kiln_cfg_summary_t tmp[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(tmp, KILN_CFG_MAX_COUNT);

    uint8_t blob[ZONES_CONFIG_BLOB_MAX_SIZE];
    uint16_t blen = 0;
    kiln_pkg_safety_t pico;
    uint16_t schema = 0;
    TEST_CHECK(kiln_cfg_store_get_full_package(id1, blob, sizeof(blob), &blen, &pico, NULL, 0) &&
                   kiln_cfg_store_get_package_identity(id1, NULL, &schema, NULL),
               "setup: read slot");
    uint8_t legacy[ZONES_CONFIG_BLOB_MAX_SIZE];
    size_t llen = 0;
    uint32_t legacy_hash = 0;
    TEST_CHECK(zones_config_export_canonical_pre_v28(blob, legacy, sizeof(legacy), &llen) &&
                   kiln_package_compute_hash(schema, legacy, (uint16_t)llen, &pico, &legacy_hash),
               "setup: old-firmware hash");

    /* Minimal backup holding only this slot's package: the cross-test stub canonicaliser depends on the
     * global stub blob size, so other tests' (16-byte) slots cannot be validated while it is 896. */
    char *pkg = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
    TEST_CHECK(pkg && body, "scratch alloc");
    if (!pkg || !body) {
        free(pkg);
        free(body);
        return;
    }
    size_t pkg_len = 0;
    TEST_CHECK(kiln_cfg_store_export_package_json(id1, pkg, KILN_CFG_EXPORT_JSON_MAX_LEN, &pkg_len, reason,
                                                  sizeof(reason)),
               "export the slot's package");
    char *hp = strstr(pkg, "\"pkg_hash\":\"0x");
    TEST_CHECK(hp != NULL, "found the package's pkg_hash");
    if (hp) {
        char hex[9];
        snprintf(hex, sizeof(hex), "%08x", (unsigned)legacy_hash);
        memcpy(hp + strlen("\"pkg_hash\":\"0x"), hex, 8);
    }
    snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":1,\"relay_count\":4,\"profiles\":[],"
             "\"zones\":[],\"kiln_configs\":[{\"id\":%d,\"name\":\"V27Restore\",\"is_active\":false,\"package\":%s}]}",
             (int)id1, pkg);
    free(pkg);
    char import_err[256] = {0};
    bool ok = test_backup_import_apply(body, import_err, sizeof(import_err));
    if (!ok) printf("    import error: %s\n", import_err);
    TEST_CHECK(ok, "the v27 backup restores");
    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before, "identity matched: no kiln config CREATEd (slot count unchanged)");
    int renamed = 0;
    for (uint8_t i = 0; i < n_after; i++) {
        if (strstr(after[i].name, "V27Restore") != NULL && strcmp(after[i].name, "V27Restore") != 0) renamed++;
    }
    TEST_CHECK(renamed == 0, "no renamed duplicate of the slot appeared");
    free(body);
    {
        char areason[96];
        (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, areason, sizeof(areason));
    }
    /* Remove this test's v27-shaped slot(s): later tests run with the 16-byte stub blob and could not
     * re-validate them. */
    for (uint8_t i = 0; i < n_after; i++) {
        if (strcmp(after[i].name, "V27Restore") == 0) {
            char dreason[96];
            (void)kiln_cfg_store_delete(after[i].id, true, dreason, sizeof(dreason));
        }
    }
    test_stub_kiln_cfg_export_content_restore();
}

static void test_kiln_configs_present_empty_merge_is_a_no_op(void)
{
    TEST_SECTION("backup_import_apply -- \"kiln_configs\":[] (present but empty) under MERGE mode makes "
                 "no change to the board's existing kiln config slots");
    reset_stub_state();

    // See test_kiln_configs_absent_key_is_a_no_op()'s comment: this file has
    // no way to reset kiln_cfg_store.c's own state, so compare against a
    // BEFORE snapshot rather than an assumed-empty store.
    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);

    int32_t id1 = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("Still Here Marker Slot", -1, &id1, reason, sizeof(reason)),
              "setup: one kiln config slot already exists on the board");

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],\"kiln_configs\":[]}";
    char err[160] = {0};
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, "an explicit empty kiln_configs array must still import cleanly under MERGE");

    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before + 1,
              "MERGE with nothing in the backup's kiln_configs array adds/removes nothing beyond this "
              "test's own setup save");
    bool found = false;
    for (uint8_t i = 0; i < n_after; i++) {
        if (strcmp(after[i].name, "Still Here Marker Slot") == 0) {
            found = true;
            break;
        }
    }
    TEST_CHECK(found, "the pre-existing slot survives an empty-array MERGE untouched");
}

static void test_kiln_configs_malformed_entry_refuses_whole_restore(void)
{
    TEST_SECTION("backup_import_apply -- a malformed kiln_configs[] entry refuses the WHOLE restore "
                 "(profiles/zones included), naming the entry index, with nothing written");
    reset_stub_state();

    // See test_kiln_configs_absent_key_is_a_no_op()'s comment: compare
    // against a BEFORE snapshot, not an assumed-empty store.
    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);

    int32_t id1 = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("Before Restore Marker", -1, &id1, reason, sizeof(reason)),
              "setup: one kiln config slot already exists on the board");

    // A "package" object present but missing required fields (no "kind"/
    // "esp_blob_hex"/"pkg_hash" at all) is refused by
    // kiln_cfg_store_validate_package_json() -- same malformed-envelope path
    // test_kiln_cfg_store.c's own import-refuses-malformed tests exercise,
    // just reached this time through the restore's kiln_configs[] array
    // rather than a direct call.
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,"
        "\"profiles\":[{\"id\":0,\"name\":\"Should Not Land\",\"segment_count\":0}],\"zones\":[],"
        "\"kiln_configs\":[{\"name\":\"Bad Entry\",\"package\":{}}]}";
    char err[160] = {0};
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "a malformed kiln_configs[] entry must refuse the whole restore");
    TEST_CHECK(strstr(err, "kiln_configs[0]") != NULL, "the error names the specific entry index that failed");

    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before + 1,
              "only this test's own setup save landed -- the malformed restore itself wrote nothing "
              "further (no rename/create/delete from the refused body)");
    TEST_CHECK(g_profile_save_calls == 0,
              "the profiles pass never even ran -- kiln_configs[] is validated FIRST, before any profile "
              "candidate is committed, so the whole restore is refused with nothing written anywhere");
}

// Task 7 (bkfinish_assessment.md): active-slot restoration was dropped
// entirely -- a restore's CREATE/RENAME actions never touch active_id (see
// backup_import.c's comment above the file_action_t loop). This is the host
// test that comment promised: a freshly restored slot must not get
// overwritten the moment an unrelated autosave fires, because autosave
// dispatches onto whatever active_id ALREADY was, never onto the slot a
// restore just created.
static void test_kiln_configs_restore_create_leaves_autosave_targeting_the_prior_active_slot(void)
{
    TEST_SECTION("backup_import_apply -- a restored (CREATE) kiln_configs[] slot is not the autosave target: "
                 "active_id survives the restore untouched, and a later autosave_from_live() re-captures the "
                 "PRIOR active slot, not the freshly restored one");
    reset_stub_state();

    // Defensive: this combined test binary shares one fake_kv.c partition
    // table across every test_*.c linked into it (see test_kiln_cfg_store.c),
    // and at least one earlier-running test elsewhere in that shared table
    // calls fake_kv_reset_all() without a same-test hal_kv_init_partition()
    // follow-up, which otherwise leaves kiln_nvs deregistered by the time
    // this test's restore reaches kiln_cfg_store_import_package_json_as()'s
    // commit (observed as HAL_NOT_READY there). hal_kv_init_partition() is
    // documented idempotent (a no-op if already up), so this is safe
    // regardless of what ran before.
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");

    // Slot A: today's live state (thermo_count 3, from reset_stub_state()),
    // saved and therefore active.
    int32_t id_a = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("Active Original", -1, &id_a, reason, sizeof(reason)),
              "setup: slot A saved from the current live state");
    TEST_CHECK(kiln_cfg_store_get_active_id() == id_a, "setup: slot A is active");

    // Change the live state so a package built from it has a genuinely
    // DIFFERENT identity (schema/hash) than slot A's -- otherwise the
    // restore below would match slot A by identity (Case 1/2) instead of
    // creating a new slot, and this test would not be exercising CREATE at
    // all. Neither test_stub_zones_set_thermo_count() nor
    // zones_config_set_pid() reach the byte content
    // kiln_cfg_store_save_current() actually exports in this combined test
    // binary (test_kiln_cfg_store.c's zones_config_export_blob() stub
    // returns a fixed, shared s_stub_export_content buffer, unrelated to
    // either of those setters) -- toggle that buffer's own content directly
    // via its exported test hook instead.
    test_stub_kiln_cfg_export_content_toggle_byte0();
    test_stub_kiln_cfg_export_content_ensure_zone();

    // Capture that new state as a temporary slot B purely to get a real,
    // validly-hashed package JSON for it (kiln_cfg_store_export_package_json
    // exports an already-saved slot's stored blob, not raw live state), then
    // delete B so the board's only real slot is A again -- the restore body
    // built from B's export must land as a CREATE, not match anything.
    int32_t id_b = -1;
    TEST_CHECK(kiln_cfg_store_save_current("Temp For Export", -1, &id_b, reason, sizeof(reason)),
              "setup: slot B (the distinct-identity source) saved");
    char *pkg_json = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    TEST_CHECK(pkg_json != NULL, "test scratch alloc");
    size_t pkg_len = 0;
    TEST_CHECK(kiln_cfg_store_export_package_json(id_b, pkg_json, KILN_CFG_EXPORT_JSON_MAX_LEN, &pkg_len, reason,
                                                  sizeof(reason)),
              "setup: slot B exports a real, validly-hashed package");
    // save_current() made B active; kiln_cfg_store_delete() refuses to
    // delete the active slot outright (finding H5), so point active_id back
    // at A first -- pure bookkeeping, same call this test later proves the
    // real restore path must NOT make (see the comment on the file_action_t
    // loop in backup_import.c).
    TEST_CHECK(kiln_cfg_store_set_active_id_raw(id_a, reason, sizeof(reason)), "setup: active_id restored to A");
    TEST_CHECK(kiln_cfg_store_delete(id_b, true, reason, sizeof(reason)), "setup: slot B removed after export");

    // Rename the package's own name field so the restored slot is
    // unambiguously identifiable ("Temp For Export" -> "Restored Slot",
    // same length so no JSON length/offset bookkeeping is needed).
    char *name_field = strstr(pkg_json, "\"name\":\"Temp For Export\"");
    TEST_CHECK(name_field != NULL, "found the name field to rename before restoring");
    if (name_field) {
        memcpy(name_field, "\"name\":\"Restored Slot  \"", strlen("\"name\":\"Restored Slot  \""));
    }

    char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 256);
    TEST_CHECK(body != NULL, "test scratch alloc");
    snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 256,
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
             "\"kiln_configs\":[{\"is_active\":true,\"package\":%s}]}",
             pkg_json);

    char err[160] = {0};
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, "the restore (a CREATE, distinct identity from slot A) must succeed");

    TEST_CHECK(kiln_cfg_store_get_active_id() == id_a,
              "active_id is UNCHANGED by the restore -- the freshly created slot never becomes active "
              "(task 7: active-slot restoration is dropped entirely)");

    kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
    uint8_t n = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    int32_t id_restored = -1;
    for (uint8_t i = 0; i < n; i++) {
        if (strcmp(rows[i].name, "Restored Slot") == 0) {
            id_restored = rows[i].id;
            break;
        }
    }
    TEST_CHECK(id_restored != -1, "the restored slot exists under its restored name");

    bool restored_pico_populated = false;
    uint16_t restored_schema_before = 0;
    uint32_t restored_hash_before = 0;
    TEST_CHECK(kiln_cfg_store_get_package_identity(id_restored, &restored_pico_populated, &restored_schema_before,
                                                   &restored_hash_before),
              "read back the restored slot's identity right after the restore");

    // The live state is still the byte-toggled export state set above
    // (nothing since has changed it). An autosave now must recapture SLOT A (the
    // prior active slot) -- never the freshly restored slot, which
    // active_id was never pointed at.
    TEST_CHECK(kiln_cfg_store_autosave_from_live(reason, sizeof(reason)), "autosave_from_live() succeeds");
    TEST_CHECK(kiln_cfg_store_get_active_id() == id_a, "active_id is still slot A after the autosave");

    uint16_t restored_schema_after = 0;
    uint32_t restored_hash_after = 0;
    TEST_CHECK(kiln_cfg_store_get_package_identity(id_restored, &restored_pico_populated, &restored_schema_after,
                                                   &restored_hash_after),
              "read back the restored slot's identity again after the autosave");
    TEST_CHECK(restored_schema_after == restored_schema_before && restored_hash_after == restored_hash_before,
              "the freshly restored slot's content is BIT-FOR-BIT UNCHANGED by the autosave -- it was not the "
              "autosave's target");

    // Sanity: prove the autosave was not simply a no-op -- slot A's own
    // identity must now match the restored slot's (both were captured from
    // the same byte-toggled live state, at different times), confirming
    // autosave really did re-capture SOMETHING.
    bool a_pico_populated = false;
    uint16_t a_schema_after = 0;
    uint32_t a_hash_after = 0;
    TEST_CHECK(kiln_cfg_store_get_package_identity(id_a, &a_pico_populated, &a_schema_after, &a_hash_after),
              "read back slot A's identity after the autosave");
    TEST_CHECK(a_schema_after == restored_schema_before && a_hash_after == restored_hash_before,
              "slot A's identity now matches the live state actually captured by the autosave, proving the "
              "autosave really ran (not a silent no-op) against the RIGHT slot");

    free(pkg_json);
    free(body);
}

// L13: after a factory reset the board has NO active kiln config. A backup whose zones land and whose
// kiln config is marked active then makes that slot active again, and the zones module is told a batch
// committed (so the "storage was reset" notice clears without a restart). With the board already holding
// an active slot (the test above) or with no zones in the backup, nothing is marked.
static void test_kiln_configs_restore_marks_active_only_on_a_reset_board_with_zones(void)
{
    TEST_SECTION("L13: a restore into a board with no active kiln config, zones landing, marks the "
                 "backup's active slot active and notes the zones commit; no zones, no mark");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    test_stub_kiln_cfg_export_content_toggle_byte0();
    test_stub_kiln_cfg_export_content_ensure_zone();
    int32_t id_b = -1;
    char reason[160] = {0};
    TEST_CHECK(kiln_cfg_store_save_current("Temp For Export", -1, &id_b, reason, sizeof(reason)),
               "setup: source slot saved");
    char *pkg_json = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN + 400);
    TEST_CHECK(pkg_json != NULL && body != NULL, "test scratch alloc");
    if (!pkg_json || !body) {
        free(pkg_json);
        free(body);
        return;
    }
    size_t pkg_len = 0;
    TEST_CHECK(kiln_cfg_store_export_package_json(id_b, pkg_json, KILN_CFG_EXPORT_JSON_MAX_LEN, &pkg_len, reason,
                                                  sizeof(reason)),
               "setup: the source slot exports a real package");
    /* A reset board: no active slot, and the source slot gone so the restore CREATEs. */
    (void)kiln_cfg_store_set_active_id_raw(KILN_CFG_NO_ACTIVE_ID, reason, sizeof(reason));
    TEST_CHECK(kiln_cfg_store_delete(id_b, true, reason, sizeof(reason)), "setup: source slot removed");
    char *name_field = strstr(pkg_json, "\"name\":\"Temp For Export\"");
    TEST_CHECK(name_field != NULL, "found the name field to rename");
    if (name_field) {
        memcpy(name_field, "\"name\":\"Restored Slot  \"", strlen("\"name\":\"Restored Slot  \""));
    }

    /* Backup WITHOUT zones: the active mark is not applied. */
    snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 400,
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
             "\"kiln_configs\":[{\"is_active\":true,\"package\":%s}]}",
             pkg_json);
    char err[160] = {0};
    g_batch_committed_calls = 0;
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "the restore without zones succeeds");
    TEST_CHECK(kiln_cfg_store_get_active_id() == KILN_CFG_NO_ACTIVE_ID,
               "no zones landed: the restored slot is NOT made active");
    TEST_CHECK(g_batch_committed_calls == 0, "no zones landed: no zones commit is noted");

    /* Same backup WITH zones: the restored slot is active and the commit is noted. The slot now
     * matches by identity (Case 1), which is the path a second restore of the same backup takes. */
    snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN + 400,
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
             "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}],"
             "\"kiln_configs\":[{\"is_active\":true,\"package\":%s}]}",
             pkg_json);
    err[0] = '\0';
    int begins = g_save_begin_calls, ends = g_save_end_calls;
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "the restore with zones succeeds");
    TEST_CHECK(kiln_cfg_store_get_active_id() != KILN_CFG_NO_ACTIVE_ID,
               "zones landed on a board with no active slot: the backup's active slot is active again");
    TEST_CHECK(g_batch_committed_calls >= 1, "the zones commit is noted (clears the storage-reset notice)");
    TEST_CHECK(g_save_begin_calls == begins + 1 && g_save_end_calls == ends + 1,
               "the import brackets itself with exactly one save begin and one end");
    /* A board that already has an active choice: the restore marks the backup's configuration active at the end, and the owner's own configuration stays as it was. */
    int32_t id_other = -1;
    TEST_CHECK(kiln_cfg_store_save_current("Other Active", -1, &id_other, reason, sizeof(reason)), "setup: the owner's own slot is saved");
    TEST_CHECK(kiln_cfg_store_set_active_id_raw(id_other, reason, sizeof(reason)), "setup: and made the active one");
    int32_t id_restored = -1;
    for (int32_t k = 0; k < 64; k++) {
        char nm[KILN_CFG_NAME_MAX_LEN + 1];
        if (k != id_other && kiln_cfg_store_get_name(k, nm, sizeof(nm)) && strncmp(nm, "Restored Slot", 13) == 0) { id_restored = k; break; }
    }
    TEST_CHECK(id_restored >= 0, "setup: found the slot the first restore created");
    if (id_restored >= 0) TEST_CHECK(kiln_cfg_store_delete(id_restored, true, reason, sizeof(reason)), "setup: restored slot removed so the next restore creates it again");
    err[0] = '\0';
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "the restore onto a board with an active slot succeeds");
    {
        char nm[KILN_CFG_NAME_MAX_LEN + 1] = "";
        (void)kiln_cfg_store_get_name(kiln_cfg_store_get_active_id(), nm, sizeof(nm));
        TEST_CHECK(strncmp(nm, "Restored Slot", 13) == 0, "the backup's active configuration is active at the end, also over another active one");
    }
    free(pkg_json);
    free(body);
}

// 2026-09-15 (Opus adversarial re-review, F6): before this fix,
// backup_export.c read zones_config_get_safety_tc_type() -- the ESP's own
// cache, which can be stale relative to the Pico's actual configured
// value (exactly the class of bug N5 already fixed on the GET-page path).
// This proves the export path was actually switched to the live getter:
// the two stubs are seeded with DIFFERENT values, and only the live one
// may appear in the emitted JSON.
static void test_export_emits_live_pico_tc_type_not_stale_esp_cache(void)
{
    TEST_SECTION("backup_export_get_handler -- emits the LIVE Pico tc_type, not the possibly-stale "
                 "ESP-side cache (F6)");
    reset_stub_state();
    s_safety_tc_type = 3;  // stale ESP cache -- must NOT appear
    s_pico_tc_type = 9;    // live Pico read-back -- must appear
    s_pico_tc_type_known = true;

    esp_err_t err = run_export();

    TEST_CHECK(err == ESP_OK, "backup_export_get_handler must return ESP_OK");
    TEST_CHECK(strstr(s_export_body, "\"safety_tc_type\":9") != NULL,
              "the live Pico value (9) is emitted");
    TEST_CHECK(strstr(s_export_body, "\"safety_tc_type\":3") == NULL,
              "the stale ESP-cached value (3) must not be emitted");

    // Unknown (never fetched from the Pico yet) must not fabricate a
    // plausible-looking value either -- same "0 only when known" convention
    // zones_http_get.c uses.
    reset_stub_state();
    s_safety_tc_type = 3;
    s_pico_tc_type = 9;
    s_pico_tc_type_known = false;
    err = run_export();
    TEST_CHECK(err == ESP_OK, "backup_export_get_handler must still return ESP_OK when unknown");
    TEST_CHECK(strstr(s_export_body, "\"safety_tc_type\":0") != NULL,
              "an unknown live value is emitted as 0, not the stale ESP cache (3) nor the "
              "stub's own unknown-but-set value (9)");
}

// The round trip: export a known config, then feed the SAME emitted JSON
// back into backup_import_apply() (real handler, real reader, same as any
// other test in this file) against a DIFFERENT starting state, and check the
// result matches what was exported bit for bit on every field the export
// test above already pinned down -- including the version-4 fields
// (fuzzy_strength_pct, the indexed coupling_c%u keys, settings_source,
// control_mode) the task brief calls out by name.
static void test_export_round_trips_through_import_to_identical_config(void)
{
    TEST_SECTION("backup_export_get_handler -> backup_import_apply -- round trip reproduces the exact config");
    reset_stub_state();

    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "Cone6", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x03;
    p.segment_count = 1;
    p.segments[0].target_c = 1200.0f;
    p.segments[0].ramp_c_per_hr = 100.0f;
    p.segments[0].dwell_min = 10;
    test_stub_profiles_set(0, &p);

    zones_config_set_pid(1, 5.0f, 0.6f, 0.02f);
    zones_config_set_tc_type(1, 4);
    zones_config_set_name(1, "Mid");
    zones_config_set_relay_mask(1, 0x02);
    zones_config_set_thermo_mask(1, 0x02);
    zones_config_set_ct_mask(1, 0x02);
    zones_config_set_cal_offset(1, 0.75f);
    s_writes[1].tc_sheath_tau_s = 180.0f; /* protection tube, ZONES_CFG v27 */
    test_stub_zones_set_model(1, 40.0f, 200.0f, 8.0f);
    s_writes[1].model_source = ZONE_MODEL_SOURCE_EFFECTIVE; /* C1: provenance must survive the round trip */
    test_stub_zones_set_max_ramp(1, true, 150.0f);
    zones_config_set_sanity_rate(1, 2.5f);
    zones_config_set_control_mode(1, 3);
    zones_config_set_temp_limits(1, 1250.0f, -15.0f);
    zones_config_set_heater_cfg(1, 60000.0f, 200.0f, 200.0f);
    zones_config_set_fuzzy_strength_pct(1, 42.25f);
    zones_config_set_coupling_cell(1, 0, 10.5f, 0.0f, 0.0f);
    zones_config_set_coupling_cell(1, 2, 3.25f, 0.0f, 0.0f);
    zones_config_set_settings_source(1, SRC_GROUP_LIMITS, 2);
    zones_config_set_coupling_diag_k_dc(1, 33.5f);
    zones_config_set_failsafe_state(1, true);
    zones_config_set_hyst_c(1, 4.5f);
    zones_config_set_min_on_s(1, 30);
    zones_config_set_min_off_s(1, 45);

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "export must succeed");
    TEST_CHECK(s_export_body != NULL && s_export_len > 0, "export must have produced a body to import back");

    /* Reset to a DIFFERENT state (not all-zero, not the exported values) so
     * a re-import that silently no-ops would be caught by every field below
     * still reading the wrong, pre-import value rather than accidentally
     * matching by coincidence. */
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 1.0f, 1.0f);
    zones_config_set_settings_source(1, SRC_GROUP_LIMITS, 0);
    zones_config_set_failsafe_state(1, false);
    zones_config_set_hyst_c(1, 1.0f);
    zones_config_set_min_on_s(1, 1);
    zones_config_set_min_off_s(1, 1);
    g_total_write_calls = 0;

    char import_err[256];
    bool ok = test_backup_import_apply(s_export_body, import_err, sizeof(import_err));
    if (!ok) printf("    round-trip refusal: %s\n", import_err);
    TEST_CHECK(ok, "re-importing exactly what was just exported must succeed");

    TEST_CHECK_NEAR(s_writes[1].kp, 5.0, 1e-6, "pid_kp round-trips through export->import");
    TEST_CHECK_NEAR(s_writes[1].ki, 0.6, 1e-6, "pid_ki round-trips through export->import");
    TEST_CHECK_NEAR(s_writes[1].kd, 0.02, 1e-6, "pid_kd round-trips through export->import");
    TEST_CHECK(s_writes[1].tc_type == 4, "tc_type round-trips");
    TEST_CHECK(strcmp(s_writes[1].name, "Mid") == 0, "name round-trips");
    TEST_CHECK(s_writes[1].relay_mask == 0x02 && s_writes[1].thermo_mask == 0x02 && s_writes[1].ct_mask == 0x02,
              "masks round-trip");
    TEST_CHECK_NEAR(s_writes[1].cal_offset_c, 0.75, 1e-6, "cal_offset_c round-trips");
    TEST_CHECK(s_writes[1].set_model_source_called && s_writes[1].model_source == ZONE_MODEL_SOURCE_EFFECTIVE,
               "model_source round-trips through export->import (C1)");
    TEST_CHECK(s_writes[1].set_sheath_called, "tc_sheath_tau_s is committed on import");
    TEST_CHECK_NEAR(s_writes[1].tc_sheath_tau_s, 180.0, 1e-6, "tc_sheath_tau_s round-trips");
    TEST_CHECK_NEAR(s_writes[1].sanity_rate_c_per_min, 2.5, 1e-6, "sanity_rate_c_per_min round-trips");
    TEST_CHECK(s_writes[1].control_mode == 3, "control_mode round-trips");
    TEST_CHECK_NEAR(s_writes[1].max_temp_c, 1250.0, 1e-6, "max_temp_c round-trips");
    TEST_CHECK_NEAR(s_writes[1].min_temp_c, -15.0, 1e-6, "min_temp_c round-trips");
    TEST_CHECK_NEAR(s_writes[1].heater_window_ms, 60000.0, 1e-6, "heater_window_ms round-trips");
    TEST_CHECK_NEAR(s_writes[1].fuzzy_strength_pct, 42.25, 1e-6, "fuzzy_strength_pct round-trips");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[0], 10.5, 1e-3, "coupling_c0 round-trips (through the .4f/.4f wire format)");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[2], 3.25, 1e-3, "coupling_c2 round-trips, DISTINCT from coupling_c0");
    TEST_CHECK(s_writes[1].coupling_coeff[1] == 0.0f, "the diagonal cell round-trips as 0");
    TEST_CHECK_NEAR(s_writes[1].coupling_diag_k_dc, 33.5, 1e-3,
                    "coupling_diag_k_dc round-trips through export->import");
    TEST_CHECK(s_writes[1].settings_source[SRC_GROUP_LIMITS] == 2, "settings_source round-trips (NOT the 0 left over from the "
              "pre-import poison state above, proving import actually ran, not a no-op that left it alone)");
    TEST_CHECK(s_writes[1].set_failsafe_state_called && s_writes[1].failsafe_state == true,
              "failsafe_state round-trips (NOT the false left over from the pre-import poison state)");
    TEST_CHECK_NEAR(s_writes[1].hyst_c, 4.5, 1e-6, "hyst_c round-trips (NOT the 1.0 poison value)");
    TEST_CHECK(s_writes[1].min_on_s == 30, "min_on_s round-trips (NOT the 1 poison value)");
    TEST_CHECK(s_writes[1].min_off_s == 45, "min_off_s round-trips (NOT the 1 poison value)");

    TEST_CHECK(g_profile_save_calls == 1, "the one exported profile was re-committed");
    TEST_CHECK(strcmp(g_last_saved_profile.name, "Cone6") == 0, "profile name round-trips");
    TEST_CHECK(g_last_saved_profile.zone_mask == 0x03, "profile zone_mask round-trips");
    TEST_CHECK(g_last_saved_profile.segment_count == 1, "profile segment_count round-trips");
    TEST_CHECK_NEAR(g_last_saved_profile.segments[0].target_c, 1200.0, 1e-6, "profile segment target_c round-trips");
    TEST_CHECK_NEAR(g_last_saved_profile.segments[0].ramp_c_per_hr, 100.0, 1e-6, "profile segment ramp_c_per_hr round-trips");
    TEST_CHECK(g_last_saved_profile.segments[0].dwell_min == 10, "profile segment dwell_min round-trips");
    TEST_CHECK(g_settings_source_save_calls == 1,
              "the whole zone-field batch above persists through exactly one "
              "zones_config_save_now() call, not one per field");
}

// Bench A4 (2026-09-28): an export/import round trip of a live 3-zone
// matrix with zone 2 typed ZONE_TYPE_ON_OFF zeroed every coupling cell
// touching zone 2 -- as either row (z2[0], z2[1]) or column (z0[2], z1[2])
// -- while cells that never touch zone 2 (z0[1], z1[0]) survived untouched.
// Root cause: backup_export.c read the matrix through
// zones_config_get_coupling(), which deliberately zeroes any row/column
// touching an on/off zone as a live-control-loop guard (docs/
// ON_OFF_ZONE.md sec 1) -- exporting through that masking getter
// permanently lost the real stored value the moment it was written back by
// import via zones_config_set_coupling_cell() (which has no on/off
// awareness at all). Fix: export now reads zones_config_get_coupling_raw(),
// the unmasked sibling, so the true stored matrix round-trips regardless of
// the zone's current type. This test sets up exactly the bench matrix,
// exports with zone 2 on/off, and proves every cell -- including the ones
// touching zone 2 -- comes back unchanged.
static void test_export_preserves_coupling_matrix_when_a_zone_is_on_off(void)
{
    TEST_SECTION("backup_export_get_handler -> backup_import_apply -- coupling matrix round-trips "
                 "unchanged even when one zone is ZONE_TYPE_ON_OFF (bench A4, 2026-09-28)");
    reset_stub_state();

    /* Seed all three zones' PID so export sees them as configured, then the
     * exact bench matrix: z0=[0,25.42,24.52] z1=[12.44,0,28.69] z2=[8.08,10.81,0]. */
    for (uint8_t zi = 0; zi < 3; zi++) {
        TEST_CHECK(zones_config_set_pid(zi, 1.0f, 0.1f, 0.0f), "seed zone pid so export answers");
    }
    TEST_CHECK(zones_config_set_coupling_cell(0, 1, 25.42f, 0.0f, 0.0f), "seed z0[1]");
    TEST_CHECK(zones_config_set_coupling_cell(0, 2, 24.52f, 0.0f, 0.0f), "seed z0[2]");
    TEST_CHECK(zones_config_set_coupling_cell(1, 0, 12.44f, 0.0f, 0.0f), "seed z1[0]");
    TEST_CHECK(zones_config_set_coupling_cell(1, 2, 28.69f, 0.0f, 0.0f), "seed z1[2]");
    TEST_CHECK(zones_config_set_coupling_cell(2, 0, 8.08f, 0.0f, 0.0f), "seed z2[0]");
    TEST_CHECK(zones_config_set_coupling_cell(2, 1, 10.81f, 0.0f, 0.0f), "seed z2[1]");

    /* Zone 2 is currently ZONE_TYPE_ON_OFF on the bench -- set directly on
     * the stub state (not through zones_config_set_zone_type(), which this
     * file's own stub also just writes into s_writes -- either is
     * equivalent here). */
    s_writes[2].zone_type = (uint8_t)ZONE_TYPE_ON_OFF;

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "export must succeed with an on/off zone present");
    TEST_CHECK(s_export_body != NULL && s_export_len > 0, "export must have produced a body");

    /* Poison every cell to a value distinct from both the real matrix and
     * zero, so a re-import that silently no-ops or that lands a real zero
     * is equally detectable. */
    for (uint8_t a = 0; a < 3; a++) {
        for (uint8_t b = 0; b < 3; b++) {
            if (a != b) {
                s_writes[a].coupling_coeff[b] = 99.0f;
            }
        }
    }
    g_total_write_calls = 0;

    char import_err[256];
    bool ok = test_backup_import_apply(s_export_body, import_err, sizeof(import_err));
    TEST_CHECK(ok, "re-importing the exported on/off-zone matrix must succeed");

    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[1], 25.42, 1e-3, "z0[1] round-trips (touches no on/off zone)");
    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[2], 24.52, 1e-3,
                    "z0[2] round-trips -- NOT zeroed by exporting through the on/off column mask");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[0], 12.44, 1e-3, "z1[0] round-trips (touches no on/off zone)");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[2], 28.69, 1e-3,
                    "z1[2] round-trips -- NOT zeroed by exporting through the on/off column mask");
    TEST_CHECK_NEAR(s_writes[2].coupling_coeff[0], 8.08, 1e-3,
                    "z2[0] round-trips -- NOT zeroed by exporting through the on/off row mask");
    TEST_CHECK_NEAR(s_writes[2].coupling_coeff[1], 10.81, 1e-3,
                    "z2[1] round-trips -- NOT zeroed by exporting through the on/off row mask");
}

// Import-side sibling of the test above (2026-09-28 review of the A4 fix):
// backup_import.c's per-cell commit merge reads the CURRENT coefficient back
// for any cell whose import supplies tau/dead_time but omits coupling_c%u,
// then writes it straight back through zones_config_set_coupling_cell().
// Reading that through the masking zones_config_get_coupling() committed a
// real 0.0 over the stored coefficient of any cell touching an on/off zone
// -- the same loss as the export bug, via a tau-only (hand-edited or
// partial) backup instead of a plain round trip.
static void test_import_tau_only_cell_preserves_coeff_touching_on_off_zone(void)
{
    TEST_SECTION("backup_import_apply -- a tau-only cell touching an on/off zone preserves the "
                 "stored coupling coefficient instead of committing the masked 0.0");
    reset_stub_state();

    TEST_CHECK(zones_config_set_coupling_cell(0, 2, 24.52f, 111.0f, 22.0f), "seed z0[2] coeff/tau/dead_time");
    s_writes[2].zone_type = (uint8_t)ZONE_TYPE_ON_OFF;
    memset(s_writes[0].set_coupling_cell_called, 0, sizeof(s_writes[0].set_coupling_cell_called));
    g_total_write_calls = 0;

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"coupling_tau_c2\":200.0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a tau-only cell entry must import");
    TEST_CHECK(s_writes[0].set_coupling_cell_called[2], "cell 2 was committed (tau supplied)");
    TEST_CHECK_NEAR(s_writes[0].coupling_tau_s[2], 200.0, 1e-6, "the supplied tau_s was updated");
    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[2], 24.52, 1e-3,
                    "z0[2] coeff PRESERVED at the stored 24.52 -- not the masked 0.0 for an on/off column");
    TEST_CHECK_NEAR(s_writes[0].coupling_dead_time_s[2], 22.0, 1e-6, "dead_time_s preserved");
}

// A NON-empty timing_profiles[] bundle: this is the case the empty-bundle
// fix above deliberately does NOT exercise, so it needs its own test proving
// the bundle itself round-trips and a zone's timing_profile index that
// legitimately points into it is both validated and restored.
static void test_timing_profiles_bundle_round_trips_nonempty(void)
{
    TEST_SECTION("backup_import_apply -- non-empty timing_profiles[] bundle round-trips, "
                 "and a zone's timing_profile index pointing into it is restored");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
        "\"timing_profiles\":["
        "{\"name\":\"Slow\",\"progress_duty_min\":0.1,\"progress_window_s\":60,"
        "\"drift_hysteresis_c\":1.5,\"frozen_eps_c\":0.2,\"cross_zone_period_s\":30,"
        "\"bangbang_hysteresis_c\":2.0,\"cooling_limited_margin_c\":5.0,"
        "\"cooling_limited_hold_s\":120,\"ramp_lock_band_c\":25},"
        "{\"name\":\"Fast\",\"progress_duty_min\":0.5,\"progress_window_s\":10,"
        "\"drift_hysteresis_c\":0.5,\"frozen_eps_c\":0.1,\"cross_zone_period_s\":5,"
        "\"bangbang_hysteresis_c\":1.0,\"cooling_limited_margin_c\":2.0,"
        "\"cooling_limited_hold_s\":30,\"ramp_lock_band_c\":25}],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"timing_profile\":1}]}";
    char err[256];
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, "importing a real, non-empty timing_profiles[] bundle with a zone index inside it must succeed");
    TEST_CHECK(s_timing_profile_count == 2, "both timing_profiles[] entries were committed");
    TEST_CHECK(strcmp(s_timing_profiles[0].name, "Slow") == 0, "profile 0 name round-trips");
    TEST_CHECK(strcmp(s_timing_profiles[1].name, "Fast") == 0, "profile 1 name round-trips");
    TEST_CHECK_NEAR(s_timing_profiles[1].progress_duty_min, 0.5, 1e-6, "profile 1 progress_duty_min round-trips");
    TEST_CHECK(s_writes[0].set_timing_profile_index_called && s_writes[0].timing_profile_index == 1,
              "zone 0's timing_profile index (1) is restored once the bundle it points into is committed");

    // Negative half of the same scenario: an index that overflows the
    // bundle actually present in the SAME backup must reject the whole
    // import, not silently clamp or skip.
    reset_stub_state();
    const char *bad_body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
        "\"timing_profiles\":["
        "{\"name\":\"Slow\",\"progress_duty_min\":0.1,\"progress_window_s\":60,"
        "\"drift_hysteresis_c\":1.5,\"frozen_eps_c\":0.2,\"cross_zone_period_s\":30,"
        "\"bangbang_hysteresis_c\":2.0,\"cooling_limited_margin_c\":5.0,"
        "\"cooling_limited_hold_s\":120,\"ramp_lock_band_c\":25}],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"timing_profile\":1}]}";
    char err2[256];
    bool ok2 = test_backup_import_apply(bad_body, err2, sizeof(err2));
    TEST_CHECK(!ok2, "a timing_profile index (1) that overflows a NON-empty 1-entry bundle must be refused");
    TEST_CHECK(!s_writes[0].set_timing_profile_index_called, "the refused import must not have written anything");

    // EA-12: ramp_lock_band_c above drift - 5 is CLAMPED on import (old backups restore), drift 0 means 25.
    static const char *const k_tpl =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
        "\"timing_profiles\":[{\"name\":\"Slow\",\"progress_duty_min\":0.1,\"progress_window_s\":60,"
        "\"drift_hysteresis_c\":%s,\"frozen_eps_c\":0.2,\"cross_zone_period_s\":30,"
        "\"bangbang_hysteresis_c\":2.0,\"cooling_limited_margin_c\":5.0,"
        "\"cooling_limited_hold_s\":120,\"ramp_lock_band_c\":%s}],\"zones\":[]}";
    static const struct {
        const char *drift, *lock;
        float want, want_drift;
    } k_cases[] = {{"10", "25", 5.0f, 10.0f}, {"25", "21", 20.0f, 25.0f}, {"25", "20", 20.0f, 25.0f},
                   {"0", "25", 20.0f, 0.0f}, {"0", "20", 20.0f, 0.0f}, {"40", "25", 25.0f, 40.0f},
                   // EA-12 review: lock 0 means the default 25 C, so it clamps like an explicit 25.
                   {"10", "0", 5.0f, 10.0f}, {"0", "0", 20.0f, 0.0f},
                   // effective drift < 6: lock 1, drift raised to 6.
                   {"1.5", "25", 1.0f, 6.0f}, {"1.5", "0", 1.0f, 6.0f}, {"5", "3", 1.0f, 6.0f}};
    for (size_t ci = 0; ci < sizeof(k_cases) / sizeof(k_cases[0]); ci++) {
        char tb[1024];
        char eb[256];
        reset_stub_state();
        snprintf(tb, sizeof(tb), k_tpl, k_cases[ci].drift, k_cases[ci].lock);
        bool okc = test_backup_import_apply(tb, eb, sizeof(eb));
        TEST_CHECK(okc, "EA-12: backup import restores instead of refusing");
        TEST_CHECK_NEAR(s_timing_profiles[0].ramp_lock_band_c, k_cases[ci].want, 1e-6,
                        "EA-12: lock band clamped to drift - 5 (0 = 25 C default), valid values unchanged");
        TEST_CHECK_NEAR(s_timing_profiles[0].drift_hysteresis_c, k_cases[ci].want_drift, 1e-6,
                        "EA-12: drift stays, or is raised to 6 when the effective drift is below 6");
    }
}

// ---------------------------------------------------------------------------
// coupling_tau_c%u/coupling_dead_time_c%u "omit preserves" merge (backup_
// http.c ~1519-1553, ZONES_CFG_VERSION 11->12). Untested before this: every
// set_coupling_cell() seed in the tests above uses (0.0f, 0.0f) for tau/dead
// time, so a total failure to carry either field -- including a transposed
// (zone, neighbor) index -- would still read back as 0 and pass. These use
// NONZERO, ASYMMETRIC per-pair values (pair (0,1) != pair (1,0)) so a
// transpose or index bug fails loudly instead of coincidentally matching.
// ---------------------------------------------------------------------------

static void test_v4_coupling_tau_dead_time_round_trip_asymmetric_per_pair(void)
{
    TEST_SECTION("backup_import_apply -- coupling_tau_c%u/coupling_dead_time_c%u round-trip "
                 "exactly, per cell, with pair (0,1) DISTINCT from pair (1,0) so a transposed "
                 "index would fail rather than coincidentally match");
    reset_stub_state();

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
        "\"zones\":["
        "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_c1\":5.0,\"coupling_tau_c1\":120.5,\"coupling_dead_time_c1\":30.5},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_c0\":7.0,\"coupling_tau_c0\":450.0,\"coupling_dead_time_c0\":95.0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed coupling_tau_c%u/coupling_dead_time_c%u entry must import");
    TEST_CHECK(s_writes[0].set_coupling_cell_called[1], "zone 0's cell 1 (pair (0,1)) was committed");
    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[1], 5.0, 1e-6, "pair (0,1) coeff round-trips");
    TEST_CHECK_NEAR(s_writes[0].coupling_tau_s[1], 120.5, 1e-6, "pair (0,1) tau_s round-trips");
    TEST_CHECK_NEAR(s_writes[0].coupling_dead_time_s[1], 30.5, 1e-6, "pair (0,1) dead_time_s round-trips");
    TEST_CHECK(s_writes[1].set_coupling_cell_called[0], "zone 1's cell 0 (pair (1,0)) was committed");
    TEST_CHECK_NEAR(s_writes[1].coupling_coeff[0], 7.0, 1e-6, "pair (1,0) coeff round-trips, DISTINCT from pair (0,1)");
    TEST_CHECK_NEAR(s_writes[1].coupling_tau_s[0], 450.0, 1e-6,
                    "pair (1,0) tau_s round-trips as 450.0, NOT pair (0,1)'s 120.5 -- proves "
                    "orientation isn't swapped");
    TEST_CHECK_NEAR(s_writes[1].coupling_dead_time_s[0], 95.0, 1e-6,
                    "pair (1,0) dead_time_s round-trips as 95.0, NOT pair (0,1)'s 30.5");
}

// C3 fix round (L-3): restore commits the fit context against the BACKUP's own loss model, not the board's current
// one. A backup whose fit temperature lies outside the board's present loss-model range used to be refused at commit.
static void test_restore_fit_context_checked_against_the_backups_own_loss_model(void)
{
    TEST_SECTION("L-3: restore of a self-consistent backup whose fit temperature is outside the board's CURRENT loss "
                 "model range is accepted; the backup's own loss model lands");
    reset_stub_state();
    const float fit_t = 900.0f, fit_a = 20.0f;
    TEST_CHECK(zones_config_set_pid(1, 5.0f, 0.6f, 0.02f), "seed zone 1 pid");
    TEST_CHECK(zones_config_set_loss_model_no_save(1, 1, 0.0002f, 1e-13f, 20.0f, 300.0f, 1100.0f),
               "seed the backup's own loss model (range up to 1100)");
    TEST_CHECK(zones_config_set_model_fit_context(1, fit_t, fit_a), "seed a fit temperature inside it");
    test_stub_zones_set_model(1, 0.123456789f, 987.654321f, 33.333333f);
    TEST_CHECK(run_export() == ESP_OK && s_export_body != NULL, "export succeeds");
    char *first = s_export_body ? strdup(s_export_body) : NULL;
    TEST_CHECK(first != NULL, "copy export");
    if (!first) {
        return;
    }
    /* The board now holds a different, narrower loss model (range up to 600): the backup's fit temperature (900) is
     * outside it, but inside the backup's own model. */
    reset_stub_state();
    test_stub_zones_set_model(1, 1.0f, 2.0f, 3.0f);
    TEST_CHECK(zones_config_set_model_fit_context(1, 300.0f, 20.0f), "board fit temperature");
    TEST_CHECK(zones_config_set_loss_model_no_save(1, 1, 0.0002f, 1e-13f, 20.0f, 100.0f, 600.0f),
               "board loss model, narrower");
    char err[256];
    TEST_CHECK(test_backup_import_apply(first, err, sizeof(err)), "the self-consistent backup restores");
    TEST_CHECK(s_writes[1].model_fit_temp_c == fit_t, "fit temperature restored");
    TEST_CHECK(s_writes[1].loss_source == 1 && s_writes[1].loss_t_hi_c == 1100.0f && s_writes[1].loss_t_lo_c == 300.0f,
               "the backup's loss model is the one that lands");
    free(first);
}

// 2026-10-05 bench finding: backup_export, backup_import, backup_export again
// gave a different kiln_configs package (7 float bytes in the coupling
// tau/dead-time area plus the CRC, so pkg_hash moved too) although every other
// section matched. Export printed the identified (non-round) plant values with
// %.1f/%.2f, import wrote the rounded text back into the live zones, and the
// active kiln config slot is autosaved from live zones. Same class as the
// 2026-09-28 pid %.9g fix: the fields must be exported at round-trip precision.
// Asserts the second export is byte-identical to the first and that the live
// floats are bit-exact after import.
//
// NOTE: the final strcmp alone would NOT catch the regression: rounded text
// re-exports as the same rounded text, so two exports of a rounded value are
// byte-identical even though the live float changed. The memcmp assertions on
// the live values after import are what fail on a lossy export format; the
// strcmp only guards the whole-document shape. Review round 1 (2026-10-05)
// extended the field set to max_ramp_c_per_hr (autotune writes it), the four
// tuning_* floats, model tau/dead_time and the other user-entered floats.
static void test_export_import_export_is_byte_identical_for_non_round_floats(void)
{
    TEST_SECTION("backup export -> import -> export is byte-identical with non-round identified floats "
                 "(coupling tau/dead_time, model_fit, coil_power, autotune_baseline_k_dc)");
    reset_stub_state();

    const float tau = 123.456789f, dead = 45.678901f, fit_t = 632.7435f, fit_a = 110.78753f;
    const float coil = 2750.4567f, base = 1.23456789f;
    TEST_CHECK(zones_config_set_pid(1, 5.0f, 0.6f, 0.02f), "seed zone 1 pid");
    TEST_CHECK(zones_config_set_coupling_cell(1, 0, 10.5f, tau, dead), "seed zone 1 coupling cell (1,0)");
    TEST_CHECK(zones_config_set_model_fit_context(1, fit_t, fit_a), "seed zone 1 model_fit context");
    TEST_CHECK(zones_config_set_coil_power_w(1, coil), "seed zone 1 coil_power_w");
    TEST_CHECK(zones_config_set_autotune_baseline_k_dc(1, base), "seed zone 1 autotune_baseline_k_dc");
    const float m_k = 0.123456789f, m_tau = 987.654321f, m_dead = 33.333333f, ramp = 187.654321f;
    /* export's model/max_ramp getters are the test_profile_feasibility.c hooks, not the setters */
    test_stub_zones_set_model(1, m_k, m_tau, m_dead);
    test_stub_zones_set_max_ramp(1, true, ramp);
    zone_tuning_quality_t tq;
    memset(&tq, 0, sizeof(tq));
    tq.valid = true;
    tq.method = 1;
    tq.rule = 2;
    tq.settled = true;
    tq.tau_consistent = true;
    tq.baseline_c = 24.567891f;
    tq.step_ambient_c = 23.123457f;
    tq.raw_rise_c = 88.123459f;
    tq.rise_inf_c = 95.987654f;
    TEST_CHECK(zones_config_set_tuning_quality(1, &tq), "seed zone 1 tuning_quality (valid=1, non-round floats)");

    TEST_CHECK(run_export() == ESP_OK, "first export succeeds");
    TEST_CHECK(s_export_body != NULL && s_export_len > 0, "first export produced a body");
    char *first = s_export_body ? strdup(s_export_body) : NULL;
    TEST_CHECK(first != NULL, "copy first export");
    if (!first) {
        return;
    }

    /* Poison the stub's live values (reset_stub_state clears s_writes[], which
     * backs these getters), then restore from the first export. */
    reset_stub_state();
    /* reset_stub_state() does not clear the tuning-record storage (it lives in
     * test_profile_feasibility.c), so poison it explicitly: otherwise import's
     * "file matches live" branch would reinstate the seeded record and this
     * part of the test would pass vacuously. */
    zone_tuning_quality_t poison;
    memset(&poison, 0, sizeof(poison));
    poison.baseline_c = 1.0f;
    poison.step_ambient_c = 2.0f;
    poison.raw_rise_c = 3.0f;
    poison.rise_inf_c = 4.0f;
    test_stub_zones_set_full_tuning_quality(1, &poison);
    test_stub_zones_set_model(1, 1.0f, 2.0f, 3.0f);
    test_stub_zones_set_max_ramp(1, true, 4.0f);
    char err[256];
    bool ok = test_backup_import_apply(first, err, sizeof(err));
    TEST_CHECK(ok, "importing the first export must succeed");

    TEST_CHECK(memcmp(&s_writes[1].coupling_tau_s[0], &tau, sizeof(float)) == 0,
              "coupling tau is bit-exact after import (123.456789, not 123.5)");
    TEST_CHECK(memcmp(&s_writes[1].coupling_dead_time_s[0], &dead, sizeof(float)) == 0,
              "coupling dead_time is bit-exact after import");
    TEST_CHECK(memcmp(&s_writes[1].model_fit_temp_c, &fit_t, sizeof(float)) == 0, "model_fit_temp_c bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].model_fit_ambient_c, &fit_a, sizeof(float)) == 0, "model_fit_ambient_c bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].coil_power_w, &coil, sizeof(float)) == 0, "coil_power_w bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].autotune_baseline_k_dc, &base, sizeof(float)) == 0,
              "autotune_baseline_k_dc bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].k_dc, &m_k, sizeof(float)) == 0, "model_k_dc bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].tau_s, &m_tau, sizeof(float)) == 0, "model_tau_s bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].dead_time_s, &m_dead, sizeof(float)) == 0, "model_dead_time_s bit-exact");
    TEST_CHECK(memcmp(&s_writes[1].max_ramp_c_per_hr, &ramp, sizeof(float)) == 0, "max_ramp_c_per_hr bit-exact");
    TEST_CHECK(s_writes[1].set_tuning_quality_called && s_writes[1].tuning_quality.valid,
              "import wrote a valid tuning record over the poisoned one");
    const zone_tuning_quality_t tq_after = s_writes[1].tuning_quality;
    TEST_CHECK(memcmp(&tq_after.baseline_c, &tq.baseline_c, sizeof(float)) == 0, "tuning_baseline_c bit-exact");
    TEST_CHECK(memcmp(&tq_after.step_ambient_c, &tq.step_ambient_c, sizeof(float)) == 0,
              "tuning_step_ambient_c bit-exact");
    TEST_CHECK(memcmp(&tq_after.raw_rise_c, &tq.raw_rise_c, sizeof(float)) == 0, "tuning_raw_rise_c bit-exact");
    TEST_CHECK(memcmp(&tq_after.rise_inf_c, &tq.rise_inf_c, sizeof(float)) == 0, "tuning_rise_inf_c bit-exact");

    /* The model/max_ramp export getters are fixed stub hooks, not backed by
     * the *_no_save setters import calls; their import was proven bit-exact
     * above, so point the hooks at that same state before re-exporting. */
    test_stub_zones_set_model(1, s_writes[1].k_dc, s_writes[1].tau_s, s_writes[1].dead_time_s);
    test_stub_zones_set_max_ramp(1, true, s_writes[1].max_ramp_c_per_hr);
    TEST_CHECK(run_export() == ESP_OK, "second export succeeds");
    TEST_CHECK(s_export_body != NULL && strcmp(first, s_export_body) == 0,
              "export, import, export is byte-identical");
    free(first);
}

static void test_v4_coupling_tau_dead_time_omitted_entirely_preserves_measured_values(void)
{
    TEST_SECTION("backup_import_apply -- an old-format backup that omits coupling_tau_c%u/"
                 "coupling_dead_time_c%u entirely (only coupling_c%u present) PRESERVES the "
                 "already-stored tau/dead_time for that cell instead of zeroing them -- the exact "
                 "claim the commit message makes about not silently wiping what autotune measured");
    reset_stub_state();

    /* Seed the "already measured" live values for zone 0's cell 1 directly
     * through the real setter, standing in for a prior autotune run. */
    TEST_CHECK(zones_config_set_coupling_cell(0, 1, 2.0f, 111.0f, 22.0f),
              "seed zone 0 cell 1 with a prior autotune-measured coeff/tau/dead_time");
    g_total_write_calls = 0;

    /* Old-format body: coupling_c1 present (a manual coefficient tweak), but
     * NEITHER coupling_tau_c1 NOR coupling_dead_time_c1 -- exactly what any
     * backup exported before ZONES_CFG_VERSION 12 looks like. */
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"coupling_c1\":9.0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "an old-format entry with only coupling_c%u must still import");
    TEST_CHECK(s_writes[0].set_coupling_cell_called[1],
              "cell 1 was still committed -- coupling_c1 alone is enough to trigger the merge");
    TEST_CHECK_NEAR(s_writes[0].coupling_coeff[1], 9.0, 1e-6, "the supplied coeff was updated");
    TEST_CHECK_NEAR(s_writes[0].coupling_tau_s[1], 111.0, 1e-6,
                    "tau_s was PRESERVED at the previously-measured 111.0, not zeroed");
    TEST_CHECK_NEAR(s_writes[0].coupling_dead_time_s[1], 22.0, 1e-6,
                    "dead_time_s was PRESERVED at the previously-measured 22.0, not zeroed");
}

static void test_v4_coupling_tau_dead_time_partial_per_cell_presence(void)
{
    TEST_SECTION("backup_import_apply -- with two cells in one zone entry, the cell whose keys "
                 "are present updates and the cell whose keys are absent preserves its stored "
                 "value -- per-cell presence, not per-zone");
    reset_stub_state();

    /* Seed prior "measured" values in BOTH cells zone 2 can neighbor. */
    TEST_CHECK(zones_config_set_coupling_cell(2, 0, 1.0f, 60.0f, 5.0f), "seed zone 2 cell 0");
    TEST_CHECK(zones_config_set_coupling_cell(2, 1, 3.0f, 70.0f, 6.0f), "seed zone 2 cell 1");
    g_total_write_calls = 0;
    /* Clear the "was committed" latches the seeding above itself set, so the
     * assertions below observe only what THIS import does. */
    memset(s_writes[2].set_coupling_cell_called, 0, sizeof(s_writes[2].set_coupling_cell_called));

    /* Cell 0 gets a full new triple in this import; cell 1 is entirely
     * absent from the body. */
    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":2,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,"
        "\"coupling_c0\":8.5,\"coupling_tau_c0\":200.0,\"coupling_dead_time_c0\":40.0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "a partial-cell entry must import");
    TEST_CHECK(s_writes[2].set_coupling_cell_called[0], "cell 0 (keys present) was committed");
    TEST_CHECK_NEAR(s_writes[2].coupling_coeff[0], 8.5, 1e-6, "cell 0's coeff updated");
    TEST_CHECK_NEAR(s_writes[2].coupling_tau_s[0], 200.0, 1e-6, "cell 0's tau_s updated");
    TEST_CHECK_NEAR(s_writes[2].coupling_dead_time_s[0], 40.0, 1e-6, "cell 0's dead_time_s updated");
    TEST_CHECK(!s_writes[2].set_coupling_cell_called[1],
              "cell 1 (no keys at all present in this entry) was NOT touched -- absent cells "
              "preserve by never being committed again");
}

// ---------------------------------------------------------------------------
// 2026-09-16 backup-round-trip-gap closure. Owner's own words: "shouldn't ct
// normals be part of a config backup? I dont want to have to recalibrate my
// kiln after a restore." Before this pass, backup_export.c never read
// zones_config_get_normal_current() (or relay_type/coil_power_w/
// adaptive_tune_enabled/tuning_quality/etc.) at all -- a restore silently
// dropped the CT calibration and every other field below, landing back on
// firmware defaults. Proves the CLOSED fields round-trip end to end, the
// same "export -> feed into import against a poisoned starting state ->
// assert" shape as test_export_round_trips_through_import_to_identical_
// config() above, but isolated to the fields this pass added so a parent
// (pre-fix) build fails this test with an honest value mismatch rather than
// a crash: on parent code, zones_config_get_normal_current()/
// zones_config_get_relay_type()/etc. are never called by export, so none of
// these keys appear in the exported JSON, so import's has_* flags never
// fire, so every assertion below (checking the POISONED value was
// overwritten) fails on a real, wrong number -- not a build or link error.
// ---------------------------------------------------------------------------
static void test_ct_normals_and_new_fields_round_trip_through_export_import(void)
{
    TEST_SECTION("backup_export_get_handler -> backup_import_apply -- CT normal_current_a "
                 "(the owner's own named example) and the other 2026-09-16 closed fields "
                 "(relay_type, coil_power_w, adaptive_tune_enabled, tuning_quality) all "
                 "round-trip through a real export/import cycle");
    reset_stub_state();

    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f); /* zone 1 must answer pid_kp for export to visit it at all */
    TEST_CHECK(zone_normals_set(1, 12.345f), "seed zone 1's measured CT normal current");
    TEST_CHECK(zones_config_set_relay_type(1, 2), "seed zone 1 relay_type (2 = mercury)");
    TEST_CHECK(zones_config_set_coil_power_w(1, 2750.5f), "seed zone 1 coil_power_w");
    TEST_CHECK(zones_config_set_adaptive_tune_enabled(1, true), "seed zone 1 adaptive_tune_enabled");

    zone_tuning_quality_t tq;
    memset(&tq, 0, sizeof(tq));
    tq.valid = true;
    tq.method = 1;
    tq.rule = 2;
    tq.settled = true;
    tq.extrapolation_converged = false;
    tq.tau_consistent = true;
    tq.baseline_c = 24.5f;
    tq.step_ambient_c = 23.1f;
    tq.raw_rise_c = 88.0f;
    tq.rise_inf_c = 95.5f;
    TEST_CHECK(zones_config_set_tuning_quality(1, &tq), "seed zone 1 tuning_quality");

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "export must succeed");
    TEST_CHECK(s_export_body != NULL && s_export_len > 0, "export must have produced a body");
    TEST_CHECK(strstr(s_export_body, "\"normal_current_a\":12.3450") != NULL,
              "the measured CT normal current is actually emitted by export");
    TEST_CHECK(strstr(s_export_body, "\"relay_type\":2") != NULL, "relay_type is emitted");
    TEST_CHECK(strstr(s_export_body, "\"coil_power_w\":2750.5,") != NULL, "coil_power_w is emitted");
    TEST_CHECK(strstr(s_export_body, "\"adaptive_tune_enabled\":1") != NULL, "adaptive_tune_enabled is emitted");
    TEST_CHECK(strstr(s_export_body, "\"tuning_valid\":1") != NULL, "tuning_quality block is emitted");

    /* Reset to a DIFFERENT (poisoned) state, distinct from every seeded value
     * above, so a re-import that silently no-ops (the parent-code failure
     * mode) leaves these fields readably WRONG rather than coincidentally
     * matching. */
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    zones_config_set_relay_type(1, 0);
    zones_config_set_coil_power_w(1, 0.0f);
    /* reset_stub_state() clears s_writes[] but not the live getter's storage (it
     * lives in test_profile_feasibility.c), so poison it too: the live tuning
     * record must read invalid, else import (rightly) skips an identical record. */
    {
        zone_tuning_quality_t none;
        memset(&none, 0, sizeof(none));
        test_stub_zones_set_full_tuning_quality(1, &none);
    }
    /* normal_current_a/adaptive_tune_enabled/tuning_quality: reset_stub_state()
     * already left these at "not measured"/false/"not called" -- the poison
     * for these three IS the untouched default, since that is exactly the
     * firmware-default state the owner's complaint says a restore must not
     * silently fall back to. */
    g_total_write_calls = 0;

    char import_err[256];
    bool ok = test_backup_import_apply(s_export_body, import_err, sizeof(import_err));
    if (!ok) printf("    round-trip refusal: %s\n", import_err);
    TEST_CHECK(ok, "re-importing exactly what was just exported must succeed");

    TEST_CHECK(s_writes[1].set_normal_current_called,
              "CT normal current was actually restored by import (owner's own named example)");
    TEST_CHECK_NEAR(s_writes[1].normal_current_a, 12.345, 1e-3,
                    "the restored CT normal current matches the pre-backup measured value exactly -- "
                    "no recalibration required after a restore");
    TEST_CHECK(s_writes[1].set_relay_type_called && s_writes[1].relay_type == 2,
              "relay_type was restored, not left at the poisoned 0 (SSR)");
    TEST_CHECK(s_writes[1].set_coil_power_w_called, "coil_power_w setter ran");
    TEST_CHECK_NEAR(s_writes[1].coil_power_w, 2750.5, 1e-2, "coil_power_w restored exactly");
    TEST_CHECK(s_writes[1].set_adaptive_tune_enabled_called && s_writes[1].adaptive_tune_enabled,
              "adaptive_tune_enabled was restored true, not left at the poisoned/default false");
    TEST_CHECK(s_writes[1].set_tuning_quality_called && s_writes[1].tuning_quality.valid,
              "tuning_quality was restored, not left unset");
    TEST_CHECK_NEAR(s_writes[1].tuning_quality.baseline_c, 24.5, 1e-3, "tuning_quality.baseline_c restored exactly");
    TEST_CHECK_NEAR(s_writes[1].tuning_quality.rise_inf_c, 95.5, 1e-3, "tuning_quality.rise_inf_c restored exactly");
    TEST_CHECK(s_writes[1].tuning_quality.method == 1 && s_writes[1].tuning_quality.rule == 2,
              "tuning_quality.method/rule restored exactly");
}

// ---------------------------------------------------------------------------
// 2026-10-04 bench finding: zones_config_set_tuning_quality_no_save() always
// bumps the zone's tuning_seq, which is part of the kiln package canonical
// bytes / pkg_hash but never exported/imported. Import used to re-commit the
// record unconditionally, so restoring an UNCHANGED backup changed the active
// kiln_config's pkg_hash and a later re-import made a duplicate slot instead
// of the Case 1 no-op. The stub setter above models the unconditional bump
// (s_writes[].tuning_seq); the seq standing still is the observable proxy for
// the pkg_hash standing still.
// ---------------------------------------------------------------------------
static void test_import_of_identical_tuning_quality_does_not_bump_seq(void)
{
    TEST_SECTION("backup_import_apply -- an identical tuning_quality record is not re-committed "
                 "(tuning_seq/pkg_hash stable); a differing one still commits and bumps");
    reset_stub_state();

    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    zone_tuning_quality_t tq;
    memset(&tq, 0, sizeof(tq));
    tq.valid = true;
    tq.method = 1;
    tq.rule = 2;
    tq.settled = true;
    tq.tau_consistent = true;
    tq.baseline_c = 24.53719f; /* a real autotune-style value: NOT representable in the export's 3 decimals */
    tq.step_ambient_c = 23.1f;
    tq.raw_rise_c = 88.0f;
    tq.rise_inf_c = 95.5f;
    TEST_CHECK(zones_config_set_tuning_quality(1, &tq), "seed zone 1 tuning_quality");
    TEST_CHECK(s_writes[1].tuning_seq == 1, "seeding bumps the seq once");

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    TEST_CHECK(strstr(s_export_body, "\"tuning_valid\":1") != NULL, "tuning_quality block is emitted");

    char import_err[256];
    TEST_CHECK(test_backup_import_apply(s_export_body, import_err, sizeof(import_err)),
              "importing the unchanged export must succeed");
    TEST_CHECK(s_writes[1].tuning_seq == 1,
              "identical record: tuning_seq unchanged (pkg_hash would be unchanged)");
    TEST_CHECK(s_writes[1].tuning_quality.baseline_c == 24.53719f,
              "identical record: live baseline_c not rounded to the export precision");

    /* Again, to prove it is stable across repeated restores, not just one. */
    TEST_CHECK(test_backup_import_apply(s_export_body, import_err, sizeof(import_err)),
              "second import of the unchanged export must succeed");
    TEST_CHECK(s_writes[1].tuning_seq == 1, "identical record: tuning_seq still unchanged after a second import");

    /* Differing live record: import must still commit the file's values. */
    zone_tuning_quality_t other = tq;
    other.baseline_c = 30.0f;
    TEST_CHECK(zones_config_set_tuning_quality(1, &other), "diverge the live record from the file");
    TEST_CHECK(s_writes[1].tuning_seq == 2, "diverging write bumped the seq");
    TEST_CHECK(test_backup_import_apply(s_export_body, import_err, sizeof(import_err)),
              "importing over a differing live record must succeed");
    TEST_CHECK(s_writes[1].tuning_seq == 3, "differing record: import commits and bumps the seq");
    TEST_CHECK_NEAR(s_writes[1].tuning_quality.baseline_c, 24.537, 1e-3,
                    "differing record: the file's value was restored");
}

static void test_import_onto_empty_zones_config_refused_before_any_write(void)
{
    TEST_SECTION("backup_import_apply -- a board with zero configured zones refuses zone entries in pass 1: "
                 "400-class (no partial write), nothing committed, clear message");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    if (!s_export_body) {
        return;
    }
    test_stub_zones_set_thermo_count(0);
    /* Emulate a pre-v7 backup: no topology keys, version 6. */
    char *tk = strstr(s_export_body, "\"thermo_count\"");
    char *rk = strstr(s_export_body, "\"relay_count\"");
    char *vk = strstr(s_export_body, "\"version\":7");
    TEST_CHECK(tk != NULL && rk != NULL && vk != NULL, "export carries topology and v7");
    if (tk) { tk[1] = 'x'; }
    if (rk) { rk[1] = 'x'; }
    if (vk) { vk[10] = '6'; }
    char import_err[256] = "";
    bool partial = true;
    float kp_before = s_writes[1].kp;
    bool ok = backup_import_apply(s_export_body, KILN_CFG_RESTORE_MERGE, false, -1, true, &s_test_backup_plan,
                                  &partial, import_err, sizeof(import_err));
    TEST_CHECK(!ok, "import onto an empty zones config is refused");
    TEST_CHECK(!partial, "the refusal is not a partial write (no 500)");
    TEST_CHECK(strstr(import_err, "not a configured zone") != NULL, "the error names the missing zone configuration");
    TEST_CHECK(s_writes[1].kp == kp_before, "no zone setter ran");
    reset_stub_state();
}

static void test_import_pass1b_parse_failure_is_not_a_partial_write(void)
{
    TEST_SECTION("backup_import_apply -- DEV_REVIEW_13 F8: a pass-1b zone parse refusal happens before any commit "
                 "(400-class, nothing written, not a partial write)");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    if (!s_export_body) {
        return;
    }
    char *k = strstr(s_export_body, "\"pid_kp\":");
    TEST_CHECK(k != NULL, "export carries pid_kp");
    if (!k) {
        return;
    }
    k[5] = 'q'; /* "pid_kq": the required gain is now missing -> pass-1b refusal */
    char import_err[256] = "";
    bool partial = true;
    int writes_before = g_total_write_calls;
    bool ok = backup_import_apply(s_export_body, KILN_CFG_RESTORE_MERGE, false, -1, true, &s_test_backup_plan,
                                  &partial, import_err, sizeof(import_err));
    TEST_CHECK(!ok, "missing pid_kp is refused");
    TEST_CHECK(!partial, "the refusal is not a partial write (no 500)");
    TEST_CHECK(g_total_write_calls == writes_before, "nothing was written before the refusal");
    reset_stub_state();
}

static void test_backup_topology_only_restore_is_saved(void)
{
    TEST_SECTION("backup topology -- review 14 LOW-2: a v7 restore carrying ONLY thermo_count/relay_count "
                 "(no zones, no timing profiles) still reaches zones_config_save_now()");
    char body[160];
    char e[256] = "";
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    snprintf(body, sizeof(body), "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4}",
             BACKUP_FORMAT_VERSION);
    g_topology_set_calls = 0;
    g_settings_source_save_calls = 0;
    bool ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok, "topology-only import onto an empty board succeeds");
    TEST_CHECK(g_topology_set_calls == 1, "topology applied once");
    TEST_CHECK(g_settings_source_save_calls == 1, "the topology reached flash: exactly one batched save");
    reset_stub_state();
    /* Control: no topology to apply (configured board, matching counts) and nothing else -> no save. */
    snprintf(body, sizeof(body), "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4}",
             BACKUP_FORMAT_VERSION);
    g_settings_source_save_calls = 0;
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok && g_settings_source_save_calls == 0, "matching topology and nothing else pays for no save");
    reset_stub_state();
}

static void test_backup_factory_omitted_zone_commits_custom(void)
{
    TEST_SECTION("backup MED-1 -- factory board (raw 0 slots), count 2 with one zone omitted: the omitted slot "
                 "commits Custom, no self-loop / fake cycle");
    char body[400];
    char e[256] = "";
    for (int variant = 0; variant < 2; variant++) {
        reset_stub_state();
        test_stub_zones_set_thermo_count(0);
        s_relay_count = 0;
        for (uint8_t i = 0; i < STUB_ZONE_COUNT; i++) {
            for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
                s_writes[i].settings_source[g] = 0; /* factory zeroed */
            }
        }
        if (variant == 0) { /* (a) zone 0 omitted, zone 1 -> 0 */
            snprintf(body, sizeof(body),
                     "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4,"
                     "\"zones\":[{\"index\":1,\"pid_kp\":7,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":0}]}",
                     BACKUP_FORMAT_VERSION);
        } else { /* (b) zone 0 -> 1, zone 1 omitted */
            snprintf(body, sizeof(body),
                     "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4,"
                     "\"zones\":[{\"index\":0,\"pid_kp\":7,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1}]}",
                     BACKUP_FORMAT_VERSION);
        }
        bool ok = test_backup_import_apply(body, e, sizeof(e));
        TEST_CHECK(ok, variant == 0 ? "(a) accepted" : "(b) accepted");
        uint8_t omitted = variant == 0 ? 0 : 1;
        uint8_t present = variant == 0 ? 1 : 0;
        bool omitted_custom = true;
        for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
            if (s_writes[omitted].settings_source[g] != ZONE_SETTINGS_SOURCE_CUSTOM) omitted_custom = false;
        }
        TEST_CHECK(omitted_custom, variant == 0 ? "(a) omitted zone 0 committed Custom (no self-loop)"
                                                : "(b) omitted zone 1 committed Custom (no 0->1->0)");
        TEST_CHECK(s_writes[present].settings_source[0] == omitted, "the file's own link landed");
    }
    reset_stub_state();
}

static void test_backup_ramp_precheck_uses_post_import_ceiling(void)
{
    TEST_SECTION("backup MED-1 -- the profile ramp pre-check judges the backup's own zone max_ramp, then the "
                 "target slot, then live config");
    char body[512];
    char e[256] = "";
    bool ok;
    const char *prof = "\"profiles\":[{\"id\":0,\"name\":\"P1\",\"zone_mask\":1,"
                       "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":%d,\"dwell_min\":30}]}]";
    char pj[200];

    /* 1: backup RAISES zone 0's ceiling above live (100) and its profile needs 150 -> accepted. */
    reset_stub_state();
    test_stub_zones_set_max_ramp(0, true, 100.0f);
    snprintf(pj, sizeof(pj), prof, 150);
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4,%s,\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,"
             "\"pid_kd\":0,\"max_ramp_c_per_hr\":200}]}",
             BACKUP_FORMAT_VERSION, pj);
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok, "backup raising max_ramp above live accepts a profile needing the higher rate");

    /* 2: backup LOWERS the ceiling below its own profile while live is high -> clean refusal, no write. */
    reset_stub_state();
    test_stub_zones_set_max_ramp(0, true, 1000.0f);
    snprintf(pj, sizeof(pj), prof, 50);
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4,%s,\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,"
             "\"pid_kd\":0,\"max_ramp_c_per_hr\":40}]}",
             BACKUP_FORMAT_VERSION, pj);
    g_total_write_calls = 0;
    g_profile_save_calls = 0;
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok, "BACKUP-GAPS F1: a restore never refuses the whole file for one profile that is too fast for the ramp limit");
    TEST_CHECK(g_profile_save_calls == 1 && g_last_saved_profile.segments[0].ramp_c_per_hr == 50.0f,
               "the profile was kept as it is");
    TEST_CHECK(plan_has_line(&s_test_backup_plan,
                             "Profile 'P1' is saved, but it is faster than this kiln's maximum ramp. It cannot be started until you change the profile's ramp or the kiln's maximum ramp."),
               "and the answer names it in plain words");

    /* 3: unconfigured board (live getter answers false), topology + zone ceiling + ramped profile -> accepted. */
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    test_stub_zones_set_max_ramp(0, false, 0.0f);
    snprintf(pj, sizeof(pj), prof, 50);
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4,%s,\"zones\":["
             "{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_ramp_c_per_hr\":100}]}",
             BACKUP_FORMAT_VERSION, pj);
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok, "v7 one-file restore onto an unconfigured board with a ramped profile succeeds");

    /* 4: unconfigured board, backup silent on max_ramp: the target slot's stored ceiling decides. */
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    test_stub_zones_set_max_ramp(0, false, 0.0f);
    s_slot_max_ramp[0] = 80.0f;
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4,%s}",
             BACKUP_FORMAT_VERSION, pj);
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok, "slot ceiling 80 accepts a 50 C/hr profile when topology is applied");
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    test_stub_zones_set_max_ramp(0, false, 0.0f);
    s_slot_max_ramp[0] = 30.0f;
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok && plan_has_line(&s_test_backup_plan, "Profile 'P1' is saved, but it is faster"),
               "slot ceiling 30: a 50 C/hr profile is kept with a warning");
    s_slot_max_ramp[0] = 0.0f;

    /* 5: configured board, backup silent: live ceiling decides (unchanged behavior). */
    reset_stub_state();
    test_stub_zones_set_max_ramp(0, true, 40.0f);
    snprintf(body, sizeof(body), "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4,%s}", BACKUP_FORMAT_VERSION, pj);
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok && plan_has_line(&s_test_backup_plan, "Profile 'P1' is saved, but it is faster"),
               "live ceiling 40: a 50 C/hr profile is kept with a warning when the backup is silent");
    reset_stub_state();
}

static void test_backup_topology_round_trip(void)
{
    TEST_SECTION("backup topology -- export carries thermo_count/relay_count; empty board takes them then the zones; "
                 "configured mismatch and pre-v7 backups are refused with nothing written");
    reset_stub_state();
    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    if (s_export_body) {
        TEST_CHECK(strstr(s_export_body, "\"thermo_count\":3,\"relay_count\":4") != NULL,
                   "export carries the board topology");
        TEST_CHECK(BACKUP_FORMAT_VERSION >= 7, "format version bumped for topology");
    }
    char body[320];
    char e[256] = "";
    bool partial = true;

    /* Empty board + v7 backup: topology set first, zones then land. */
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    s_relay_count = 0;
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4,\"zones\":["
             "{\"index\":1,\"pid_kp\":7,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}",
             BACKUP_FORMAT_VERSION);
    g_topology_set_calls = 0;
    g_total_write_calls = 0;
    bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, true, -1, true, &s_test_backup_plan, &partial, e,
                                  sizeof(e));
    TEST_CHECK(ok && g_topology_set_calls == 0, "dry run on an empty board validates and writes no topology");
    ok = test_backup_import_apply(body, e, sizeof(e));
    TEST_CHECK(ok, "import onto an empty board succeeds");
    TEST_CHECK(g_topology_set_calls == 1 && g_topology_set_thermo == 2 && g_topology_set_relay == 4,
               "topology applied once with the backup's values");
    TEST_CHECK(s_writes[1].kp == 7.0f, "zone entry landed after the topology");

    /* Configured board, different topology: refused, partial_write false, nothing written. */
    reset_stub_state();
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":2,\"relay_count\":4,\"zones\":["
             "{\"index\":1,\"pid_kp\":7,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}",
             BACKUP_FORMAT_VERSION);
    g_topology_set_calls = 0;
    g_total_write_calls = 0;
    partial = true;
    e[0] = '\0';
    ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, false, -1, true, &s_test_backup_plan, &partial, e,
                             sizeof(e));
    TEST_CHECK(!ok && !partial, "mismatching topology on a configured board is refused, not a partial write");
    TEST_CHECK(strstr(e, "thermo_count 2") != NULL && strstr(e, "thermo_count 3") != NULL,
               "message names both topologies");
    TEST_CHECK(g_total_write_calls == 0 && g_topology_set_calls == 0, "nothing written");

    /* Pre-v7 backup onto an empty board: the old refusal. */
    reset_stub_state();
    test_stub_zones_set_thermo_count(0);
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":6,\"zones\":["
             "{\"index\":1,\"pid_kp\":7,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}");
    g_total_write_calls = 0;
    partial = true;
    ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, false, -1, true, &s_test_backup_plan, &partial, e,
                             sizeof(e));
    TEST_CHECK(!ok && !partial && strstr(e, "not a configured zone") != NULL, "v6 backup keeps the old refusal");
    TEST_CHECK(g_total_write_calls == 0, "nothing written");
    reset_stub_state();
}

static void test_import_refuses_duplicate_zone_index(void)
{
    TEST_SECTION("backup_import_apply -- two zone tuning entries with the same index are refused in pass 1, "
                 "nothing committed");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    const char *first = strstr(s_export_body, "{\"index\":1,");
    TEST_CHECK(first != NULL, "setup: the export has a zone 1 entry");
    if (!first) {
        return;
    }
    size_t head = (size_t)(first - s_export_body);
    const char *dup = "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0},";
    size_t total = strlen(s_export_body) + strlen(dup) + 1;
    char *body = malloc(total);
    TEST_CHECK(body != NULL, "setup: allocate the doctored body");
    if (!body) {
        return;
    }
    memcpy(body, s_export_body, head);
    strcpy(body + head, dup);
    strcpy(body + head + strlen(dup), first);
    char import_err[256] = "";
    bool ok = test_backup_import_apply(body, import_err, sizeof(import_err));
    TEST_CHECK(!ok, "a duplicate zone index is refused");
    TEST_CHECK(strstr(import_err, "duplicate index") != NULL, "the error names the duplicate index");
    free(body);
}

// ---------------------------------------------------------------------------
// 2026-10-05 bench round trip (kilnctl_backup_20261005T071413Z.json ->
// import -> ...071420Z.json): the fix above was inert on hardware, zones 1 and
// 2's tuning_seq still went 13 -> 14. Cause: when the file's gains differ from
// the live ones, the commit loop's zones_config_set_pid_no_save() sets
// tuning_valid = 0 BEFORE the tuning compare, so a commit-time compare always
// saw an invalid live record. The stubs model that invalidation (only when a
// gain changes beyond zones_config_gain_changed()'s tolerance, as the real
// setter does). Two tests: an identity round trip (gains equal, set_pid never
// invalidates, record untouched) and a gains-differ case where the record
// really is invalidated mid-commit and `reinstate` must run.
// ---------------------------------------------------------------------------
static void seed_bench_tuning_records(void)
{
    static const struct { float base, amb, raw, inf; } bench[2] = {
        { 36.3667f, 37.0f, 15.5333f, 16.1982f },
        { 35.3281f, 36.1562f, 16.5719f, 16.9253f },
    };
    for (uint8_t zi = 1; zi <= 2; zi++) {
        zone_tuning_quality_t q;
        memset(&q, 0, sizeof(q));
        q.valid = true;
        q.method = 0;
        q.rule = 0;
        q.settled = true;
        q.extrapolation_converged = true;
        q.tau_consistent = true;
        q.baseline_c = bench[zi - 1].base;
        q.step_ambient_c = bench[zi - 1].amb;
        q.raw_rise_c = bench[zi - 1].raw;
        q.rise_inf_c = bench[zi - 1].inf;
        zones_config_set_pid(zi, 1.0f, 0.0f, 0.0f);
        TEST_CHECK(zones_config_set_tuning_quality(zi, &q), "seed tuning record");
    }
    zones_config_set_pid(0, 1.0f, 0.0f, 0.0f);
    for (uint8_t zi = 1; zi <= 2; zi++) {
        /* seeded after set_pid so the record is valid going into the export */
        TEST_CHECK(s_writes[zi].tuning_seq == 1, "seeded once");
    }
}

static void test_import_identity_roundtrip_keeps_tuning_seq_and_validity(void)
{
    TEST_SECTION("backup_import_apply -- identity round trip with the bench's real tuning blocks "
                 "(zones 1 and 2): gains equal so set_pid never invalidates; tuning_seq unchanged, "
                 "record still valid");
    reset_stub_state();
    seed_bench_tuning_records();

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    char import_err[256];
    TEST_CHECK(test_backup_import_apply(s_export_body, import_err, sizeof(import_err)),
              "importing the unchanged export must succeed");
    for (uint8_t zi = 1; zi <= 2; zi++) {
        zone_tuning_quality_t after;
        TEST_CHECK(zones_config_get_tuning_quality(zi, &after) && after.valid,
                  "tuning record is still valid after an identity restore");
        TEST_CHECK(s_writes[zi].tuning_seq == 1, "tuning_seq did not move on an identity restore");
    }
}

static void test_import_gains_differ_invalidates_then_reinstates_matching_record(void)
{
    TEST_SECTION("backup_import_apply -- file gains differ from live gains but the tuning record is "
                 "identical: set_pid invalidates mid-commit and reinstate restores it, tuning_seq unchanged");
    reset_stub_state();
    seed_bench_tuning_records();

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK && s_export_body != NULL, "export must succeed");
    char *body = s_export_body ? strdup(s_export_body) : NULL;
    TEST_CHECK(body != NULL, "copy the export (file gains: zone 1/2 kp = 1.0)");
    if (!body) {
        return;
    }

    /* Move the LIVE gains away from the file's (a real edit, so set_pid
     * invalidates), then put the identical record back, valid, at the same
     * seq: live record == file record, live gains != file gains. */
    for (uint8_t zi = 1; zi <= 2; zi++) {
        zone_tuning_quality_t before;
        TEST_CHECK(zones_config_get_tuning_quality(zi, &before) && before.valid, "setup: record valid");
        const uint32_t seq_before = (uint32_t)s_writes[zi].tuning_seq;
        zones_config_set_pid(zi, 2.0f, 0.0f, 0.0f);
        zone_tuning_quality_t mid;
        TEST_CHECK(zones_config_get_tuning_quality(zi, &mid) && !mid.valid,
                  "setup: a real gain change invalidated the record");
        test_stub_zones_set_full_tuning_quality(zi, &before);
        TEST_CHECK((uint32_t)s_writes[zi].tuning_seq == seq_before, "setup: seq untouched");
    }

    char import_err[256];
    TEST_CHECK(test_backup_import_apply(body, import_err, sizeof(import_err)),
              "importing the differing-gains export must succeed");
    for (uint8_t zi = 1; zi <= 2; zi++) {
        float kp, ki, kd;
        zone_tuning_quality_t after;
        TEST_CHECK(zones_config_get_pid(zi, &kp, &ki, &kd) && kp == 1.0f, "file gains were applied");
        TEST_CHECK(zones_config_get_tuning_quality(zi, &after) && after.valid,
                  "record reinstated after set_pid's invalidation");
        TEST_CHECK(s_writes[zi].tuning_seq == 1, "tuning_seq did not move (reinstate, not re-commit)");
    }
    free(body);
}

// ---------------------------------------------------------------------------
// 2026-09-16, closing the LAST owner-relevant backup gap: the Pico's OWN
// i_normal_a[0..2] (0x031A-0x031C, S14/S15's arming baseline) was never
// covered by test_ct_normals_and_new_fields_round_trip_through_export_import()
// above -- that test closed the ESP-side normal_current_a, not the safety
// processor's separate copy. Four tests below, same "prove the CLOSED gap,
// a parent build fails on an honest value/behavior mismatch" shape:
//   1) export omits the key entirely when the Pico value is unset (the real
//      bench's actual state today -- ct_cal reports has_value:false on all 3
//      channels), matching the "skip unmeasured, never emit a false 0.0"
//      convention normal_current_a/model_k_dc already follow.
//   2) a set value round-trips end to end THROUGH THE REAL WRITE PATH: export
//      emits it, import builds the correct (param_id, value_text) pair and
//      calls safety_cfg_write_apply_pairs() -- the same stage/COMMIT_CONFIG/
//      forced-read-back-confirm machinery every other Pico config write uses.
//   3) a refused/unconfirmed write (stub reports false, as the real function
//      does on an ARMED refusal or a read-back mismatch) aborts the WHOLE
//      import loudly -- backup_import_apply() returns false, the reason
//      reaches the caller, and NO zone tuning from the same body is
//      committed either, since the safety write happens before the per-zone
//      commit loop.
//   4) a backup with no safety_i_normal_a key at all (old backup, or a
//      source board where this channel was never measured) causes ZERO
//      UART traffic -- safety_cfg_write_apply_pairs() must not even be
//      called -- so the target board's own existing arming baseline is left
//      untouched ("never de-arm on omission").
// ---------------------------------------------------------------------------
static void test_safety_i_normal_a_export_omitted_when_unset(void)
{
    TEST_SECTION("backup_export_get_handler -- safety_i_normal_a is OMITTED when the Pico's "
                 "i_normal_a is unset (the real bench's actual state today)");
    reset_stub_state();
    zones_config_set_pid(0, 1.0f, 0.0f, 0.0f);
    /* s_pico_i_normal_a_known[0] stays false from reset_stub_state() -- unset. */

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "export must succeed");
    TEST_CHECK(s_export_body != NULL && strstr(s_export_body, "safety_i_normal_a") == NULL,
              "the key is never emitted for an unmeasured channel");
}

static void test_safety_i_normal_a_round_trips_through_export_import(void)
{
    TEST_SECTION("backup_export_get_handler -> backup_import_apply -- the Pico's OWN "
                 "i_normal_a[zi] (S14/S15's arming baseline, 0x031A-0x031C) round-trips through "
                 "a real export/import cycle, via the real safety_cfg_write_apply_pairs() staging");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f); /* zone 1 must answer pid_kp for export to visit it */
    s_pico_i_normal_a_known[1] = true;
    s_pico_i_normal_a[1] = 7.6543f;

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "export must succeed");
    TEST_CHECK(strstr(s_export_body, "\"safety_i_normal_a\":7.6543") != NULL,
              "the Pico's measured i_normal_a is actually emitted by export");

    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    g_total_write_calls = 0;

    char import_err[256];
    bool ok = test_backup_import_apply(s_export_body, import_err, sizeof(import_err));
    if (!ok) printf("    round-trip refusal: %s\n", import_err);
    TEST_CHECK(ok, "re-importing exactly what was just exported must succeed");
    TEST_CHECK(g_stub_safety_cfg_write_n_pairs == 1,
              "safety_cfg_write_apply_pairs() was called with exactly one pair");
    if (g_stub_safety_cfg_write_n_pairs == 1) {
        TEST_CHECK(g_stub_safety_cfg_write_pairs[0].param_id == (uint16_t)0x031Bu,
                  "the pair targets i_normal_a[1] (0x031A + zone index 1 = 0x031B), never abs_max_temp_c");
        float parsed = strtof(g_stub_safety_cfg_write_pairs[0].value_text, NULL);
        TEST_CHECK_NEAR(parsed, 7.6543, 1e-3, "the pair's value_text encodes the exact restored value");
    }
    TEST_CHECK(g_stub_safety_cfg_write_commit_arg, "the write commits (persists to flash), not a volatile-only install");
}

static void test_safety_i_normal_a_write_failure_aborts_whole_import(void)
{
    TEST_SECTION("backup_import_apply -- safety_cfg_write_apply_pairs() refusing/failing to confirm "
                 "the i_normal_a write aborts the WHOLE import loudly -- no partial apply, and the "
                 "same body's ordinary zone tuning is NOT committed either");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    g_total_write_calls = 0;
    g_stub_safety_cfg_write_result = false;
    strncpy(g_stub_safety_cfg_write_reason, "refused: relay ARMED", sizeof(g_stub_safety_cfg_write_reason) - 1);

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":9.0,\"pid_ki\":0,\"pid_kd\":0,\"safety_i_normal_a\":3.0}]}";
    char err[256];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(!ok, "the import must fail loudly, not complete quietly, when the Pico write is unconfirmed");
    TEST_CHECK(strstr(err, "relay ARMED") != NULL || strstr(err, "refused") != NULL || strstr(err, "unconfirmed") != NULL,
              "the refusal reason reaches the caller, not a generic message");
    TEST_CHECK(g_total_write_calls == 0,
              "NOTHING was committed -- the same body's zone 1 pid_kp=9.0 must not have landed either, "
              "since the safety write happens before the per-zone commit loop");
}

/* RS-01: the real job path. http_async_job_try_start() takes SAFETY_CFG_WRITER_ASYNC_JOB before the job runs, and
 * the job's own Pico writes used to try_claim(HTTP_SYNC) against that single-owner guard and fail every restore
 * ("another commissioning operation is running"). The RX-02 test below once modelled the job's own claim as a
 * foreign holder and called backup_import_apply() directly, so it asserted the broken behaviour. */
static void test_rs01_job_under_async_job_claim_writes_pico_and_other_writers_still_refused(void)
{
    TEST_SECTION("RS-01: backup_import_job under the ASYNC_JOB claim performs its Pico writes; a different "
                 "writer holding the guard still refuses");
    static const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":1,\"pid_kp\":9.0,\"pid_ki\":0,\"pid_kd\":0,\"safety_i_normal_a\":3.0}]}";
    reset_stub_state();
    reset_backup_import_post_stubs();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    g_stub_pairs_owner = g_stub_lower_owner = SAFETY_CFG_WRITER_NONE;
    g_apply_lower_calls = 0;
    s_post_last_status[0] = '\0';
    TEST_CHECK(safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_ASYNC_JOB), "setup: the async job claim, as try_start takes it");
    run_backup_import_job_with_body(body);
    TEST_CHECK(g_stub_safety_cfg_write_n_pairs > 0, "RS-01: the job staged its safety_i_normal_a pairs");
    TEST_CHECK(strncmp(s_post_last_status, "500", 3) != 0 && strncmp(s_post_last_status, "400", 3) != 0,
               "RS-01: the restore does not fail with a 4xx/5xx");
    TEST_CHECK(g_stub_pairs_owner == SAFETY_CFG_WRITER_ASYNC_JOB, "RS-01: the pair write ran under the job's own claim");
    TEST_CHECK(g_apply_lower_calls > 0 && g_stub_lower_owner == SAFETY_CFG_WRITER_ASYNC_JOB,
               "RS-01: the ceiling lower ran under the job's own claim");
    TEST_CHECK(safety_cfg_writer_owner() == SAFETY_CFG_WRITER_ASYNC_JOB,
               "RS-01: the job did not release the claim it does not own (run_job releases it)");
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_ASYNC_JOB);

    const safety_cfg_writer_t others[] = { SAFETY_CFG_WRITER_SWEEP, SAFETY_CFG_WRITER_SWAP,
                                           SAFETY_CFG_WRITER_RECONCILE, SAFETY_CFG_WRITER_HTTP_SYNC };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        reset_stub_state();
        zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
        TEST_CHECK(safety_cfg_writer_try_claim(others[i]), "setup: a different writer holds the guard");
        char err[256];
        bool ok = test_backup_import_apply(body, err, sizeof(err));
        TEST_CHECK(!ok, "RS-01: a different writer holding the guard still refuses the restore");
        TEST_CHECK(g_stub_safety_cfg_write_n_pairs == -1, "RS-01: no pairs staged under a foreign holder");
        TEST_CHECK(safety_cfg_writer_owner() == others[i], "RS-01: the foreign holder's claim is untouched");
        (void)safety_cfg_writer_release(others[i]);
    }
}

static void test_safety_i_normal_a_import_refuses_while_writer_guard_held(void)
{
    TEST_SECTION("RX-02: backup import claims the Pico writer guard around its i_normal_a stage+commit; "
                 "a held guard refuses the import with no Pico traffic");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    s_pico_i_normal_a_known[1] = true;
    s_pico_i_normal_a[1] = 7.6543f;
    TEST_CHECK(run_export() == ESP_OK, "export must succeed");
    reset_stub_state();
    zones_config_set_pid(1, 1.0f, 0.0f, 0.0f);
    TEST_CHECK(safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_SWEEP), "another writer holds the guard");
    char err[256];
    bool ok = test_backup_import_apply(s_export_body, err, sizeof(err));
    TEST_CHECK(!ok, "RX-02: import refused while a bench_preset-style writer holds the guard");
    TEST_CHECK(g_stub_safety_cfg_write_n_pairs == -1, "RX-02: no pairs staged");
    TEST_CHECK(safety_cfg_writer_owner() == SAFETY_CFG_WRITER_SWEEP, "RX-02: the holder claim is untouched");
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_SWEEP);
    ok = test_backup_import_apply(s_export_body, err, sizeof(err));
    TEST_CHECK(ok, "RX-02: import succeeds once the guard is free");
    TEST_CHECK(safety_cfg_writer_owner() == SAFETY_CFG_WRITER_NONE, "RX-02: import released the guard");
}

static void test_safety_i_normal_a_absent_key_never_calls_write(void)
{
    TEST_SECTION("backup_import_apply -- a backup with NO safety_i_normal_a key at all makes ZERO calls "
                 "to safety_cfg_write_apply_pairs() -- never de-arm on omission");
    reset_stub_state();
    zones_config_set_pid(0, 1.0f, 0.0f, 0.0f);
    g_total_write_calls = 0;

    const char *body =
        "{\"kind\":\"kilnctl_backup\",\"version\":4,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":2.0,\"pid_ki\":0,\"pid_kd\":0}]}";
    char err[160];
    bool ok = test_backup_import_apply(body, err, sizeof(err));

    TEST_CHECK(ok, "an ordinary backup with no safety_i_normal_a key still imports");
    TEST_CHECK(g_stub_safety_cfg_write_n_pairs == -1,
              "safety_cfg_write_apply_pairs() was never called -- no UART traffic to the Pico at all");
}

// ---------------------------------------------------------------------------
// docs/WEB_AUTH_PLAN.md item 12b ("Credentials versus the config package, OTA
// and factory reset"): credentials live in their own NVS namespace
// (`kiln_auth`, on the default `nvs` partition -- item 2) and no config
// operation reads or writes it. Exclusion from a backup/config export is one
// of the concrete case-by-case outcomes item 12b lists ("Config backup /
// export ... not in the file"), and its own acceptance criterion asks for a
// host test asserting "an export's JSON contains none of the three
// credential key names and none of a set password's bytes".
//
// Item 2's credential-storage module (web_auth_store.c) landed at c3008eb8,
// so this test now does the full acceptance shape docs/WEB_AUTH_PLAN.md item
// 12b asks for: seed a REAL, synthetic credential through
// web_auth_store_set_password()/_set_pin(), export a backup, and assert the
// ACTUAL stored hash+salt bytes (hex-encoded, the only form they could appear
// in a JSON export) are absent from the export body -- not merely that the
// kiln_auth/web_auth/lcd_auth/auth_policy identifier strings are absent. Both
// checks are kept: the identifier-string check still catches a future config
// path that references the namespace/keys by name without emitting bytes
// (e.g. a stray debug log line), and the byte check catches the shape this
// test was previously blocked on -- a hypothetical export path that reads the
// raw NVS blob without knowing/using its key name. backup_export.c's
// hand-written, no-generic-NVS-enumeration section list (verified by
// inspection -- zero nvs_entry_* calls in that file) is exactly the reason
// exclusion holds; this test exercises that real writer's real output against
// a real, hashed-and-salted credential.
// ---------------------------------------------------------------------------
static const uint8_t BACKUP12B_SALT[WEB_AUTH_SALT_LEN] = {
    0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8,
    0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF0};
#define BACKUP12B_SYNTHETIC_PASSWORD "Synthetic-Backup-Secret-3"
#define BACKUP12B_SYNTHETIC_PIN "751046"

static void hex_encode(const uint8_t *bytes, size_t len, char *out, size_t out_cap)
{
    static const char hexdigits[] = "0123456789abcdef";
    TEST_CHECK(out_cap >= (len * 2u + 1u), "hex_encode: output buffer large enough");
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = hexdigits[(bytes[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hexdigits[bytes[i] & 0x0F];
    }
    out[len * 2] = '\0';
}

static void test_export_never_contains_credential_markers(void)
{
    TEST_SECTION("backup_export_get_handler -- WEB_AUTH_PLAN.md item 12b: the emitted backup JSON "
                 "never contains the kiln_auth NVS namespace name, any of the three credential record "
                 "key names (web_auth/lcd_auth/auth_policy), the literal word 'password', or the actual "
                 "stored hash/salt bytes of a real seeded credential -- credentials live outside config "
                 "storage entirely and no config operation reads or writes them");
    reset_stub_state();
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init the default nvs partition (kiln_auth's home)");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "backuptestuser",
                                            BACKUP12B_SYNTHETIC_PASSWORD, BACKUP12B_SALT, false) == HAL_OK,
              "setup: seed a synthetic administrator password");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_USER, BACKUP12B_SYNTHETIC_PIN, BACKUP12B_SALT) == HAL_OK,
              "setup: seed a synthetic user LCD PIN");

    // Pull the actual stored blobs back out via the real loader (not a
    // separately-derived hash) so this test compares against exactly what a
    // leaking export path would actually be leaking.
    web_auth_password_record_t web_blob;
    TEST_CHECK(web_auth_store_load_password(WEB_AUTH_ROLE_ADMINISTRATOR, &web_blob) == WEB_AUTH_LOAD_OK,
              "setup: real stored password blob loads back");
    web_auth_pin_record_t lcd_blob;
    TEST_CHECK(web_auth_store_load_pin(WEB_AUTH_ROLE_USER, &lcd_blob) == WEB_AUTH_LOAD_OK,
              "setup: real stored PIN blob loads back");

    char web_hash_hex[WEB_AUTH_HASH_LEN * 2 + 1];
    char web_salt_hex[WEB_AUTH_SALT_LEN * 2 + 1];
    char lcd_hash_hex[WEB_AUTH_HASH_LEN * 2 + 1];
    char lcd_salt_hex[WEB_AUTH_SALT_LEN * 2 + 1];
    hex_encode(web_blob.hash, WEB_AUTH_HASH_LEN, web_hash_hex, sizeof(web_hash_hex));
    hex_encode(web_blob.salt, WEB_AUTH_SALT_LEN, web_salt_hex, sizeof(web_salt_hex));
    hex_encode(lcd_blob.hash, WEB_AUTH_HASH_LEN, lcd_hash_hex, sizeof(lcd_hash_hex));
    hex_encode(lcd_blob.salt, WEB_AUTH_SALT_LEN, lcd_salt_hex, sizeof(lcd_salt_hex));

    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "Cone6", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0].target_c = 1000.0f;
    p.segments[0].ramp_c_per_hr = 100.0f;
    p.segments[0].dwell_min = 5;
    test_stub_profiles_set(0, &p);
    TEST_CHECK(zones_config_set_pid(0, 1.0f, 0.1f, 0.0f), "seed zone 0 pid");
    TEST_CHECK(zones_config_set_name(0, "Top"), "seed zone 0 name");

    esp_err_t err = run_export();
    TEST_CHECK(err == ESP_OK, "export must succeed");
    TEST_CHECK(s_export_body != NULL, "export produced a body");
    if (s_export_body != NULL) {
        TEST_CHECK(strstr(s_export_body, "kiln_auth") == NULL, "export never names the kiln_auth namespace");
        TEST_CHECK(strstr(s_export_body, "web_auth") == NULL, "export never names the web_auth key");
        TEST_CHECK(strstr(s_export_body, "lcd_auth") == NULL, "export never names the lcd_auth key");
        TEST_CHECK(strstr(s_export_body, "auth_policy") == NULL, "export never names the auth_policy key");
        TEST_CHECK(strstr(s_export_body, "password") == NULL, "export never contains the literal word 'password'");
        TEST_CHECK(strstr(s_export_body, web_hash_hex) == NULL,
                  "export never contains the real stored administrator password hash's bytes");
        TEST_CHECK(strstr(s_export_body, web_salt_hex) == NULL,
                  "export never contains the real stored administrator password salt's bytes");
        TEST_CHECK(strstr(s_export_body, lcd_hash_hex) == NULL,
                  "export never contains the real stored user PIN hash's bytes");
        TEST_CHECK(strstr(s_export_body, lcd_salt_hex) == NULL,
                  "export never contains the real stored user PIN salt's bytes");
    }
}

// ---------------------------------------------------------------------------
// bkfinish review, HIGH 2 / HIGH 3: MIRROR-mode kiln_configs[] delete-ack
// gate coverage, plus the active-slot-survives-mirror fix. These call
// backup_import_apply() DIRECTLY (not the test_backup_import_apply()
// wrapper above) since they need real mode/ack_delete_count control.
// kiln_cfg_store.c's state is cumulative across every test in this shared
// binary (see the comment on test_kiln_configs_absent_key_is_a_no_op()), so
// every count used below is derived from a live kiln_cfg_store_list() BEFORE
// snapshot, never a hardcoded number, and MERGE/no-op sections that don't
// need mirror deletion are left alone by tests running earlier in this file.
// ---------------------------------------------------------------------------

// kiln_cfg_store.c's KILN_CFG_MAX_COUNT (10) slots are shared, cumulative
// state across every test in this combined binary (see the comment on
// test_kiln_configs_absent_key_is_a_no_op()) -- by the time this file's own
// later tests run, earlier ones (here and in sibling test_*.c files linked
// into the same executable) can easily have already filled the store to
// capacity, leaving no room for a new test's own setup saves. Trim back to
// a small, known baseline (every non-active slot deleted -- the active one,
// if any, is left alone since delete refuses it anyway) before any test
// below that needs to CREATE new slots.
static void mirror_test_trim_to_baseline(void)
{
    kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
    uint8_t n = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    char reason[160] = {0};
    for (uint8_t i = 0; i < n; i++) {
        if (!rows[i].is_active) {
            TEST_CHECK(kiln_cfg_store_delete(rows[i].id, true, reason, sizeof(reason)),
                      "setup: trimmed a leftover non-active slot from an earlier test to make room");
        }
    }
}

// Common setup for the three ack-gate tests below: ensures at least one
// ACTIVE slot and at least one NON-active slot exist, and returns the
// current non-active count (the real MIRROR delete count against an empty
// kiln_configs[] body) via `nonactive_count_out`.
//
// Names are made unique per call (a static counter) rather than reused
// literal "Mirror Ack Marker A/B" strings: kiln_cfg_store_delete() refuses
// the ACTIVE slot unconditionally, so mirror_test_trim_to_baseline() (which
// only deletes non-active rows) cannot clean up a marker slot a PRIOR call
// left behind active -- a fixed name would then collide with that leftover
// on the next save_current() and fail setup itself, which is exactly the
// intermittent "setup: marker slot ... saved" failure this replaced.
static int s_mirror_ack_marker_seq = 0;
static void mirror_ack_test_setup(int32_t *nonactive_count_out)
{
    mirror_test_trim_to_baseline();
    char reason[160] = {0};
    int32_t id_a = -1, id_b = -1;
    int seq = ++s_mirror_ack_marker_seq;
    char name_a[KILN_CFG_NAME_MAX_LEN + 1];
    char name_b[KILN_CFG_NAME_MAX_LEN + 1];
    snprintf(name_a, sizeof(name_a), "Mirror Ack Marker A %d", seq);
    snprintf(name_b, sizeof(name_b), "Mirror Ack Marker B %d", seq);
    // save_current() makes its OWN save active, so saving A then B leaves A
    // non-active and B active -- guarantees at least one of each regardless
    // of what earlier tests left behind.
    TEST_CHECK(kiln_cfg_store_save_current(name_a, -1, &id_a, reason, sizeof(reason)),
              "setup: non-active marker slot A saved");
    TEST_CHECK(kiln_cfg_store_save_current(name_b, -1, &id_b, reason, sizeof(reason)),
              "setup: marker slot B saved (becomes active)");

    kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
    uint8_t n = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    int32_t nonactive = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (!rows[i].is_active) {
            nonactive++;
        }
    }
    *nonactive_count_out = nonactive;
}

// BENCH soakmain finding (KNOWN_ISSUES BW-07): a restore never deletes firing profiles. MERGE/MIRROR and
// X-Kiln-Config-Ack-Delete concern kiln_configs[] SLOTS only; a profile that exists on the board but not in the
// backup survives both modes, and the ack count only gates slot deletions.
static void test_restore_never_deletes_board_only_firing_profile(void)
{
    TEST_SECTION("backup_import_apply -- a firing profile present on the board but absent from the backup is "
                 "kept by MERGE and by MIRROR (with a slot-delete ack of 1): profiles are never deleted by restore");
    for (int pass = 0; pass < 2; pass++) {
        reset_stub_state();
        g_profile_delete_calls = 0;
        profile_t extra;
        memset(&extra, 0, sizeof(extra));
        strncpy(extra.name, "SOAK_P", sizeof(extra.name) - 1);
        test_stub_profiles_set(5, &extra);
        const char *body = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[]}";
        kiln_cfg_plan_t plan;
        memset(&plan, 0, sizeof(plan));
        bool partial_write = false;
        char err[160] = {0};
        bool ok = backup_import_apply(body, pass == 0 ? KILN_CFG_RESTORE_MERGE : KILN_CFG_RESTORE_MIRROR, false, 1,
                                      true, &plan, &partial_write, err, sizeof(err));
        TEST_CHECK(ok, "restore of a backup without that profile succeeds (no kiln_configs key: nothing to delete)");
        TEST_CHECK(g_profile_delete_calls == 0, "restore never calls profiles_http_delete");
        TEST_CHECK(s_profile_present[5], "the board-only profile is still present after the restore");
    }
}

static void test_mirror_delete_absent_ack_refuses_and_writes_nothing(void)
{
    TEST_SECTION("backup_import_apply -- MIRROR restore that would delete kiln config slots refuses "
                 "with NO X-Kiln-Config-Ack-Delete header (ack_delete_count -1) and writes nothing");
    reset_stub_state();
    int32_t nonactive_count = 0;
    mirror_ack_test_setup(&nonactive_count);
    TEST_CHECK(nonactive_count > 0, "test assumption: at least one non-active slot exists to be deleted");

    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);

    const char *body = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],\"kiln_configs\":[]}";
    kiln_cfg_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    bool partial_write = false;
    char err[160] = {0};
    bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, false, -1, true, &plan, &partial_write, err,
                                  sizeof(err));

    TEST_CHECK(!ok, "MIRROR with slots to delete and no ack header must refuse");
    TEST_CHECK(!partial_write, "refused before any write -- not a partial write");
    TEST_CHECK(strstr(err, "would delete") != NULL, "the refusal names that it would delete slots");

    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before, "nothing was deleted -- count unchanged by the refused restore");
}

static void test_mirror_delete_wrong_count_refuses_and_writes_nothing(void)
{
    TEST_SECTION("backup_import_apply -- MIRROR restore refuses when X-Kiln-Config-Ack-Delete does not "
                 "exactly match the real delete count, and writes nothing");
    reset_stub_state();
    int32_t nonactive_count = 0;
    mirror_ack_test_setup(&nonactive_count);
    TEST_CHECK(nonactive_count > 0, "test assumption: at least one non-active slot exists to be deleted");

    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);

    const char *body = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],\"kiln_configs\":[]}";
    kiln_cfg_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    bool partial_write = false;
    char err[160] = {0};
    bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, false, nonactive_count - 1, true, &plan,
                                  &partial_write, err, sizeof(err));

    TEST_CHECK(!ok, "MIRROR with a wrong (off-by-one) ack count must refuse");
    TEST_CHECK(!partial_write, "refused before any write -- not a partial write");

    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before, "nothing was deleted -- count unchanged by the refused restore");
}

// Also covers HIGH 2: the active marker slot (B) must survive a MIRROR
// restore even though it is unmatched by the (empty) kiln_configs[] body --
// kiln_cfg_store_delete() refuses the active slot unconditionally, so the
// plan must never have queued it, and the commit must succeed rather than
// failing partway through on that refusal.
static void test_mirror_delete_correct_count_proceeds_and_keeps_active_slot(void)
{
    TEST_SECTION("backup_import_apply -- MIRROR restore with the correct X-Kiln-Config-Ack-Delete count "
                 "proceeds, deletes every unmatched NON-active slot, and (HIGH 2) never queues the "
                 "active slot for deletion");
    reset_stub_state();
    int32_t nonactive_count = 0;
    mirror_ack_test_setup(&nonactive_count);
    TEST_CHECK(nonactive_count > 0, "test assumption: at least one non-active slot exists to be deleted");

    int32_t active_id_before = kiln_cfg_store_get_active_id();
    char active_name_before[KILN_CFG_NAME_MAX_LEN + 1] = {0};
    kiln_cfg_summary_t before[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(before, KILN_CFG_MAX_COUNT);
    for (uint8_t i = 0; i < n_before; i++) {
        if (before[i].is_active) {
            strncpy(active_name_before, before[i].name, KILN_CFG_NAME_MAX_LEN);
        }
    }

    const char *body = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],\"kiln_configs\":[]}";
    kiln_cfg_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    bool partial_write = false;
    char err[160] = {0};
    bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, false, nonactive_count, true, &plan,
                                  &partial_write, err, sizeof(err));

    TEST_CHECK(ok, "MIRROR with the exactly-correct ack count must succeed");

    bool saw_keep_active = false;
    bool saw_delete_active = false;
    for (size_t i = 0; i < plan.count; i++) {
        if (strstr(plan.lines[i], "keep active") != NULL && strstr(plan.lines[i], active_name_before) != NULL) {
            saw_keep_active = true;
        }
        // Matches the literal `delete "%s"` text kiln_cfg_plan_add() emits
        // for an actual queued deletion (backup_import.c) -- NOT the
        // "keep active ... (active slot is never deleted)" informational
        // line above, which also contains the substring "delete" (from
        // "never deleted") and would otherwise false-positive here.
        if (strstr(plan.lines[i], "delete \"") != NULL && strstr(plan.lines[i], active_name_before) != NULL) {
            saw_delete_active = true;
        }
    }
    TEST_CHECK(saw_keep_active, "the plan names the active slot as kept, not queued for deletion");
    TEST_CHECK(!saw_delete_active, "the active slot never appears in a \"delete\" plan line");

    TEST_CHECK(kiln_cfg_store_get_active_id() == active_id_before,
              "the active slot itself is untouched (still active, same id) after the mirror restore");

    kiln_cfg_summary_t after[KILN_CFG_MAX_COUNT];
    uint8_t n_after = kiln_cfg_store_list(after, KILN_CFG_MAX_COUNT);
    int32_t nonactive_after = 0;
    bool active_found_after = false;
    for (uint8_t i = 0; i < n_after; i++) {
        if (!after[i].is_active) {
            nonactive_after++;
        } else if (after[i].id == active_id_before) {
            active_found_after = true;
        }
    }
    TEST_CHECK(nonactive_after == 0, "every non-active slot was deleted by the mirror restore");
    TEST_CHECK(active_found_after, "the active slot survives, present and still marked active");
}

// HIGH 1: backup_import_kiln_configs()'s own commit pass (pass 2) can fail
// PARTWAY through its create loop -- e.g. the store fills up after an
// earlier create in the SAME pass already landed. Before this fix,
// backup_import_apply() only ever set *partial_write_out from ITS OWN two
// passes (kiln_configs[] vs. profiles/zones), never from a mid-pass failure
// inside backup_import_kiln_configs() itself, so this case replied 400
// "nothing changed" while the first create had already committed.
static void test_kiln_configs_partial_write_set_on_mid_pass_create_failure(void)
{
    TEST_SECTION("backup_import_apply -- HIGH 1: a kiln_configs[] restore that creates one slot then "
                 "fails to create a second (store full) sets partial_write, not a clean refusal");
    reset_stub_state();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    mirror_test_trim_to_baseline();

    // Build one real, validly-hashed package from a distinct live state (the
    // same toggle-byte0 technique test_kiln_configs_restore_create_leaves_
    // autosave_targeting_the_prior_active_slot() above uses), then remove
    // its source slot so the board holds no matching identity -- both
    // create-entries below reuse this SAME package text (only its embedded
    // name differs, which the create path already disambiguates via
    // kiln_cfg_unique_name()), so only ONE distinct identity is needed.
    test_stub_kiln_cfg_export_content_toggle_byte0();
    test_stub_kiln_cfg_export_content_ensure_zone();
    int32_t id_src = -1;
    char reason[160] = {0};
    int32_t active_before_src = kiln_cfg_store_get_active_id();
    TEST_CHECK(kiln_cfg_store_save_current("Temp Source For Create", -1, &id_src, reason, sizeof(reason)),
              "setup: temporary source slot saved (becomes active)");
    char *pkg_json = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN);
    TEST_CHECK(pkg_json != NULL, "test scratch alloc");
    size_t pkg_len = 0;
    TEST_CHECK(kiln_cfg_store_export_package_json(id_src, pkg_json, KILN_CFG_EXPORT_JSON_MAX_LEN, &pkg_len, reason,
                                                  sizeof(reason)),
              "setup: temporary source slot exports a real, validly-hashed package");
    // Restore active_id so the temp source slot can be deleted (delete
    // refuses the active slot), then remove it -- the board must hold NO
    // slot with this identity, or the two create-entries below would match
    // it instead of creating new slots.
    TEST_CHECK(kiln_cfg_store_set_active_id_raw(active_before_src, reason, sizeof(reason)),
              "setup: active_id restored so the temp source slot can be deleted");
    TEST_CHECK(kiln_cfg_store_delete(id_src, true, reason, sizeof(reason)), "setup: temp source slot removed");
    // Toggle byte0 back to its pre-toggle value: the filler slots below are
    // saved via kiln_cfg_store_save_current(), which captures whatever the
    // stub's "live" export content is AT THAT MOMENT -- if it were left at
    // the toggled value used for pkg_json above, every filler would share
    // pkg_json's exact identity (schema+hash), which would make the two
    // create-entries below match an EXISTING filler by identity (a rename/
    // no-op) instead of actually creating a new slot, silently defeating
    // this test's whole "fill to exactly one free slot, then create two"
    // setup (found by inspecting a DEBUG dump showing both creates as
    // spurious no-op successes despite the store genuinely being full).
    test_stub_kiln_cfg_export_content_toggle_byte0();
    test_stub_kiln_cfg_export_content_ensure_zone();

    // Fill the board to exactly ONE free slot left.
    kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
    uint8_t n_now = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    int free_slots = (int)KILN_CFG_MAX_COUNT - (int)n_now;
    TEST_CHECK(free_slots >= 1, "test assumption: at least one free slot remains to fill down from");
    int fillers_needed = free_slots - 1;
    for (int i = 0; i < fillers_needed; i++) {
        char name[KILN_CFG_NAME_MAX_LEN + 1];
        snprintf(name, sizeof(name), "Filler %d", i);
        int32_t filler_id = -1;
        TEST_CHECK(kiln_cfg_store_save_current(name, -1, &filler_id, reason, sizeof(reason)),
                  "setup: filler slot saved to bring the board to exactly one free slot");
    }
    uint8_t n_before_restore = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    TEST_CHECK((int)KILN_CFG_MAX_COUNT - (int)n_before_restore == 1,
              "test assumption: exactly one free slot remains before the restore");

    char *body = (char *)malloc(KILN_CFG_EXPORT_JSON_MAX_LEN * 2 + 256);
    TEST_CHECK(body != NULL, "test scratch alloc");
    snprintf(body, KILN_CFG_EXPORT_JSON_MAX_LEN * 2 + 256,
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],"
             "\"kiln_configs\":[{\"package\":%s},{\"package\":%s}]}",
             pkg_json, pkg_json);

    kiln_cfg_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    bool partial_write = false;
    char err[160] = {0};
    bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MERGE, false, -1, true, &plan, &partial_write, err,
                                  sizeof(err));

    TEST_CHECK(!ok, "the second create fails once the store is full");
    TEST_CHECK(partial_write,
              "HIGH 1: the first create already landed before the second failed -- this must be reported "
              "as a partial write, not a clean refusal");
    TEST_CHECK(strstr(err, "kiln_configs[1]") != NULL, "the error names the SECOND entry (index 1) as the "
                                                       "one that failed at commit");

    uint8_t n_after = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before_restore + 1,
              "exactly one of the two creates landed (the board is now completely full) -- proving the "
              "partial write actually happened, not merely that the flag was set");

    free(pkg_json);
    free(body);
}

/* backup_tuning_float_matches() formats each side into a bounded buffer.
 * A huge-but-finite float must neither truncate (two different huge values
 * comparing equal) nor overflow. FLT_MAX prints 39 integer digits under %.3f. */
static void test_backup_tuning_float_matches_huge_values(void)
{
    char buf[BACKUP_TUNING_FLOAT_BUF];
    int n = snprintf(buf, sizeof(buf), BACKUP_TUNING_FLOAT_FMT, (double)3.4e38f);
    TEST_CHECK(n > 0 && n < (int)sizeof(buf), "FLT_MAX-scale value fits BACKUP_TUNING_FLOAT_BUF untruncated");
    TEST_CHECK(backup_tuning_float_matches(1e30f, 1e30f), "equal huge values match");
    TEST_CHECK(backup_tuning_float_matches(3.4e38f, 3.4e38f), "FLT_MAX-scale values match");
    TEST_CHECK(!backup_tuning_float_matches(1e30f, -1e30f), "sign differs");
}

// ---- WP9 (docs/GITHUB_RELEASE_UPDATE_PLAN.md): the "update_repo" key ----
static void wp9_fresh_repo_setting(void)
{
    bi_mount_fresh_cfg();
    fake_kv_reset_all();
    hal_kv_init_partition("kiln_nvs");
    update_settings_reset_ram_for_test();
    update_settings_start();
}

static const char *WP9_BODY_HEAD =
    "{\"kind\":\"kilnctl_backup\",\"version\":5,"
    "\"profiles\":[{\"id\":0,\"name\":\"P1\",\"zone_mask\":1,"
    "\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],"
    "\"zones\":[{\"index\":0,\"pid_kp\":1.5,\"pid_ki\":0.2,\"pid_kd\":0.05}]";

static bool wp9_import_with(const char *tail, char *err, size_t err_cap)
{
    char body[768];
    snprintf(body, sizeof(body), "%s%s}", WP9_BODY_HEAD, tail);
    return test_backup_import_apply(body, err, err_cap);
}

static void test_update_repo_imports_and_persists(void)
{
    TEST_SECTION("backup_import_apply -- update_repo is applied and persisted");
    reset_stub_state();
    wp9_fresh_repo_setting();
    char err[160] = "";
    TEST_CHECK(wp9_import_with(",\"update_repo\":\"someone/fork\"", err, sizeof(err)), "a valid update_repo imports");
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "the imported repo is live");
    update_settings_reset_ram_for_test();
    update_settings_start();
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "the imported repo survives a reboot");

    reset_stub_state();
    TEST_CHECK(wp9_import_with(",\"update_repo\":\"\"", err, sizeof(err)), "an empty update_repo imports");
    TEST_CHECK(update_settings_repo_is_default(), "an empty update_repo resets to the default");
}

static void test_update_repo_absent_is_noop(void)
{
    TEST_SECTION("backup_import_apply -- no update_repo key leaves the setting alone");
    reset_stub_state();
    wp9_fresh_repo_setting();
    update_settings_set("keep/me");
    char err[160] = "";
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "an older backup without the key still imports");
    TEST_CHECK(strcmp(update_settings_repo(), "keep/me") == 0, "the setting is untouched");
}

static void test_update_repo_invalid_refuses_whole_restore(void)
{
    TEST_SECTION("backup_import_apply -- an invalid update_repo refuses the whole restore, nothing written");
    static const char *const tails[] = {
        ",\"update_repo\":\"not a repo\"",
        ",\"update_repo\":\"http://evil.example/x\"",
        ",\"update_repo\":\"a/../b\"",
        ",\"update_repo\":\"-a/b\"",
        ",\"update_repo\":42",
        ",\"update_repo\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"",
    };
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        reset_stub_state();
        wp9_fresh_repo_setting();
        update_settings_set("keep/me");
        char err[160] = "";
        TEST_CHECK(!wp9_import_with(tails[i], err, sizeof(err)), "a bad update_repo is refused");
        TEST_CHECK(g_total_write_calls == 0, "pass 1 refusal: no profile/zone write happened");
        TEST_CHECK(g_profile_save_calls == 0, "pass 1 refusal: no profile was saved");
        TEST_CHECK(strcmp(update_settings_repo(), "keep/me") == 0, "pass 1 refusal: the setting is unchanged");
        TEST_CHECK(strstr(err, "update_repo") != NULL, "the error names the update_repo field");
    }
}

static void test_update_repo_export_round_trip(void)
{
    TEST_SECTION("backup_export_get_handler -- emits update_repo, and it round-trips through import");
    reset_stub_state();
    wp9_fresh_repo_setting();
    esp_err_t e = run_export();
    TEST_CHECK(e == ESP_OK, "export succeeds");
    TEST_CHECK(strstr(s_export_body, "\"update_repo\":\"\"") != NULL,
               "an unset setting exports as empty, never as today's default string");
    TEST_CHECK(strstr(s_export_body, UPDATE_SETTINGS_DEFAULT_REPO) == NULL,
               "the default repo string does not appear in the export of a stock board");
    update_settings_set(UPDATE_SETTINGS_DEFAULT_REPO);
    e = run_export();
    TEST_CHECK(e == ESP_OK && strstr(s_export_body, "\"update_repo\":\"\"") != NULL,
               "the default spelled out is still exported as empty");

    update_settings_set("round/trip-repo");
    e = run_export();
    TEST_CHECK(e == ESP_OK, "export succeeds after a set");
    TEST_CHECK(strstr(s_export_body, "\"update_repo\":\"round/trip-repo\"") != NULL, "the set repo is exported");

    // Restore that document onto a board configured differently.
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the exported document");
    if (saved != NULL) {
        update_settings_set("other/board");
        char err[160] = "";
        bool ok = test_backup_import_apply(saved, err, sizeof(err));
        TEST_CHECK(ok, "the exported document imports back");
        TEST_CHECK(strcmp(update_settings_repo(), "round/trip-repo") == 0, "the repo is restored from the backup");
        // cfg-file-only saves (NVS dual-write close): neither the set()s nor the import wrote NVS.
        bool nvs_has_copy = true;
        update_settings_get_dualwrite_status(NULL, NULL, &nvs_has_copy, NULL, NULL);
        TEST_CHECK(!nvs_has_copy, "set()/import saved to the cfg file only: no NVS copy was written");
        free(saved);
    }
}

typedef struct {
    uint8_t version;
    char repo[63];
} tus_blob_probe_t; // mirrors update_settings.c's private blob layout (64 bytes)

static void wp9_http_reset_capture(void)
{
    s_post_last_status[0] = '\0';
    s_post_last_body[0] = '\0';
    s_send_last_body[0] = '\0';
    s_send_last_err_code = 0;
    s_send_last_err_msg[0] = '\0';
}

static esp_err_t wp9_http_post(const char *form)
{
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = (long long)strlen(form);
    s_recv_feed = form;
    s_recv_feed_off = 0;
    wp9_http_reset_capture();
    esp_err_t e = settings_post_handler(&req);
    s_recv_feed = NULL;
    return e;
}

static void test_update_settings_http_post(void)
{
    TEST_SECTION("update_settings_http -- POST handler: decode, refusals, mode gate, persist failure");
    reset_stub_state();
    wp9_fresh_repo_setting();
    update_settings_set("keep/me");

    // %2F decodes to '/', success replies with the settings JSON and no error status.
    TEST_CHECK(wp9_http_post("repo=someone%2Ffork") == ESP_OK, "a valid POST returns ESP_OK");
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "%2F is decoded and the repo applied");
    TEST_CHECK(s_post_last_status[0] == '\0', "success sets no error status (200)");
    TEST_CHECK(strstr(s_send_last_body, "\"repo\":\"someone/fork\"") != NULL, "the reply carries the new repo");

    // Invalid value: 400 with the JSON error, setting unchanged.
    wp9_http_post("repo=nope");
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "an invalid repo gets 400");
    TEST_CHECK(strstr(s_send_last_body, "invalid repo") != NULL, "the 400 body names the problem");
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "a refused POST leaves the setting alone");

    // Leading-dot spellings.
    wp9_http_post("repo=owner%2F.");
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "owner/. is refused");
    wp9_http_post("repo=.%2Fname");
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "./name is refused");

    // Over-long: one over the cap (63 chars) reaches the validator, far over is refused by the form parser.
    char longform[320];
    char longrepo[130];
    memset(longrepo, 'n', sizeof(longrepo));
    longrepo[0] = 'o';
    longrepo[1] = '%';
    longrepo[2] = '2';
    longrepo[3] = 'F';
    longrepo[63 + 2] = '\0'; // "o%2F" + 61 'n' decodes to 63 characters
    snprintf(longform, sizeof(longform), "repo=%s", longrepo);
    wp9_http_post(longform);
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "a 63-character repo is refused");
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "a 63-character repo changes nothing");
    memset(longrepo, 'n', sizeof(longrepo));
    longrepo[0] = 'o';
    longrepo[1] = '/';
    longrepo[125] = '\0';
    snprintf(longform, sizeof(longform), "repo=%s", longrepo);
    wp9_http_post(longform);
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "a 125-character repo is refused, not truncated");
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "a 125-character repo changes nothing");

    // %00: an embedded NUL must not truncate into a valid-looking value.
    wp9_http_post("repo=a%2Fb%00zzz");
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "an embedded NUL (mid-value) is refused");
    wp9_http_post("repo=other%2Frepo%00");
    TEST_CHECK(strcmp(s_post_last_status, "400 Bad Request") == 0, "a trailing %00 is refused");
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "%00 requests change nothing");

    // Restore fence (backup-import LOW-3): refused 409 while a restore/config change is in flight.
    backup_import_config_change_set(true);
    wp9_http_post("repo=fenced%2Frepo");
    backup_import_config_change_set(false);
    TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "a POST during a restore is refused, setting unchanged");
    TEST_CHECK(strncmp(s_post_last_status, "409", 3) == 0, "a POST during a restore gets 409");

    // Missing field / empty / oversized body: plain 400 via httpd_resp_send_err.
    wp9_http_post("other=1");
    TEST_CHECK(s_send_last_err_code == 400, "a missing repo field gets 400");
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    wp9_http_reset_capture();
    req.content_len = 0;
    settings_post_handler(&req);
    TEST_CHECK(s_send_last_err_code == 400, "an empty body gets 400");
    wp9_http_reset_capture();
    req.content_len = SETTINGS_BODY_MAX + 1;
    settings_post_handler(&req);
    TEST_CHECK(s_send_last_err_code == 400, "an oversized body gets 400");

    // Mode gate: 409 with the dedicated reason while a firing or autotune runs.
    for (int which = 0; which < 2; which++) {
        s_test_profile_running_for_mode_gate = which == 0;
        s_test_autotune_running_for_mode_gate = which == 1;
        wp9_http_post("repo=blocked%2Fwrite");
        TEST_CHECK(strcmp(s_post_last_status, "409 Conflict") == 0, "a write during a run is refused with 409");
        TEST_CHECK(strstr(s_send_last_body, "update repository") != NULL, "the 409 names the update repository");
        TEST_CHECK(strstr(s_send_last_body, "update stage") == NULL, "the 409 is not the stage-write text");
        TEST_CHECK(strcmp(update_settings_repo(), "someone/fork") == 0, "a gated POST changes nothing");
    }
    s_test_profile_running_for_mode_gate = false;
    s_test_autotune_running_for_mode_gate = false;

    // Persist failure: reported as a 500, never as success.
    pref_cfg_fs_set_write_fn(bi_failing_cfg_write);
    wp9_http_post("repo=flaky%2Fwrite");
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(strcmp(s_post_last_status, "500 Internal Server Error") == 0, "a failed persist gets 500");
    TEST_CHECK(strstr(s_post_last_body, "\"ok\":false") != NULL, "the 500 body says ok:false");

    // cfg unmounted (owner decision 2026-10-06): a 503 refusal with the shared
    // text, the live value untouched -- never a success, never a 500 that
    // pretends the write was attempted.
    wp9_fresh_repo_setting();
    update_settings_set("before/unmount");
    cfg_fs_deinit();
    s_post_last_status[0] = '\0';
    s_post_last_body[0] = '\0';
    wp9_http_post("repo=never%2Fapplied");
    TEST_CHECK(strcmp(s_post_last_status, "503 Service Unavailable") == 0, "an unmounted cfg is refused with 503");
    TEST_CHECK(strstr(s_post_last_body, CFG_FS_NOT_MOUNTED_TEXT) != NULL, "the 503 body carries the shared text");
    TEST_CHECK(strcmp(update_settings_repo(), "before/unmount") == 0, "a refused save must not change the live value");
    bi_mount_fresh_cfg();

    // GET reflects the live value.
    wp9_fresh_repo_setting();
    update_settings_set("get/check");
    httpd_req_t greq;
    memset(&greq, 0, sizeof(greq));
    wp9_http_reset_capture();
    settings_get_handler(&greq);
    TEST_CHECK(strstr(s_send_last_body, "\"repo\":\"get/check\"") != NULL, "GET reports the live repo");
    TEST_CHECK(strstr(s_send_last_body, "\"is_default\":false") != NULL, "GET reports is_default false");
}

static bool wp9_apply_full(const char *tail, kiln_cfg_restore_mode_t mode, bool dry_run, int32_t ack_delete,
                           kiln_cfg_plan_t *plan, bool *partial_write, char *err, size_t err_cap)
{
    char body[768];
    snprintf(body, sizeof(body), "%s%s}", WP9_BODY_HEAD, tail);
    memset(plan, 0, sizeof(*plan));
    *partial_write = false;
    return backup_import_apply(body, mode, dry_run, ack_delete, true, plan, partial_write, err, err_cap);
}

static bool wp9_plan_has(const kiln_cfg_plan_t *plan, const char *needle)
{
    for (size_t i = 0; i < plan->count; i++) {
        if (strstr(plan->lines[i], needle) != NULL) {
            return true;
        }
    }
    return false;
}

static void test_update_repo_backslash_refused(void)
{
    TEST_SECTION("backup_import_apply -- any backslash in update_repo refuses the whole restore");
    static const char *const tails[] = {
        ",\"update_repo\":\"some\\u006fne/fork\"",  // \u006f would unescape to 'o'
        ",\"update_repo\":\"someone\\/fork\"",     // \/ would unescape to '/'
        ",\"update_repo\":\"someone/for\\\\k\"",   // an escaped backslash
        ",\"update_repo\":\"so\\x\"",
    };
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        reset_stub_state();
        wp9_fresh_repo_setting();
        update_settings_set("keep/me");
        char err[160] = "";
        TEST_CHECK(!wp9_import_with(tails[i], err, sizeof(err)), "an escaped update_repo is refused");
        TEST_CHECK(strstr(err, "backslash") != NULL, "the error names the backslash");
        TEST_CHECK(g_total_write_calls == 0 && g_profile_save_calls == 0, "nothing was written");
        TEST_CHECK(strcmp(update_settings_repo(), "keep/me") == 0, "the setting is unchanged");
    }
    // The dots rule reaches import too.
    reset_stub_state();
    wp9_fresh_repo_setting();
    char err[160] = "";
    TEST_CHECK(!wp9_import_with(",\"update_repo\":\"owner/.\"", err, sizeof(err)), "owner/. is refused on import");
    TEST_CHECK(!wp9_import_with(",\"update_repo\":\"./name\"", err, sizeof(err)), "./name is refused on import");
}

static void test_update_repo_default_value_is_unset(void)
{
    TEST_SECTION("backup_import_apply -- update_repo equal to the default is treated as unset");
    reset_stub_state();
    wp9_fresh_repo_setting();
    update_settings_set("custom/repo");
    char err[160] = "";
    TEST_CHECK(wp9_import_with(",\"update_repo\":\"" UPDATE_SETTINGS_DEFAULT_REPO "\"", err, sizeof(err)),
               "the default spelled out imports");
    TEST_CHECK(update_settings_repo_is_default(), "the default is in use afterwards");
    tus_blob_probe_t probe;
    memset(&probe, 0xAB, sizeof(probe));
    uint32_t probe_rev = 0;
    bool probe_ok = false;
    pref_cfg_fs_load_raw(UPDATE_SETTINGS_FILE_PATH, sizeof(probe), NULL, &probe, &probe_rev, &probe_ok);
    TEST_CHECK(probe_ok, "the cfg file exists");
    TEST_CHECK(probe.repo[0] == '\0', "stored as empty, not as the default string");

    // Already default: an empty update_repo imports again and stays default.
    reset_stub_state();
    TEST_CHECK(wp9_import_with(",\"update_repo\":\"\"", err, sizeof(err)), "an empty update_repo imports again");
    TEST_CHECK(update_settings_repo_is_default(), "still the default");
}

static void test_update_repo_dry_run_names_old_and_new(void)
{
    TEST_SECTION("backup_import_apply -- dry_run names the old and new update_repo and writes nothing");
    reset_stub_state();
    wp9_fresh_repo_setting();
    update_settings_set("keep/me");
    kiln_cfg_plan_t plan;
    bool partial = false;
    char err[160] = "";
    TEST_CHECK(wp9_apply_full(",\"update_repo\":\"someone/fork\"", KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial,
                              err, sizeof(err)),
               "dry_run succeeds");
    TEST_CHECK(wp9_plan_has(&plan, "update_repo keep/me -> someone/fork"), "the plan names old and new repo");
    TEST_CHECK(strcmp(update_settings_repo(), "keep/me") == 0, "dry_run did not change the setting");
    TEST_CHECK(g_total_write_calls == 0 && g_profile_save_calls == 0, "dry_run wrote nothing");

    // Empty value: the new repo shown is the default.
    TEST_CHECK(wp9_apply_full(",\"update_repo\":\"\"", KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial, err,
                              sizeof(err)),
               "dry_run with an empty update_repo succeeds");
    TEST_CHECK(wp9_plan_has(&plan, "update_repo keep/me -> " UPDATE_SETTINGS_DEFAULT_REPO),
               "an empty value is shown as the default");

    // Same value: reported as unchanged.
    TEST_CHECK(wp9_apply_full(",\"update_repo\":\"keep/me\"", KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial, err,
                              sizeof(err)),
               "dry_run with the current value succeeds");
    TEST_CHECK(wp9_plan_has(&plan, "update_repo unchanged: keep/me"), "an identical value reads as unchanged");

    // Absent key: no line at all.
    TEST_CHECK(wp9_apply_full("", KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial, err, sizeof(err)),
               "dry_run without the key succeeds");
    TEST_CHECK(!wp9_plan_has(&plan, "update_repo"), "no update_repo line when the key is absent");

    // Worst-case line (62 + 62 characters) is not truncated.
    char big_old[64], big_tail[160];
    memset(big_old, 'a', 62);
    big_old[1] = '/';
    big_old[62] = '\0';
    update_settings_set(big_old);
    char big_new[64];
    memset(big_new, 'b', 62);
    big_new[1] = '/';
    big_new[62] = '\0';
    snprintf(big_tail, sizeof(big_tail), ",\"update_repo\":\"%s\"", big_new);
    TEST_CHECK(wp9_apply_full(big_tail, KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial, err, sizeof(err)),
               "dry_run with 62-character repos succeeds");
    char want[200];
    snprintf(want, sizeof(want), "update_repo %s -> %s", big_old, big_new);
    TEST_CHECK(wp9_plan_has(&plan, want), "the worst-case plan line is whole, not truncated");
}

static void test_update_repo_persist_failure_is_partial_write(void)
{
    TEST_SECTION("backup_import_apply -- update_repo persist failure after the rest landed is a partial write");
    reset_stub_state();
    wp9_fresh_repo_setting();
    update_settings_set("keep/me");
    kiln_cfg_plan_t plan;
    bool partial = false;
    char err[160] = "";
    pref_cfg_fs_set_write_fn(bi_failing_cfg_write);
    bool ok = wp9_apply_full(",\"update_repo\":\"someone/fork\"", KILN_CFG_RESTORE_MERGE, false, -1, &plan, &partial,
                             err, sizeof(err));
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(!ok, "a failed update_repo persist fails the restore");
    TEST_CHECK(partial, "it is reported as a partial write (the handler turns this into the 500)");
    TEST_CHECK(strstr(err, "update_repo") != NULL, "the error names update_repo");
    TEST_CHECK(g_profile_save_calls == 0, "profiles are committed LAST: the zones had landed (hence partial) but no profile was written");
}

static void test_update_repo_pass1_refusal_skips_kiln_configs_commit(void)
{
    TEST_SECTION("backup_import_apply -- a pass-1 update_repo refusal never reaches the kiln_configs commit");
    reset_stub_state();
    wp9_fresh_repo_setting();
    int32_t nonactive_count = 0;
    mirror_ack_test_setup(&nonactive_count);
    TEST_CHECK(nonactive_count > 0, "test assumption: a non-active slot exists that MIRROR would delete");
    kiln_cfg_summary_t rows[KILN_CFG_MAX_COUNT];
    uint8_t n_before = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);

    kiln_cfg_plan_t plan;
    bool partial = false;
    char err[160] = "";
    char body[512];
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],\"kiln_configs\":[],"
             "\"update_repo\":\"not a repo\"}");
    memset(&plan, 0, sizeof(plan));
    bool ok = backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, false, nonactive_count, true, &plan, &partial, err,
                                  sizeof(err));
    TEST_CHECK(!ok, "the bad update_repo refuses the restore");
    TEST_CHECK(!partial, "a pass-1 refusal is not a partial write");
    uint8_t n_after = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after == n_before, "no kiln config slot was deleted (the commit pass never ran)");

    // Control: the same body with a valid update_repo does delete, proving the setup is sensitive.
    snprintf(body, sizeof(body),
             "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[],\"kiln_configs\":[],"
             "\"update_repo\":\"fine/repo\"}");
    memset(&plan, 0, sizeof(plan));
    ok = backup_import_apply(body, KILN_CFG_RESTORE_MIRROR, false, nonactive_count, true, &plan, &partial, err,
                             sizeof(err));
    TEST_CHECK(ok, "control: the valid update_repo restore succeeds");
    n_after = kiln_cfg_store_list(rows, KILN_CFG_MAX_COUNT);
    TEST_CHECK(n_after < n_before, "control: the MIRROR commit really deletes slots when pass 1 passes");
}

// ---- aux_outputs (spare-relay on/off outputs): the top-level "aux_outputs" key ----
static void aux_bk_fresh(void)
{
    wp9_fresh_repo_setting(); // fake_kv_reset_all + kiln_nvs partition + update_settings
    (void)aux_outputs_cfg_start(0);
}

static aux_output_entry_t aux_bk_entry(bool enabled, uint8_t tc_plus1, float hyst, uint16_t on_s, uint16_t off_s)
{
    aux_output_entry_t e;
    memset(&e, 0, sizeof(e));
    e.enabled = enabled ? 1 : 0;
    e.tc_zone_plus1 = tc_plus1;
    e.hyst_c = hyst;
    e.min_on_s = on_s;
    e.min_off_s = off_s;
    return e;
}

static void test_aux_outputs_import_applies_and_persists(void)
{
    TEST_SECTION("backup_import_apply -- aux_outputs entries are applied, persisted and omit-preserve unnamed fields");
    reset_stub_state();
    aux_bk_fresh();
    aux_output_entry_t base = aux_bk_entry(false, 0, 7.0f, 90, 91);
    TEST_CHECK(aux_outputs_cfg_set(3, &base, 0) == ESP_OK, "seed relay 3 with distinctive fields");
    char err[200] = "";
    TEST_CHECK(wp9_import_with(",\"aux_outputs\":[{\"relay\":2,\"enabled\":true,\"tc_zone\":1,\"hyst_c\":3.5,"
                               "\"min_on_s\":45,\"min_off_s\":60},{\"relay\":3,\"enabled\":true},"
                               "{\"relay\":4,\"enabled\":0}]",
                               err, sizeof(err)),
               "a valid aux_outputs array imports");
    aux_output_t o;
    TEST_CHECK(aux_outputs_cfg_get(2, &o) && o.enabled && o.tc_zone == 1 && o.hyst_c == 3.5f && o.min_on_s == 45 &&
                   o.min_off_s == 60,
               "relay 2 carries every imported field");
    TEST_CHECK(aux_outputs_cfg_get(3, &o) && o.enabled && o.hyst_c == 7.0f && o.min_on_s == 90 && o.min_off_s == 91,
               "relay 3: enabled imported, omitted fields keep their current values");
    TEST_CHECK(aux_outputs_cfg_get(4, &o) && !o.enabled, "relay 4 stays disabled (enabled:0)");
    TEST_CHECK(aux_outputs_cfg_get(1, &o) && !o.enabled, "relay 1 not named: untouched");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x06, "enabled mask is relays 2 and 3");
    (void)aux_outputs_cfg_start(0);
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x06 && aux_outputs_cfg_get(2, &o) && o.hyst_c == 3.5f,
               "the imported state survives a reboot (persisted, not RAM only)");
}

static void test_aux_outputs_absent_is_noop(void)
{
    TEST_SECTION("backup_import_apply -- no aux_outputs key leaves the aux store alone");
    reset_stub_state();
    aux_bk_fresh();
    aux_output_entry_t e = aux_bk_entry(true, 2, 4.0f, 11, 12);
    TEST_CHECK(aux_outputs_cfg_set(1, &e, 0) == ESP_OK, "seed relay 1 enabled");
    char err[200] = "";
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "an older backup without the key still imports");
    aux_output_t o;
    TEST_CHECK(aux_outputs_cfg_get(1, &o) && o.enabled && o.tc_zone == 1 && o.hyst_c == 4.0f,
               "relay 1 is untouched");
}

static void test_aux_outputs_malformed_refuses_whole_restore(void)
{
    TEST_SECTION("backup_import_apply -- a malformed aux_outputs entry refuses the whole restore, nothing applied");
    static const char *const tails[] = {
        /* a valid first entry must not land when a later one is bad */
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true},{\"relay\":2,\"enabled\":\"x\"}]",
        ",\"aux_outputs\":5",
        ",\"aux_outputs\":[3]",
        ",\"aux_outputs\":[{\"relay\":0,\"enabled\":true}]",
        ",\"aux_outputs\":[{\"relay\":5,\"enabled\":true}]",
        ",\"aux_outputs\":[{\"relay\":1.5,\"enabled\":true}]",
        ",\"aux_outputs\":[{\"enabled\":true}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true},{\"relay\":1,\"enabled\":false}]",
        ",\"aux_outputs\":[{\"relay\":1}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":2}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"tc_zone\":9}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"tc_zone\":0.5}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"hyst_c\":0.1}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"hyst_c\":99}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"min_on_s\":0}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"min_off_s\":4000}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"min_on_s\":1.5}]",
        ",\"aux_outputs\":[{\"relay\":1,\"enabled\":true,\"hyst_c\":\"2\"}]",
    };
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        reset_stub_state();
        aux_bk_fresh();
        aux_output_entry_t keep = aux_bk_entry(true, 0, 5.0f, 20, 21);
        TEST_CHECK(aux_outputs_cfg_set(4, &keep, 0) == ESP_OK, "seed relay 4 enabled");
        g_total_write_calls = 0;
        char err[200] = "";
        TEST_CHECK(!wp9_import_with(tails[i], err, sizeof(err)), "a bad aux_outputs is refused");
        TEST_CHECK(g_total_write_calls == 0 && g_profile_save_calls == 0,
                   "pass 1 refusal: no profile/zone write happened");
        TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x08, "pass 1 refusal: the aux store is unchanged");
        aux_output_t o;
        TEST_CHECK(aux_outputs_cfg_get(1, &o) && !o.enabled, "pass 1 refusal: relay 1 was not applied");
        TEST_CHECK(strstr(err, "aux_outputs") != NULL, "the error names aux_outputs");
    }
}

static void test_aux_outputs_quarantined_store_refuses_import(void)
{
    TEST_SECTION("backup_import_apply -- a quarantined aux store refuses a restore carrying aux_outputs, "
                 "and the export omits the key");
    reset_stub_state();
    aux_bk_fresh();
    uint8_t huge[400];
    memset(huge, 0xCD, sizeof(huge));
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, "kiln_cfg", HAL_KV_MODE_READ_WRITE, "kiln_nvs") == HAL_OK, "open for stash");
    TEST_CHECK(hal_kv_set_blob(&h, "aux_out_cfg", huge, sizeof(huge)) == HAL_OK, "stash oversize blob");
    hal_kv_commit(&h);
    hal_kv_close(&h);
    (void)aux_outputs_cfg_start(0);
    TEST_CHECK(aux_outputs_cfg_quarantined(), "test setup: store is quarantined");
    g_total_write_calls = 0;
    char err[200] = "";
    TEST_CHECK(!wp9_import_with(",\"aux_outputs\":[{\"relay\":1,\"enabled\":true}]", err, sizeof(err)),
               "refused while quarantined");
    TEST_CHECK(g_total_write_calls == 0 && g_profile_save_calls == 0, "nothing else was written");
    TEST_CHECK(strstr(err, "quarantined") != NULL, "the error says why");
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "a backup without the key still imports");
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, "\"aux_outputs\"") == NULL,
               "the export omits aux_outputs rather than fabricating defaults");
    aux_bk_fresh();
}

static void test_aux_outputs_conflict_with_zone_relay_refused_in_pass_1(void)
{
    TEST_SECTION("backup_import_apply -- an enabled aux relay a restored (or live) zone also claims is refused "
                 "before anything is written");
    static const char *const file_zone_body =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"relay_mask\":4,\"settings_source\":255}],"
        "\"aux_outputs\":[{\"relay\":3,\"enabled\":true}]}";
    reset_stub_state();
    aux_bk_fresh();
    g_total_write_calls = 0;
    char err[200] = "";
    TEST_CHECK(!test_backup_import_apply(file_zone_body, err, sizeof(err)),
               "file zone claims the relay the file enables");
    TEST_CHECK(strstr(err, "aux_outputs") != NULL, "the error names aux_outputs");
    TEST_CHECK(g_total_write_calls == 0, "pass 1 refusal: no zone write");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0, "pass 1 refusal: aux not enabled");

    reset_stub_state();
    aux_bk_fresh();
    TEST_CHECK(zones_config_set_relay_mask(0, 0x04), "live zone 0 claims relay 3");
    g_total_write_calls = 0;
    TEST_CHECK(!wp9_import_with(",\"aux_outputs\":[{\"relay\":3,\"enabled\":true}]", err, sizeof(err)),
               "live zone claims the relay the file enables (file has no relay_mask)");
    TEST_CHECK(g_total_write_calls == 0 && aux_outputs_cfg_enabled_mask() == 0, "nothing written");
}

static void test_aux_outputs_zone_and_aux_swap_applies_in_either_direction(void)
{
    TEST_SECTION("backup_import_apply -- a backup that moves a relay between a zone and an aux output applies "
                 "cleanly (disables land before zones, enables after)");
    static const char *const free_for_aux =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"relay_mask\":1,\"settings_source\":255}],"
        "\"aux_outputs\":[{\"relay\":3,\"enabled\":true}]}";
    static const char *const free_for_zone =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"relay_mask\":4,\"settings_source\":255}],"
        "\"aux_outputs\":[{\"relay\":3,\"enabled\":false}]}";
    char err[200] = "";
    reset_stub_state();
    aux_bk_fresh();
    TEST_CHECK(zones_config_set_relay_mask(0, 0x04), "zone 0 starts on relay 3");
    TEST_CHECK(test_backup_import_apply(free_for_aux, err, sizeof(err)), "zone gives relay 3 up while aux takes it");
    TEST_CHECK(s_writes[0].relay_mask == 0x01, "zone 0 now owns relay 1");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x04, "aux relay 3 is enabled");

    reset_stub_state();
    aux_bk_fresh();
    aux_output_entry_t on = aux_bk_entry(true, 0, 0, 0, 0);
    TEST_CHECK(aux_outputs_cfg_set(3, &on, 0) == ESP_OK, "aux relay 3 starts enabled");
    TEST_CHECK(test_backup_import_apply(free_for_zone, err, sizeof(err)),
               "aux gives relay 3 up while a zone takes it");
    TEST_CHECK(s_writes[0].relay_mask == 0x04, "zone 0 now owns relay 3");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0, "aux relay 3 is disabled");
}

/* ---- RELAY_IO segments / on_off_rules: pass-1 validation against the post-import state ---- */

/* Aux relay 1 enabled with a thermocouple zone: the live state a rule aimed at target 8 needs. */
static void bi_seed_aux_relay1_enabled(void)
{
    aux_bk_fresh();
    aux_output_entry_t e = aux_bk_entry(true, 1, 2.0f, 10, 10);
    TEST_CHECK(aux_outputs_cfg_set(1, &e, 0) == ESP_OK, "seed aux relay 1 enabled");
}

// Backup carries segment kinds / io_* and on_off_rules (incl. an aux target 8+).
static void test_export_import_roundtrips_relay_io_segments_and_onoff_rules(void)
{
    TEST_SECTION("backup export->import: RELAY_IO segments and on/off rules (aux target) round-trip byte-identically");
    reset_stub_state();
    TEST_CHECK(zones_config_set_pid(0, 5.0f, 0.6f, 0.02f), "seed zone 0");
    TEST_CHECK(zones_config_set_zone_type(0, ZONE_TYPE_ON_OFF), "zone 0 is an on/off device (rule target)");
    bi_seed_aux_relay1_enabled();

    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "IoRules", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    p.segments[0].target_c = 500.0f;
    p.segments[0].ramp_c_per_hr = 100.0f;
    p.segments[0].dwell_min = 5;
    p.segments[1].seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    p.segments[1].dwell_min = 3;
    p.segments[1].target_c = 250.0f;     /* not meaningful for RELAY_IO, but the slot keeps it: round trip must too */
    p.segments[1].ramp_c_per_hr = 60.0f;
    p.segments[1].io_target = 2;         /* relay 2: not zone-owned, not bound to an aux output */
    p.segments[1].io_state = 1;
    p.segments[1].io_blocking = 1;
    p.on_off_rule_count = 2;
    p.on_off_rules[0].zone_index = 0;
    p.on_off_rules[0].segment_index = 0;
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].phase_mask = 3;
    p.on_off_rules[0].direction_mask = 1;
    p.on_off_rules[0].temp_source = 1;
    p.on_off_rules[0].temp_cmp = 1;
    p.on_off_rules[0].temp_threshold_c = 123.5f;
    p.on_off_rules[0].time_start_s = 10;
    p.on_off_rules[0].time_stop_s = 600;
    p.on_off_rules[0].invert = 1;
    p.on_off_rules[1] = p.on_off_rules[0];
    p.on_off_rules[1].zone_index = 8; /* aux relay 1 */
    p.on_off_rules[1].segment_index = 1;
    p.on_off_rules[1].invert = 0;
    test_stub_profiles_set(0, &p);

    TEST_CHECK(run_export() == ESP_OK, "export ok");
    char *first = strdup(s_export_body);
    TEST_CHECK(first != NULL, "copy export");
    TEST_CHECK(strstr(first, "\"seg_kind\":1") != NULL, "RELAY_IO seg_kind emitted");
    TEST_CHECK(strstr(first, "\"zone\":8,") != NULL, "aux rule target emitted");

    g_profile_save_calls = 0;
    memset(&g_last_saved_profile, 0, sizeof(g_last_saved_profile));
    char err[256];
    bool ok = test_backup_import_apply(first, err, sizeof(err));
    if (!ok) printf("    refusal: %s\n", err);
    TEST_CHECK(ok, "import accepts it");
    TEST_CHECK(g_profile_save_calls == 1, "profile committed (the real validators accepted it)");
    TEST_CHECK(g_last_saved_profile.segments[1].seg_kind == PROFILE_SEG_KIND_RELAY_IO, "seg_kind restored");
    TEST_CHECK(g_last_saved_profile.segments[1].io_target == 2 && g_last_saved_profile.segments[1].io_state == 1 &&
                   g_last_saved_profile.segments[1].io_blocking == 1,
               "io_* restored");
    TEST_CHECK(g_last_saved_profile.segments[1].target_c == 250.0f &&
                   g_last_saved_profile.segments[1].ramp_c_per_hr == 60.0f,
               "RELAY_IO target_c/ramp_c_per_hr kept, as profiles_export_http.c keeps them");
    TEST_CHECK(g_last_saved_profile.on_off_rule_count == 2, "both rules restored");
    TEST_CHECK(g_last_saved_profile.on_off_rules[1].zone_index == 8, "aux target restored");

    /* Re-export the restored profile: bodies must be byte-identical. */
    test_stub_profiles_set(0, &g_last_saved_profile);
    TEST_CHECK(run_export() == ESP_OK, "re-export ok");
    TEST_CHECK(strcmp(first, s_export_body) == 0, "re-export is byte-identical to the first export");
    free(first);

    /* Older backup: no seg_kind, io_ or on_off_rules keys -> plain ramp, zero rules. */
    const char *old_body =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[{\"id\":0,\"name\":\"Old\",\"zone_mask\":1,"
        "\"segments\":[{\"target_c\":500,\"ramp_c_per_hr\":100,\"dwell_min\":5}]}],\"zones\":[]}";
    g_profile_save_calls = 0;
    ok = test_backup_import_apply(old_body, err, sizeof(err));
    if (!ok) printf("    old refusal: %s\n", err);
    TEST_CHECK(ok, "old-format import still accepted");
    TEST_CHECK(g_last_saved_profile.segments[0].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP &&
                   g_last_saved_profile.on_off_rule_count == 0,
               "old backup: ZONE_RAMP, zero rules");
}

// Profile v5 per-zone trims (WP5c): the backup profiles section carries them both ways; an old (v4) backup
// imports with zero trims and no trim segment; an out-of-range trim is refused in pass 1 (nothing written).
static void test_export_import_roundtrips_profile_trims(void)
{
    TEST_SECTION("backup export->import: profile v5 trims round-trip; v4 backup imports with zero trims");
    reset_stub_state();
    TEST_CHECK(zones_config_set_pid(0, 5.0f, 0.6f, 0.02f), "seed zone 0");

    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "Trims", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x07;
    p.segment_count = 1;
    p.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    p.segments[0].target_c = 1200.0f;
    p.segments[0].ramp_c_per_hr = 100.0f;
    p.segments[0].dwell_min = 5;
    p.zone_trim_c[0] = 0.0f;
    p.zone_trim_c[1] = 6.5f;
    p.zone_trim_c[2] = -3.0f;
    p.trim_seg = 0;
    test_stub_profiles_set(0, &p);

    TEST_CHECK(run_export() == ESP_OK, "export ok");
    char *first = strdup(s_export_body);
    TEST_CHECK(first != NULL, "copy export");
    TEST_CHECK(strstr(first, "\"zone_trim_c\":[0,6.5,-3]") != NULL && strstr(first, "\"trim_seg\":0") != NULL, "trims emitted");

    g_profile_save_calls = 0;
    memset(&g_last_saved_profile, 0, sizeof(g_last_saved_profile));
    char err[256];
    bool ok = test_backup_import_apply(first, err, sizeof(err));
    if (!ok) printf("    refusal: %s\n", err);
    TEST_CHECK(ok && g_profile_save_calls == 1, "import accepts it and commits the profile");
    TEST_CHECK(g_last_saved_profile.zone_trim_c[0] == 0.0f && g_last_saved_profile.zone_trim_c[1] == 6.5f &&
                   g_last_saved_profile.zone_trim_c[2] == -3.0f && g_last_saved_profile.trim_seg == 0,
               "trims and trim_seg restored");
    test_stub_profiles_set(0, &g_last_saved_profile);
    TEST_CHECK(run_export() == ESP_OK && strcmp(first, s_export_body) == 0, "re-export is byte-identical");
    free(first);

    const char *old_body =
        "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[{\"id\":0,\"name\":\"Old\",\"zone_mask\":1,"
        "\"segments\":[{\"target_c\":500,\"ramp_c_per_hr\":100,\"dwell_min\":5}]}],\"zones\":[]}";
    g_profile_save_calls = 0;
    memset(&g_last_saved_profile, 0x5A, sizeof(g_last_saved_profile)); /* poison: must be overwritten, not kept */
    ok = test_backup_import_apply(old_body, err, sizeof(err));
    TEST_CHECK(ok && g_profile_save_calls == 1, "v4 backup (no trim keys) imports");
    TEST_CHECK(g_last_saved_profile.zone_trim_c[0] == 0.0f && g_last_saved_profile.zone_trim_c[1] == 0.0f &&
                   g_last_saved_profile.zone_trim_c[2] == 0.0f && g_last_saved_profile.trim_seg == PROFILE_TRIM_SEG_NONE,
               "v4 backup: zero trims, trim_seg none");

    /* pass-1 and precheck refusals: nothing written, message carries the entry prefix */
    static const char *const bad_keys[] = {
        "\"zone_trim_c\":[0,99,0],\"trim_seg\":0",      /* past 25 C */
        "\"zone_trim_c\":[0,6.3,0],\"trim_seg\":0",     /* not a 0.5 C step */
        "\"zone_trim_c\":[0,5,0],\"trim_seg\":3",       /* off the peak segment */
        "\"zone_trim_c\":[0,\"6\",0],\"trim_seg\":0",   /* string value */
        "\"zone_trim_c\":[0,NaN,0],\"trim_seg\":0",     /* NaN token */
        "\"trim_seg\":256",                              /* not a uint8 */
        "\"trim_seg\":0.5",                              /* not an integer */
    };
    for (unsigned k = 0; k < sizeof(bad_keys) / sizeof(bad_keys[0]); k++) {
        static char bad_body[600];
        snprintf(bad_body, sizeof(bad_body),
                 "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[{\"id\":0,\"name\":\"Bad\",\"zone_mask\":1,"
                 "%s,\"segments\":[{\"target_c\":500,\"ramp_c_per_hr\":100,\"dwell_min\":5}]}],\"zones\":[]}",
                 bad_keys[k]);
        g_profile_save_calls = 0;
        g_total_write_calls = 0;
        ok = test_backup_import_apply(bad_body, err, sizeof(err));
        TEST_CHECK(g_profile_save_calls == 0 &&
                       ((ok && plan_has_line(&s_test_backup_plan, "could not be read and was not restored")) ||
                        (!ok && strstr(err, "malformed") != NULL)), /* NaN: whole-document gate */
                   "invalid trim: the profile is skipped and named, nothing of it stored");
        if (ok) printf("    bad trim case %u: ok=%d err=%s writes=%d saves=%d\n", k, (int)ok, err, g_total_write_calls, g_profile_save_calls);
    }
    /* The precheck (runs BEFORE the candidate collector) is the one that refuses a bad trim in entry 1 while entry 0
     * carries a collector-only refusal (name too long): the reported entry proves which pass spoke. */
    {
        static const char two[] =
            "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":["
            "{\"id\":0,\"name\":\"ThisNameIsWayTooLongForASlot\",\"zone_mask\":1,\"segments\":[{\"target_c\":500,\"ramp_c_per_hr\":100,\"dwell_min\":5}]},"
            "{\"id\":1,\"name\":\"Bad\",\"zone_mask\":1,\"zone_trim_c\":[0,6.3,0],\"trim_seg\":0,"
            "\"segments\":[{\"target_c\":500,\"ramp_c_per_hr\":100,\"dwell_min\":5}]}],\"zones\":[]}";
        ok = test_backup_import_apply(two, err, sizeof(err));
        TEST_CHECK(ok && g_profile_save_calls == 0 && plan_has_line(&s_test_backup_plan, "Profile entry 1 in the file could not be read") &&
                       plan_has_line(&s_test_backup_plan, "Profile 'Bad' in the file could not be read") && plan_has_line(&s_test_backup_plan, "trim"),
                   "both unreadable profiles are skipped and named (the overlong name by position, the bad trim by name)");
    }
}

static char s_bi_body[3072];

/* A one-profile backup: segment 0 a ZONE_RAMP, segment 1 `seg1`; `rules` is the on_off_rules array body. */
static const char *bi_profile_backup(const char *seg1, const char *rules, const char *zones, const char *aux)
{
    snprintf(s_bi_body, sizeof(s_bi_body),
             "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[{\"id\":0,\"name\":\"P\",\"zone_mask\":1,"
             "\"segments\":[{\"target_c\":500,\"ramp_c_per_hr\":100,\"dwell_min\":5},%s],\"on_off_rules\":[%s]}],"
             "\"zones\":[%s]%s%s}",
             BACKUP_FORMAT_VERSION, seg1, rules, zones, aux[0] ? ",\"aux_outputs\":[" : "", aux);
    if (aux[0]) {
        size_t n = strlen(s_bi_body);
        s_bi_body[n - 1] = '\0'; /* the closing } */
        snprintf(s_bi_body + n - 1, sizeof(s_bi_body) - n + 1, "]}");
    }
    return s_bi_body;
}

#define BI_IO_SEG(target) "{\"seg_kind\":1,\"io_target\":" #target ",\"io_state\":1,\"io_blocking\":0,\"dwell_min\":3}"
#define BI_RULE(zone) "{\"zone\":" #zone ",\"segment\":1,\"enable\":1,\"phase_mask\":3,\"direction_mask\":1,\"time_stop_s\":600}"

/* BACKUP-GAPS F1: a profile that no longer fits today's zone/aux/relay settings is KEPT and named; the restore goes on. */
static void bi_expect_profile_kept(const char *label, const char *body)
{
    char err[256] = "";
    g_total_write_calls = 0;
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, label);
    if (!ok) printf("    got: %s\n", err);
    TEST_CHECK(g_profile_save_calls == 1 && g_profile_save_refusals == 0, "the profile is stored as it is (not refused, not changed)");
    TEST_CHECK(plan_has_line(&s_test_backup_plan, "Profile 'P' is saved, but an on/off rule or relay step does not match the current zone and relay settings. It cannot be started until you change the rule or step, or the zone and relay settings."),
               "and named in plain words");
}

/* An unreadable (structurally wrong) entry is skipped and named; the file still restores. */
static void bi_expect_profile_skipped(const char *label, const char *body, const char *needle)
{
    char err[256] = "";
    g_total_write_calls = 0;
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    TEST_CHECK(ok, label);
    if (!ok) printf("    got: %s\n", err);
    TEST_CHECK(g_profile_save_calls == 0 && g_profile_save_refusals == 0, "the unreadable profile is not stored");
    TEST_CHECK(plan_has_line(&s_test_backup_plan, "Profile 'P' in the file could not be read and was not restored (") &&
                   plan_has_line(&s_test_backup_plan, needle),
               "and named, with the reason");
}

/* TC-less ON/OFF zones (thermo_mask 0) in a backup: a temperature rule or aux tc_zone aimed at one is refused in
 * pass 1; a zone whose mask the backup omits keeps the live (readable, non-zero) mask and is accepted. */
#define BI_TEMP_RULE(zone)     "{\"zone\":" #zone ",\"segment\":1,\"enable\":1,\"phase_mask\":3,\"direction_mask\":1,\"temp_source\":1,"     "\"temp_cmp\":1,\"temp_c\":100,\"time_stop_s\":600}"

static void test_backup_import_tc_less_zone_refusals(void)
{
    TEST_SECTION("backup_import_apply -- TC-less zone: aux tc_zone and profile temperature rule refused, absent "
                 "thermo_mask accepted");
    char err[256] = "";
    const char *zone0 = "{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}";
    const char *zone1_tcless =
        "{\"index\":1,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"zone_type\":1,\"thermo_mask\":0,"
        "\"settings_source\":255}";
    const char *zone1_nomask =
        "{\"index\":1,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"zone_type\":1,\"settings_source\":255}";

    /* aux validate: enabled aux relay following a zone the backup makes TC-less. */
    reset_stub_state();
    aux_bk_fresh();
    g_total_write_calls = 0;
    {
        char body[1024];
        snprintf(body, sizeof(body),
                 "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],"
                 "\"zones\":[%s,%s],\"aux_outputs\":[{\"relay\":3,\"enabled\":true,\"tc_zone\":1}]}",
                 BACKUP_FORMAT_VERSION, zone0, zone1_tcless);
        err[0] = '\0';
        TEST_CHECK(!test_backup_import_apply(body, err, sizeof(err)), "aux following a TC-less zone is refused");
        TEST_CHECK(strstr(err, "no thermocouple") != NULL, "refusal names the missing thermocouple");
        if (strstr(err, "no thermocouple") == NULL) printf("    got: %s\n", err);
        TEST_CHECK(g_total_write_calls == 0, "nothing written");
    }

    /* profiles precheck: a temperature rule on a TC-less ON/OFF zone. */
    reset_stub_state();
    aux_bk_fresh();
    {
        char zones[512];
        snprintf(zones, sizeof(zones), "%s,%s", zone0, zone1_tcless);
        bi_expect_profile_kept("temperature rule on a TC-less zone: profile kept with a warning, restore goes on",
                               bi_profile_backup(BI_IO_SEG(2), BI_TEMP_RULE(1), zones, ""));
    }

    /* absent thermo_mask: the live (default one-TC-per-zone) mask stands, so the same rule is accepted. */
    reset_stub_state();
    aux_bk_fresh();
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    {
        char zones[512];
        snprintf(zones, sizeof(zones), "%s,%s", zone0, zone1_nomask);
        err[0] = '\0';
        bool ok = test_backup_import_apply(bi_profile_backup(BI_IO_SEG(2), BI_TEMP_RULE(1), zones, ""), err,
                                           sizeof(err));
        if (!ok) printf("    refusal: %s\n", err);
        TEST_CHECK(ok, "zone with no thermo_mask in the backup keeps the live mask: rule accepted");
        TEST_CHECK(g_profile_save_calls == 1, "profile committed");
    }

    /* unreadable live mask + absent in the backup: unknown counts as "has a TC", never a false refusal. */
    reset_stub_state();
    aux_bk_fresh();
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    s_thermo_mask_unreadable_zone = 1;
    {
        char zones[512];
        snprintf(zones, sizeof(zones), "%s,%s", zone0, zone1_nomask);
        err[0] = '\0';
        bool ok = test_backup_import_apply(bi_profile_backup(BI_IO_SEG(2), BI_TEMP_RULE(1), zones, ""), err,
                                           sizeof(err));
        if (!ok) printf("    refusal: %s\n", err);
        TEST_CHECK(ok, "unreadable live mask and no thermo_mask in the backup: rule accepted (unknown = has TC)");
    }
    s_thermo_mask_unreadable_zone = -1;
}

static void test_profile_validators_run_in_pass_1_against_the_post_import_state(void)
{
    TEST_SECTION("backup_import_apply -- the real RELAY_IO/on_off validators refuse in pass 1, against the "
                 "post-import config, before any commit");
    char err[256] = "";
    const char *zone0 = "{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}";

    /* 1. A rule aimed at aux relay 1 (target 8) while the same backup does NOT enable it. */
    reset_stub_state();
    aux_bk_fresh();
    bi_expect_profile_kept("rule on a disabled aux relay: profile kept with a warning",
                           bi_profile_backup(BI_IO_SEG(2), BI_RULE(8), zone0, ""));

    /* 2. io_target 9 is in the dead gap between the relay and IO ranges. */
    reset_stub_state();
    aux_bk_fresh();
    bi_expect_profile_skipped("io_target 9: the unreadable profile is skipped and the restore goes on",
                              bi_profile_backup(BI_IO_SEG(9), "", zone0, ""), "io_target 9");

    /* 3. A rule aimed at a HEATER zone (the dangerous direction). */
    reset_stub_state();
    aux_bk_fresh();
    bi_expect_profile_kept("rule aimed at a heater zone: profile kept with a warning (the start of a firing refuses it)",
                           bi_profile_backup(BI_IO_SEG(2), BI_RULE(1), zone0, ""));

    /* 4. A RELAY_IO segment on a relay the same backup still gives to a zone. */
    reset_stub_state();
    aux_bk_fresh();
    bi_expect_profile_kept("RELAY_IO segment on a zone-owned relay (per the backup): profile kept with a warning",
                           bi_profile_backup(BI_IO_SEG(3), "",
                                             "{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,"
                                             "\"relay_mask\":4,\"settings_source\":255}",
                                             ""));

    /* 5. Duplicate rule (same segment and target). */
    reset_stub_state();
    aux_bk_fresh();
    bi_expect_profile_skipped("duplicate (segment, target) rule: the unreadable profile is skipped",
                              bi_profile_backup(BI_IO_SEG(2), BI_RULE(1) "," BI_RULE(1),
                                                "{\"index\":1,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"zone_type\":1,"
                                                "\"settings_source\":255}",
                                                ""),
                              "duplicates rule");

    /* 6. Aux rule with a reserved temp_source. */
    reset_stub_state();
    bi_seed_aux_relay1_enabled();
    {
        const char *rule = "{\"zone\":8,\"segment\":1,\"enable\":1,\"phase_mask\":3,\"direction_mask\":1,"
                           "\"temp_source\":2,\"time_stop_s\":600}";
        char label_err[256] = "";
        g_total_write_calls = 0;
        g_profile_save_calls = 0;
        TEST_CHECK(test_backup_import_apply(bi_profile_backup(BI_IO_SEG(2), rule, zone0, ""), label_err,
                                            sizeof(label_err)),
                   "aux rule with temp_source 2: the restore goes on");
        TEST_CHECK(plan_has_line(&s_test_backup_plan, "temp_source"), "the skipped profile is named with temp_source as the reason");
        TEST_CHECK(g_profile_save_calls == 0, "and the unreadable profile is not stored");
    }

    /* 7. The accepted cases: the dependency arrives in the SAME backup and is live by the profile commit. */
    reset_stub_state();
    aux_bk_fresh();
    g_total_write_calls = 0;
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    TEST_CHECK(test_backup_import_apply(
                   bi_profile_backup(BI_IO_SEG(2), BI_RULE(8), zone0,
                                     "{\"relay\":1,\"enabled\":true,\"tc_zone\":0}"),
                   err, sizeof(err)),
               "rule on aux relay 1 imports when the same backup enables it");
    if (err[0]) printf("    refusal: %s\n", err);
    TEST_CHECK(g_profile_save_calls == 1 && g_profile_save_refusals == 0,
               "profile committed with no live-validator refusal (aux enable landed BEFORE the profile)");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x01, "aux relay 1 enabled");

    reset_stub_state();
    aux_bk_fresh();
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    TEST_CHECK(test_backup_import_apply(
                   bi_profile_backup(BI_IO_SEG(2), BI_RULE(1),
                                     "{\"index\":1,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"zone_type\":1,"
                                     "\"settings_source\":255}",
                                     ""),
                   err, sizeof(err)),
               "rule on zone 1 imports when the same backup types zone 1 ON_OFF");
    TEST_CHECK(g_profile_save_calls == 1 && g_profile_save_refusals == 0,
               "profile committed after the zone landed (never a rule stored aimed at a HEATER)");

    reset_stub_state();
    aux_bk_fresh();
    TEST_CHECK(zones_config_set_relay_mask(0, 0x04), "live zone 0 owns relay 3");
    g_profile_save_calls = 0;
    g_profile_save_refusals = 0;
    TEST_CHECK(test_backup_import_apply(
                   bi_profile_backup(BI_IO_SEG(3), "",
                                     "{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"relay_mask\":1,"
                                     "\"settings_source\":255}",
                                     ""),
                   err, sizeof(err)),
               "RELAY_IO segment on relay 3 imports when the same backup frees it from zone 0");
    TEST_CHECK(g_profile_save_calls == 1 && g_profile_save_refusals == 0, "profile committed after the zone freed it");

    /* 8. A dry run reports the same refusal and writes nothing. */
    reset_stub_state();
    aux_bk_fresh();
    memset(&s_test_backup_plan, 0, sizeof(s_test_backup_plan));
    bool partial = false;
    g_total_write_calls = 0;
    TEST_CHECK(backup_import_apply(bi_profile_backup(BI_IO_SEG(9), "", zone0, ""), KILN_CFG_RESTORE_MERGE, true, -1,
                                   true, &s_test_backup_plan, &partial, err, sizeof(err)) &&
                   plan_has_line(&s_test_backup_plan, "could not be read and was not restored"),
               "a dry run names the unreadable profile too");
    TEST_CHECK(g_total_write_calls == 0 && !partial, "dry run wrote nothing");
}

static void test_backup_format_version_is_6_and_5_still_imports(void)
{
    TEST_SECTION("backup format version is 6 (seg_kind/io_*/on_off_rules); a version-5 file is still accepted");
    reset_stub_state();
    TEST_CHECK(BACKUP_FORMAT_VERSION == 7, "BACKUP_FORMAT_VERSION is 7");
    TEST_CHECK(run_export() == ESP_OK, "export ok");
    TEST_CHECK(strstr(s_export_body, "\"version\":7") != NULL, "export stamps version 7");
    char err[200] = "";
    const char *v5 = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,\"profiles\":[],\"zones\":[]}";
    TEST_CHECK(test_backup_import_apply(v5, err, sizeof(err)), "a version-5 backup is still accepted");
    /* A real keyless v5 body with a zone entry: accepted, the live counts stay in force. */
    reset_stub_state();
    const char *v5k = "{\"kind\":\"kilnctl_backup\",\"version\":5,\"profiles\":[],"
                      "\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0}]}";
    err[0] = '\0';
    TEST_CHECK(test_backup_import_apply(v5k, err, sizeof(err)), "a keyless version-5 backup with zones is accepted");
    TEST_CHECK(zones_config_get_thermo_count() == 3, "keyless v5: live thermo_count kept");
    reset_stub_state();
    const char *v7 = "{\"kind\":\"kilnctl_backup\",\"version\":8,\"profiles\":[],\"zones\":[]}";
    TEST_CHECK(!test_backup_import_apply(v7, err, sizeof(err)), "a version newer than 7 is refused");
    TEST_CHECK(strstr(err, "unsupported backup version") != NULL, "version 8 reports the version, not a count");
}

static void test_aux_outputs_dry_run_and_partial_write(void)
{
    TEST_SECTION("backup_import_apply -- aux_outputs dry run writes nothing; a failed persist is a partial write");
    reset_stub_state();
    aux_bk_fresh();
    kiln_cfg_plan_t plan;
    bool partial = false;
    char err[200] = "";
    TEST_CHECK(wp9_apply_full(",\"aux_outputs\":[{\"relay\":2,\"enabled\":true}]", KILN_CFG_RESTORE_MERGE, true, -1,
                              &plan, &partial, err, sizeof(err)),
               "dry run succeeds");
    TEST_CHECK(wp9_plan_has(&plan, "aux_outputs"), "the plan names aux_outputs");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0, "dry run: the aux store is untouched");

    reset_stub_state();
    aux_bk_fresh();
    /* aux_outputs now persists to the cfg file only, so the failure is injected
     * at the cfg write seam, not the NVS one. */
    pref_cfg_fs_set_write_fn(bi_failing_cfg_write);
    bool ok = wp9_apply_full(",\"aux_outputs\":[{\"relay\":2,\"enabled\":true}]", KILN_CFG_RESTORE_MERGE, false, -1,
                             &plan, &partial, err, sizeof(err));
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(!ok, "a failed aux persist fails the restore");
    TEST_CHECK(partial, "reported as a partial write (the handler turns this into the 500)");
    TEST_CHECK(strstr(err, "aux_outputs") != NULL, "the error names aux_outputs");
    TEST_CHECK(g_profile_save_calls == 0, "profiles are committed LAST: the zones had landed (hence partial) but no profile was written");
}

static void test_aux_outputs_phase1_reverted_when_zones_fail(void)
{
    TEST_SECTION("backup_import_apply -- a zones failure after phase 1 disabled an aux relay puts it back");
    reset_stub_state();
    aux_bk_fresh();
    aux_output_entry_t on = aux_bk_entry(true, 0, 3.0f, 40, 41);
    TEST_CHECK(aux_outputs_cfg_set(4, &on, 0) == ESP_OK, "aux relay 4 starts enabled");
    s_force_fail_settings_source_zone = 1;
    s_force_fail_settings_source_group = SRC_GROUP_LIMITS;
    static const char *const body =
        "{\"kind\":\"kilnctl_backup\",\"version\":3,\"profiles\":[],"
        "\"zones\":[{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":1},"
        "{\"index\":1,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}],"
        "\"aux_outputs\":[{\"relay\":4,\"enabled\":false}]}";
    char err[200] = "";
    bool ok = test_backup_import_apply(body, err, sizeof(err));
    s_force_fail_settings_source_zone = 0xFFu;
    s_force_fail_settings_source_group = 0xFFu;
    TEST_CHECK(!ok, "the injected zone failure refuses the restore");
    aux_output_t o;
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x08 && aux_outputs_cfg_get(4, &o) && o.hyst_c == 3.0f &&
                   o.min_on_s == 40 && o.min_off_s == 41,
               "relay 4 is enabled again with its fields");
    (void)aux_outputs_cfg_start(0);
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x08, "and that is what is persisted");

    // Control: without the injected failure the same body really disables relay 4.
    reset_stub_state();
    aux_bk_fresh();
    TEST_CHECK(aux_outputs_cfg_set(4, &on, 0) == ESP_OK, "control: aux relay 4 starts enabled");
    TEST_CHECK(test_backup_import_apply(body, err, sizeof(err)), "control: the restore succeeds");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0, "control: relay 4 is disabled");
}

static void test_aux_outputs_absent_key_named_in_dry_run_plan(void)
{
    TEST_SECTION("backup_import_apply -- an older backup's dry-run plan says the enabled aux outputs are kept");
    reset_stub_state();
    aux_bk_fresh();
    aux_output_entry_t on = aux_bk_entry(true, 0, 0, 0, 0);
    TEST_CHECK(aux_outputs_cfg_set(2, &on, 0) == ESP_OK, "aux relay 2 enabled");
    kiln_cfg_plan_t plan;
    bool partial = false;
    char err[200] = "";
    TEST_CHECK(wp9_apply_full("", KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial, err, sizeof(err)),
               "dry run of a backup without aux_outputs succeeds");
    TEST_CHECK(wp9_plan_has(&plan, "aux_outputs not in this backup") && wp9_plan_has(&plan, "0x02"),
               "the plan names the kept aux relays");
    TEST_CHECK(aux_outputs_cfg_enabled_mask() == 0x02, "relay 2 is still enabled");
    aux_bk_fresh();
}

static const char *aux_bk_slice(char *dst, size_t cap, const char *doc)
{
    const char *p = strstr(doc, "\"aux_outputs\":[");
    const char *q = p ? strchr(p, ']') : NULL;
    if (p == NULL || q == NULL || (size_t)(q - p) + 2 > cap) {
        dst[0] = '\0';
        return dst;
    }
    memcpy(dst, p, (size_t)(q - p) + 1);
    dst[(size_t)(q - p) + 1] = '\0';
    return dst;
}

static void test_aux_outputs_export_round_trip(void)
{
    TEST_SECTION("backup_export_get_handler -- aux_outputs round-trips export, import, export byte-identically");
    reset_stub_state();
    aux_bk_fresh();
    TEST_CHECK(run_export() == ESP_OK &&
                   strstr(s_export_body, "\"aux_outputs\":[{\"relay\":1,\"enabled\":false,\"tc_zone\":-1") != NULL,
               "a stock board exports four disabled entries");
    aux_output_entry_t a = aux_bk_entry(true, 3, 4.25f, 10, 20);
    aux_output_entry_t b = aux_bk_entry(true, 0, 1.5f, 33, 44);
    aux_output_entry_t c = aux_bk_entry(false, 1, 8.0f, 5, 6);
    TEST_CHECK(aux_outputs_cfg_set(1, &a, 0) == ESP_OK && aux_outputs_cfg_set(3, &b, 0) == ESP_OK &&
                   aux_outputs_cfg_set(4, &c, 0) == ESP_OK,
               "configure three relays");
    TEST_CHECK(run_export() == ESP_OK, "export succeeds");
    char first[600], second[600];
    (void)aux_bk_slice(first, sizeof(first), s_export_body);
    TEST_CHECK(strstr(first, "\"relay\":1,\"enabled\":true,\"tc_zone\":2,\"hyst_c\":4.25,\"min_on_s\":10,"
                             "\"min_off_s\":20") != NULL,
               "relay 1 exported with its exact values");
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the exported document");
    if (saved != NULL) {
        aux_bk_fresh(); // a blank board
        char err[200] = "";
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)), "the exported document imports back");
        TEST_CHECK(run_export() == ESP_OK, "re-export succeeds");
        (void)aux_bk_slice(second, sizeof(second), s_export_body);
        TEST_CHECK(first[0] != '\0' && strcmp(first, second) == 0, "aux_outputs is byte-identical after the round trip");
        free(saved);
    }
    aux_bk_fresh();
}

// ---- relay_cycles wear counters: export + import ----
static const char *RC_OK = ",\"relay_cycles\":{\"hw_relays\":4,\"c0\":10,\"c1\":20,\"c2\":30,\"c3\":40,\"c4\":50}";

static void test_relay_cycles_round_trip_and_absent_preserves(void)
{
    TEST_SECTION("backup relay_cycles -- exported, restored after a reset, absent key preserves");
    reset_stub_state();
    wp9_fresh_repo_setting();
    uint32_t want[RELAY_CYCLES_COUNT] = {111, 222, 333, 444, 555};
    memcpy(g_fake_rc_counts, want, sizeof(want));
    TEST_CHECK(run_export() == ESP_OK, "export succeeds");
    TEST_CHECK(strstr(s_export_body, "\"relay_cycles\":{\"hw_relays\":4,\"c0\":111,\"c1\":222,\"c2\":333,"
                                     "\"c3\":444,\"c4\":555}") != NULL,
               "all five counters and hw_relays are exported");
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the exported document");
    if (saved != NULL) {
        memset(g_fake_rc_counts, 0, sizeof(g_fake_rc_counts)); // factory reset
        char err[160] = "";
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)), "the exported document imports back");
        TEST_CHECK(memcmp(g_fake_rc_counts, want, sizeof(want)) == 0, "every counter is restored exactly");
        free(saved);
    }
    // Absent key (older backup): live counts untouched, restore not even called.
    reset_stub_state();
    wp9_fresh_repo_setting();
    memcpy(g_fake_rc_counts, want, sizeof(want));
    g_fake_rc_restore_calls = 0;
    char err[160] = "";
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "a body without relay_cycles imports");
    TEST_CHECK(memcmp(g_fake_rc_counts, want, sizeof(want)) == 0, "absent key preserves live counters");
    TEST_CHECK(g_fake_rc_restore_calls == 0, "absent key never calls the restore");
}

static void test_relay_cycles_never_lowers_live_count(void)
{
    TEST_SECTION("backup relay_cycles -- a stale backup cannot lower a live count");
    reset_stub_state();
    wp9_fresh_repo_setting();
    uint32_t live[RELAY_CYCLES_COUNT] = {5, 99, 0, 41, 1000};
    memcpy(g_fake_rc_counts, live, sizeof(live));
    char err[160] = "";
    TEST_CHECK(wp9_import_with(RC_OK, err, sizeof(err)), "imports");
    TEST_CHECK(g_fake_rc_counts[0] == 10 && g_fake_rc_counts[1] == 99 && g_fake_rc_counts[2] == 30 &&
                   g_fake_rc_counts[3] == 41 && g_fake_rc_counts[4] == 1000,
               "counts only move up");
    TEST_CHECK(s_rc_kept_mask == ((1u << 1) | (1u << 3) | (1u << 4)), "relays whose live count was kept are reported");
    TEST_CHECK(wp9_import_with("", err, sizeof(err)) && s_rc_kept_mask == 0, "an import without relay_cycles reports none kept");
}

static void test_relay_cycles_commit_failure_message_is_accurate(void)
{
    TEST_SECTION("backup relay_cycles -- commit failure names what landed and what did not");
    reset_stub_state();
    wp9_fresh_repo_setting();
    g_fake_rc_restore_fail = true;
    char err[300] = "";
    TEST_CHECK(!wp9_import_with(RC_OK, err, sizeof(err)), "a relay_cycles persist failure fails the import");
    TEST_CHECK(strstr(err, "already landed; preferences and profiles were NOT written") != NULL, "message states profiles were not written");
    g_fake_rc_restore_fail = false;
}

static void test_relay_cycles_bad_input_refuses_whole_restore(void)
{
    TEST_SECTION("backup relay_cycles -- hardware mismatch / bad values refuse everything, nothing written");
    const char *tails[] = {
        ",\"relay_cycles\":{\"hw_relays\":6,\"c0\":1,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}",
        ",\"relay_cycles\":{\"c0\":1,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}",
        ",\"relay_cycles\":{\"hw_relays\":4,\"c0\":1,\"c1\":1,\"c2\":1,\"c3\":1}",
        ",\"relay_cycles\":{\"hw_relays\":4,\"c0\":-1,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}",
        ",\"relay_cycles\":{\"hw_relays\":4,\"c0\":1.5,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}",
        ",\"relay_cycles\":{\"hw_relays\":4,\"c0\":100000001,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}",
        ",\"relay_cycles\":[1,2,3]",
    };
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        reset_stub_state();
        wp9_fresh_repo_setting();
        memset(g_fake_rc_counts, 0, sizeof(g_fake_rc_counts));
        g_fake_rc_restore_calls = 0;
        char err[160] = "";
        TEST_CHECK(!wp9_import_with(tails[i], err, sizeof(err)), "a bad relay_cycles is refused");
        TEST_CHECK(g_fake_rc_restore_calls == 0, "nothing was restored");
        TEST_CHECK(strstr(err, "relay_cycles") != NULL, "the error names relay_cycles");
    }
}

// ---- witness_offsets (WITNESS_CONE WP8): learned cone offsets, export + import ----
/* Live stamps (what the restored zones mean) + the zones hook report. */
static esp_err_t bi_stamps(const uint32_t m[3])
{
    memcpy(g_bi_live_meaning, m, sizeof(g_bi_live_meaning));
    return witness_offsets_zones_changed(m, 3);
}

static void test_witness_offsets_round_trip_and_absent_preserves(void)
{
    TEST_SECTION("backup witness_offsets -- exported, restored after a reset, absent key preserves");
    reset_stub_state();
    wp9_fresh_repo_setting();
    const uint32_t stamps[3] = { 11u, 22u, 33u };
    TEST_CHECK(bi_stamps(stamps) == ESP_OK, "setup: stamps");
    TEST_CHECK(witness_offsets_set(0, 4.5f, 2) == ESP_OK && witness_offsets_set(2, -12.25f, 7) == ESP_OK,
               "setup: zones 0 and 2 learned");
    TEST_CHECK(run_export() == ESP_OK, "export succeeds");
    TEST_CHECK(strstr(s_export_body, "\"witness_offsets\":[{\"l\":4.5,\"n\":2,\"m\":11},{\"l\":0,\"n\":0,\"m\":0},"
                                     "{\"l\":-12.25,\"n\":7,\"m\":33}]") != NULL,
               "every zone's l, n and meaning stamp are exported, zone order, n 0 = nothing learned");
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the exported document");
    if (saved != NULL) {
        witness_offsets_reset_for_test();
        (void)cfg_fs_delete(WITNESS_OFFSETS_FILE_PATH); // factory reset
        TEST_CHECK(bi_stamps(stamps) == ESP_OK, "stamps again after the reset (same zone meaning)");
        char err[160] = "";
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)), "the exported document imports back");
        float l = 0;
        int n = 0;
        TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.5f && n == 2, "zone 0 restored exactly");
        TEST_CHECK(!witness_offsets_get(1, &l, &n), "zone 1 stays unlearned");
        TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -12.25f && n == 7, "zone 2 restored exactly");
        witness_offsets_reset_for_test(); // read the file back: the restore was persisted
        (void)witness_offsets_store_start();
        TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -12.25f && n == 7, "the restore reached the file");

        // The restored zone 0 means something else (different calibration / TC): its offset is cleared, the
        // others are kept, and the restore still succeeds.
        reset_stub_state();
        wp9_fresh_repo_setting();
        const uint32_t other[3] = { 99u, 22u, 33u };
        TEST_CHECK(bi_stamps(other) == ESP_OK, "restored zones: zone 0 means something else now");
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)), "a stamp mismatch is not an error");
        TEST_CHECK(!witness_offsets_get(0, &l, &n), "zone 0 offset cleared (meaning differs)");
        TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -12.25f && n == 7, "zone 2 kept (meaning matches)");
        free(saved);
    }
    // An old backup (no "m"): every offset is cleared.
    reset_stub_state();
    wp9_fresh_repo_setting();
    TEST_CHECK(bi_stamps(stamps) == ESP_OK, "stamps known");
    char err[160] = "";
    TEST_CHECK(wp9_import_with(",\"witness_offsets\":[{\"l\":4.5,\"n\":2},{\"l\":1,\"n\":1}]", err, sizeof(err)),
               "an old backup without stamps imports");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n) && !witness_offsets_get(1, &l, &n), "no stamp => offsets cleared");
    // Absent key (older backup): live offsets untouched.
    reset_stub_state();
    wp9_fresh_repo_setting();
    TEST_CHECK(bi_stamps(stamps) == ESP_OK && witness_offsets_set(1, 3.0f, 1) == ESP_OK, "setup: live offset");
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "a body without witness_offsets imports");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 3.0f && n == 1, "absent key preserves the live offset");
}

static void test_witness_offsets_bad_input_refuses_whole_restore(void)
{
    TEST_SECTION("backup witness_offsets -- an out-of-range or malformed array refuses the whole restore");
    static const char *tails[] = {
        ",\"witness_offsets\":{\"l\":1,\"n\":1}",
        ",\"witness_offsets\":[{\"l\":50.5,\"n\":1}]",
        ",\"witness_offsets\":[{\"l\":-51,\"n\":1}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":-1}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1.5}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":10001}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1e300}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":-1e300}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1,\"m\":-1}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1,\"m\":4294967296}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1,\"m\":1e300}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1,\"m\":1.5}]",
        ",\"witness_offsets\":[{\"l\":2,\"n\":0}]",
        ",\"witness_offsets\":[{\"l\":1}]",
        ",\"witness_offsets\":[{\"n\":1}]",
        ",\"witness_offsets\":[{\"l\":1,\"n\":1},{\"l\":1,\"n\":1},{\"l\":1,\"n\":1},{\"l\":1,\"n\":1}]",
        ",\"witness_offsets\":[1]",
    };
    const uint32_t stamps[3] = { 11u, 22u, 33u };
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++) {
        reset_stub_state();
        wp9_fresh_repo_setting();
        TEST_CHECK(bi_stamps(stamps) == ESP_OK && witness_offsets_set(0, 9.0f, 1) == ESP_OK, "setup: a live offset");
        char err[160] = "";
        TEST_CHECK(!wp9_import_with(tails[i], err, sizeof(err)), "a bad witness_offsets is refused");
        TEST_CHECK(strstr(err, "witness offset") != NULL, "the error names the witness offsets in words");
        float l = 0;
        int n = 0;
        TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 9.0f && n == 1, "the live offset was not touched");
    }
    // The hard limit itself is accepted.
    reset_stub_state();
    wp9_fresh_repo_setting();
    TEST_CHECK(bi_stamps(stamps) == ESP_OK, "stamps known");
    char err[160] = "";
    TEST_CHECK(wp9_import_with(",\"witness_offsets\":[{\"l\":-50,\"n\":1},{\"l\":50,\"n\":10000}]", err, sizeof(err)),
               "+-50 C and n 10000 are accepted");
}

/* WEBUNIT-2: the restore refusals a person reads on the restore page: words, and the user's unit, through the whole restore job. */
static const char *restore_page_text(const char *body, bool fahrenheit)
{
    const unit_pref_t unit0 = unit_pref_get();
    (void)unit_pref_set(fahrenheit ? UNIT_PREF_FAHRENHEIT : UNIT_PREF_CELSIUS);
    reset_stub_state();
    wp9_fresh_repo_setting();
    s_send_last_body[0] = '\0';
    run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
    (void)unit_pref_set(unit0);
    return s_send_last_body;
}

static void test_restore_texts_in_words_and_the_users_unit(void)
{
    TEST_SECTION("backup restore page -- WEBUNIT-2: refusal texts in words, temperatures in F and C, no marker byte");
    char body[900];
    const char *t;
    snprintf(body, sizeof(body), "%s,\"witness_offsets\":[{\"l\":51,\"n\":1}]}", WP9_BODY_HEAD);
    t = restore_page_text(body, true);
    TEST_CHECK(strstr(t, "witness offset of zone 1: the offset must be within 90F either way") != NULL && strchr(t, '\x02') == NULL && strstr(t, "witness_offsets") == NULL,
               "F: the witness offset limit 50 C reads 90F (a difference), words, no marker");
    t = restore_page_text(body, false);
    TEST_CHECK(strstr(t, "the offset must be within 50C either way") != NULL && strchr(t, '\x02') == NULL, "C: 50C");
    snprintf(body, sizeof(body), "%s,\"cooling_safe_open_dc\":5000}", WP9_BODY_HEAD);
    t = restore_page_text(body, true);
    TEST_CHECK(strstr(t, "the safe opening temperature must be between 100.0F and 300.0F") != NULL && strchr(t, '\x01') == NULL && strstr(t, "cooling_safe_open_dc") == NULL,
               "F: the safe opening range 37.8..148.9 C reads 100.0F and 300.0F");
    t = restore_page_text(body, false);
    TEST_CHECK(strstr(t, "the safe opening temperature must be between 37.8C and 148.9C") != NULL && strchr(t, '\x01') == NULL, "C: 37.8C and 148.9C");
    static const struct { const char *tail; const char *want; } k_cases[] = {
        { "\"profiles\":[{\"id\":0,\"name\":\"P\",\"zone_mask\":1,\"segments\":[{\"target_c\":99999,\"ramp_c_per_hr\":50,\"dwell_min\":30}]}],\"zones\":[]",
          "segment 1: target temperature is missing or out of range" },
        { "\"profiles\":[{\"id\":0,\"name\":\"P\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":99999,\"dwell_min\":30}]}],\"zones\":[]",
          "segment 1: ramp rate is missing or out of range" },
        { "\"profiles\":[{\"id\":0,\"name\":\"P\",\"zone_mask\":1,\"segments\":[{\"target_c\":100,\"ramp_c_per_hr\":50,\"dwell_min\":99999}]}],\"zones\":[]",
          "segment 1: hold time is missing or out of range" },
        { "\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_temp_c\":3000,\"min_temp_c\":-20}]",
          "Max temp or Min temp is out of range" },
        { "\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"max_temp_c\":1300}]",
          "Max temp and Min temp must both be given" },
        { "\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"model_fit_temp_c\":500,\"model_fit_ambient_c\":5000}]",
          "the model fit temperature or ambient temperature is out of range" },
        { "\"profiles\":[],\"zones\":[{\"index\":0,\"pid_kp\":1,\"pid_ki\":0,\"pid_kd\":0,\"model_fit_temp_c\":500}]",
          "the model fit temperature and ambient temperature must both be given" },
    };
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        snprintf(body, sizeof(body), "{\"kind\":\"kilnctl_backup\",\"version\":5,\"thermo_count\":3,\"relay_count\":4,%s}", k_cases[i].tail);
        for (int f = 1; f >= 0; f--) {
            t = restore_page_text(body, f != 0);
            TEST_CHECK(strstr(t, k_cases[i].want) != NULL && strchr(t, '\x01') == NULL && strchr(t, '\x02') == NULL &&
                           strstr(t, "_c") == NULL,
                       f ? "F: restore text in words, no field name, no marker" : "C: restore text in words, no field name, no marker");
        }
    }
}

static void test_witness_offsets_unwritable_store_refuses_whole_restore(void)
{
    // WP8b M2: the name is historical. A bad/unreadable witness_off.bin is treated as empty and overwritten by the import;
    // it must never refuse the restore.
    TEST_SECTION("backup witness_offsets -- an unusable witness_off.bin does NOT block the restore and is overwritten");
    reset_stub_state();
    wp9_fresh_repo_setting();
    const uint32_t stamps[3] = { 11u, 22u, 33u };
    TEST_CHECK(bi_stamps(stamps) == ESP_OK, "stamps known");
    const uint8_t junk[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    TEST_CHECK(cfg_fs_write_atomic(WITNESS_OFFSETS_FILE_PATH, junk, sizeof(junk)) == ESP_OK, "setup: unusable file");
    witness_offsets_reset_for_test(); // forget RAM: the junk file is read as bad on first use
    TEST_CHECK(bi_stamps(stamps) == ESP_OK, "stamps known again");
    memset(g_fake_rc_counts, 0, sizeof(g_fake_rc_counts));
    g_fake_rc_restore_calls = 0;
    char err[160] = "";
    TEST_CHECK(wp9_import_with(",\"relay_cycles\":{\"hw_relays\":4,\"c0\":7,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}"
                               ",\"witness_offsets\":[{\"l\":1,\"n\":1,\"m\":11}]",
                               err, sizeof(err)),
               "the restore succeeds");
    TEST_CHECK(g_fake_rc_restore_calls == 1, "relay_cycles (and everything else) was restored");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 1.0f && n == 1, "the offset was restored over the bad file");
    witness_offsets_reset_for_test();
    TEST_CHECK(bi_stamps(stamps) == ESP_OK && witness_offsets_store_start() == ESP_OK && witness_offsets_get(0, &l, &n),
               "the bad file was overwritten with a good one");
}

static void test_witness_offsets_unreadable_store_skips_without_refusing(void)
{
    // WP8b M2: a store that cannot persist right now (a read error on the file, below the retry count) never refuses the
    // restore: the offsets are skipped with a warning, everything else is restored.
    TEST_SECTION("backup witness_offsets -- a store that cannot persist right now is skipped, the restore still succeeds");
    reset_stub_state();
    wp9_fresh_repo_setting();
    const uint32_t stamps[3] = { 11u, 22u, 33u };
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", BI_SCRATCH_BASE, WITNESS_OFFSETS_FILE_PATH);
    (void)cfg_fs_delete(WITNESS_OFFSETS_FILE_PATH);
    BI_MKDIR(path); // opening a directory as the file fails with something other than NOT_FOUND
    witness_offsets_reset_for_test();
    TEST_CHECK(bi_stamps(stamps) == ESP_OK, "stamps known");
    memset(g_fake_rc_counts, 0, sizeof(g_fake_rc_counts));
    g_fake_rc_restore_calls = 0;
    char err[160] = "";
    TEST_CHECK(wp9_import_with(",\"relay_cycles\":{\"hw_relays\":4,\"c0\":7,\"c1\":1,\"c2\":1,\"c3\":1,\"c4\":1}"
                               ",\"witness_offsets\":[{\"l\":1,\"n\":1,\"m\":11}]",
                               err, sizeof(err)),
               "the restore succeeds although witness_offsets could not be saved");
    TEST_CHECK(g_fake_rc_restore_calls == 1, "everything else was restored");
    BI_RMDIR(path);
    witness_offsets_reset_for_test();
}

// ---- operator preferences (backup gaps 1+2): unit, ramp_assist, display_power, hidden profiles, tz, relay_names ----
static const char *PF_FULL =
    ",\"unit\":1,\"ramp_assist\":false,\"ramp_assist_stretch_max_pct\":200,\"display_power\":{\"brightness_percent\":40,\"timeout_setting\":2,"
    "\"keep_on_while_firing\":true,\"display_on_error\":true},\"hidden_builtin_profiles\":[128,130],"
    "\"tz\":\"EST5EDT,M3.2.0,M11.1.0\",\"relay_names\":[{\"relay\":1,\"name\":\"Vent \\\"fan\\\"\",\"type\":4},"
    "{\"relay\":3,\"name\":\"Lamp\",\"type\":5}]";

static void test_prefs_import_applies_each_key(void)
{
    TEST_SECTION("backup_import_apply -- every operator preference key is applied through its setter");
    reset_stub_state();
    pf_reset();
    char err[200] = "";
    TEST_CHECK(wp9_import_with(PF_FULL, err, sizeof(err)), "a document with all six preference keys imports");
    TEST_CHECK(unit_pref_get() == UNIT_PREF_FAHRENHEIT, "unit applied");
    TEST_CHECK(!ramp_assist_cfg_enabled(), "ramp_assist applied");
    TEST_CHECK(ramp_assist_cfg_stretch_max_pct() == 200, "ramp_assist_stretch_max_pct applied");
    TEST_CHECK(display_power_cfg_brightness_percent() == 40 && display_power_cfg_timeout_setting() == DISPLAY_TIMEOUT_10_MIN &&
                   display_power_cfg_keep_on_while_firing() && display_power_cfg_display_on_error(),
               "display_power applied");
    TEST_CHECK(g_pf_hidden[0] && !g_pf_hidden[1] && g_pf_hidden[2], "hidden_builtin_profiles applied as a full set");
    TEST_CHECK(strcmp(g_pf_tz, "EST5EDT,M3.2.0,M11.1.0") == 0, "tz applied");
    TEST_CHECK(strcmp(g_pf_rname[0], "Vent \"fan\"") == 0 && g_pf_rtype[0] == 4, "relay 1 name (escaped quotes) and type");
    TEST_CHECK(strcmp(g_pf_rname[2], "Lamp") == 0 && g_pf_rtype[2] == 5 && g_pf_rname[1][0] == '\0',
               "relay 3 applied, unnamed relay 2 untouched");
}

/* COOLING (owner 2026-12-26): the safe opening temperature travels in the backup as "cooling_safe_open_dc" (tenths of a degree C). */
static void test_prefs_cooling_safe_open_round_trip(void)
{
    TEST_SECTION("backup -- cooling_safe_open_dc: export carries it, import applies it, absent keeps it, out of range refuses");
    reset_stub_state();
    pf_reset();
    char err[200] = "";
    TEST_CHECK(cooling_cfg_safe_open_dc() == 933, "default 200 F");
    TEST_CHECK(run_export() == ESP_OK && s_export_body != NULL && strstr(s_export_body, "\"cooling_safe_open_dc\":933") != NULL,
               "export carries the default as tenths of a degree C");
    TEST_CHECK(wp9_import_with(",\"cooling_safe_open_dc\":1000", err, sizeof(err)), "a valid value imports");
    TEST_CHECK(cooling_cfg_safe_open_dc() == 1000, "imported value is live");
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, "\"cooling_safe_open_dc\":1000") != NULL, "export now carries the changed value");
    TEST_CHECK(wp9_import_with("", err, sizeof(err)) && cooling_cfg_safe_open_dc() == 1000, "absent key keeps the live value");
    TEST_CHECK(wp9_import_with(",\"cooling_safe_open_dc\":378", err, sizeof(err)) && cooling_cfg_safe_open_dc() == 378, "100 F edge imports");
    TEST_CHECK(wp9_import_with(",\"cooling_safe_open_dc\":1489", err, sizeof(err)) && cooling_cfg_safe_open_dc() == 1489, "300 F edge imports");
    static const char *bad[] = { ",\"cooling_safe_open_dc\":377", ",\"cooling_safe_open_dc\":1490", ",\"cooling_safe_open_dc\":0",
                                 ",\"cooling_safe_open_dc\":\"933\"", ",\"cooling_safe_open_dc\":93.3x" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_CHECK(!wp9_import_with(bad[i], err, sizeof(err)) && err[0] != '\0', "an out of range or malformed value refuses the restore");
        TEST_CHECK(cooling_cfg_safe_open_dc() == 1489, "a refused restore changed nothing");
    }
}

/* TIMELIMIT (owner 2026-12-31): the longest firing travels in the backup as "firing_limit_h" (whole hours 1..168). */
static void test_prefs_firing_limit_round_trip(void)
{
    TEST_SECTION("backup -- firing_limit_h: export carries it, import applies it, absent keeps it, out of range refuses");
    reset_stub_state();
    pf_reset();
    char err[200] = "";
    TEST_CHECK(cooling_cfg_firing_limit_h() == 36, "default 36 h");
    TEST_CHECK(run_export() == ESP_OK && s_export_body != NULL && strstr(s_export_body, "\"firing_limit_h\":36") != NULL, "export carries the default");
    TEST_CHECK(wp9_import_with(",\"firing_limit_h\":72", err, sizeof(err)), "a valid value imports");
    TEST_CHECK(cooling_cfg_firing_limit_h() == 72, "imported value is live");
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, "\"firing_limit_h\":72") != NULL, "export now carries the changed value (the round trip)");
    TEST_CHECK(wp9_import_with("", err, sizeof(err)) && cooling_cfg_firing_limit_h() == 72, "an older backup without the key keeps the live value");
    TEST_CHECK(wp9_import_with(",\"firing_limit_h\":1", err, sizeof(err)) && cooling_cfg_firing_limit_h() == 1, "1 h edge imports");
    TEST_CHECK(wp9_import_with(",\"firing_limit_h\":168", err, sizeof(err)) && cooling_cfg_firing_limit_h() == 168, "168 h edge imports");
    static const char *bad[] = { ",\"firing_limit_h\":0", ",\"firing_limit_h\":169", ",\"firing_limit_h\":\"36\"", ",\"firing_limit_h\":36.5", ",\"firing_limit_h\":-1" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_CHECK(!wp9_import_with(bad[i], err, sizeof(err)) && err[0] != '\0', "an out of range or malformed value refuses the restore");
        TEST_CHECK(cooling_cfg_firing_limit_h() == 168, "a refused restore changed nothing");
    }
}

static void test_prefs_hidden_past_eighth_builtin(void)
{
    TEST_SECTION("backup_import_apply -- hiding the 9th and 28th builtin imports and commits those bits");
    reset_stub_state();
    pf_reset();
    char err[200] = "";
    TEST_CHECK(wp9_import_with(",\"hidden_builtin_profiles\":[136,155]", err, sizeof(err)), "ids past the 8th builtin import");
    TEST_CHECK(g_pf_hidden[8] && g_pf_hidden[27] && !g_pf_hidden[0] && !g_pf_hidden[9], "bits 8 and 27 committed only");
    TEST_CHECK(!wp9_import_with(",\"hidden_builtin_profiles\":[156]", err, sizeof(err)), "id past the catalogue still refused");
}

static void test_prefs_absent_keys_preserve(void)
{
    TEST_SECTION("backup_import_apply -- absent preference keys preserve the live values");
    reset_stub_state();
    pf_reset();
    char err[200] = "";
    (void)unit_pref_set(UNIT_PREF_FAHRENHEIT); (void)ramp_assist_cfg_set_all(false, 175);
    (void)display_power_cfg_set(55, DISPLAY_TIMEOUT_NEVER, false, false); g_pf_hidden[1] = true;
    strcpy(g_pf_tz, "JST-9"); strcpy(g_pf_rname[1], "Keep"); g_pf_rtype[1] = RELAY_DEVICE_TYPE_OUTLET;
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "a document with none of the keys imports");
    TEST_CHECK(unit_pref_get() == UNIT_PREF_FAHRENHEIT && !ramp_assist_cfg_enabled() &&
                   ramp_assist_cfg_stretch_max_pct() == 175 && display_power_cfg_brightness_percent() == 55 && g_pf_hidden[1] &&
                   strcmp(g_pf_tz, "JST-9") == 0 && strcmp(g_pf_rname[1], "Keep") == 0 &&
                   g_pf_rtype[1] == RELAY_DEVICE_TYPE_OUTLET,
               "all six values unchanged");
}

static void test_prefs_invalid_refuses_whole_restore(void)
{
    TEST_SECTION("backup_import_apply -- an invalid preference (incl. relay_names) refuses the whole restore");
    static const char *bad[] = {
        ",\"unit\":2",
        ",\"unit\":\"C\"",
        ",\"ramp_assist\":1",
        ",\"ramp_assist_stretch_max_pct\":301",
        ",\"ramp_assist_stretch_max_pct\":-1",
        ",\"ramp_assist_stretch_max_pct\":\"100\"",
        ",\"display_power\":{\"brightness_percent\":101,\"timeout_setting\":0,\"keep_on_while_firing\":true,\"display_on_error\":true}",
        ",\"display_power\":{\"brightness_percent\":50,\"timeout_setting\":99,\"keep_on_while_firing\":true,\"display_on_error\":true}",
        ",\"display_power\":{\"brightness_percent\":50}",
        ",\"hidden_builtin_profiles\":[5]",
        ",\"hidden_builtin_profiles\":3",
        ",\"tz\":\"\"",
        ",\"tz\":5",
        ",\"relay_names\":[{\"relay\":1,\"name\":\"0123456789abcdef\"}]",
        ",\"relay_names\":[{\"relay\":1,\"name\":5}]",
        ",\"relay_names\":[{\"relay\":5,\"name\":\"x\"}]",
        ",\"relay_names\":[{\"relay\":1,\"name\":\"a\"},{\"relay\":1,\"name\":\"b\"}]",
        ",\"relay_names\":[{\"relay\":1,\"name\":\"a\",\"type\":99}]",
        ",\"relay_names\":[{\"relay\":1}]",
        ",\"relay_names\":[{\"relay\":1,\"name\":\"ok\"}],\"unit\":9",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        reset_stub_state();
        pf_reset();
        char err[200] = "";
        bool ramp0 = ramp_assist_cfg_enabled();
        uint16_t pct0 = ramp_assist_cfg_stretch_max_pct();
        unit_pref_t unit0 = unit_pref_get();
        bool ok = wp9_import_with(bad[i], err, sizeof(err));
        TEST_CHECK(!ok && err[0] != '\0', "invalid preference refused with a message");
        TEST_CHECK(unit_pref_get() == unit0 && g_pf_rname[0][0] == '\0' && !g_pf_hidden[0] &&
                       ramp_assist_cfg_enabled() == ramp0 && ramp_assist_cfg_stretch_max_pct() == pct0,
                   "nothing was written");
    }
}

static void test_kiln_size_backup(void)
{
    TEST_SECTION("backup_import_apply / export -- kiln_volume_l: set, absent preserves, invalid refuses the whole restore, exact round trip");
    char err[200] = "";
    reset_stub_state();
    pf_reset();
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start(); /* set() refuses before start */
    s_stub_kiln_volume_dl = 0;
    TEST_CHECK(wp9_import_with(",\"kiln_volume_l\":197.5", err, sizeof(err)) && s_stub_kiln_volume_dl == 1975,
               "kiln_volume_l 197.5 stores 1975 tenths of a liter");
    TEST_CHECK(wp9_import_with("", err, sizeof(err)) && s_stub_kiln_volume_dl == 1975,
               "a backup without the key (any older backup) leaves the size as it was; on a fresh board that is unknown");
    TEST_CHECK(wp9_import_with(",\"kiln_volume_l\":0", err, sizeof(err)) && s_stub_kiln_volume_dl == 0, "0 clears the size");
    static const char *bad[] = { ",\"kiln_volume_l\":5000.5", ",\"kiln_volume_l\":-1", ",\"kiln_volume_l\":0.5", ",\"kiln_volume_l\":0.97",
                                 ",\"kiln_volume_l\":\"197\"" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        reset_stub_state();
        pf_reset();
        s_stub_kiln_volume_dl = 1234;
        err[0] = '\0';
        TEST_CHECK(!wp9_import_with(bad[i], err, sizeof(err)) && err[0] != '\0', "an invalid kiln_volume_l refuses the restore with a message");
        TEST_CHECK(s_stub_kiln_volume_dl == 1234, "and nothing was written");
    }
    reset_stub_state();
    pf_reset();
    s_stub_kiln_volume_dl = 1970;
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, ",\"kiln_volume_l\":197.0") != NULL, "export carries the size");
    s_stub_kiln_volume_dl = 12345;
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, ",\"kiln_volume_l\":1234.5") != NULL, "export keeps the tenth exactly");
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the document");
    if (saved != NULL) {
        s_stub_kiln_volume_dl = 0;
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)) && s_stub_kiln_volume_dl == 12345, "the exported document restores the same size");
        TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, ",\"kiln_volume_l\":1234.5") != NULL, "and re-exports byte-identical for this field");
        free(saved);
    }
}

static void test_board_wide_settings_backup(void)
{
    TEST_SECTION("backup_import_apply / export -- max_simultaneous_relays, continue_on_zone_trip, pc_link_abort_silence_ms (BACKUP-GAPS F2)");
    char err[200] = "";
    reset_stub_state();
    pf_reset();
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
    g_stub_max_simultaneous_relays = 2;
    g_stub_continue_on_zone_trip = true;
    g_stub_pc_link_silence_ms = 12345.5f;
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, "\"max_simultaneous_relays\":2") != NULL &&
                   strstr(s_export_body, "\"continue_on_zone_trip\":1") != NULL &&
                   strstr(s_export_body, "\"pc_link_abort_silence_ms\":12345.5") != NULL,
               "export carries all three");
    g_stub_max_simultaneous_relays = 0;
    g_stub_continue_on_zone_trip = false;
    g_stub_pc_link_silence_ms = 0.0f;
    TEST_CHECK(wp9_import_with(",\"max_simultaneous_relays\":3,\"continue_on_zone_trip\":1,\"pc_link_abort_silence_ms\":20000", err, sizeof(err)) &&
                   g_stub_max_simultaneous_relays == 3 && g_stub_continue_on_zone_trip && g_stub_pc_link_silence_ms == 20000.0f,
               "a file with the keys sets them");
    /* An older file: the present values stay, and the answer names what the file lacked. */
    kiln_cfg_plan_t plan;
    bool partial = false;
    TEST_CHECK(wp9_apply_full("", KILN_CFG_RESTORE_MERGE, false, -1, &plan, &partial, err, sizeof(err)) &&
                   g_stub_max_simultaneous_relays == 3 && g_stub_continue_on_zone_trip && g_stub_pc_link_silence_ms == 20000.0f,
               "an older file leaves all three as they were (never 0)");
    TEST_CHECK(wp9_plan_has(&plan, "does not contain max simultaneous relays, continue on zone trip, PC link silence time"),
               "and the answer names the three settings the file did not contain");
    TEST_CHECK(wp9_apply_full(",\"max_simultaneous_relays\":1", KILN_CFG_RESTORE_MERGE, false, -1, &plan, &partial, err, sizeof(err)) &&
                   g_stub_max_simultaneous_relays == 1 && g_stub_continue_on_zone_trip && g_stub_pc_link_silence_ms == 20000.0f &&
                   wp9_plan_has(&plan, "does not contain continue on zone trip, PC link silence time") &&
                   !wp9_plan_has(&plan, "does not contain max"),
               "a partial file sets only what it has and names only what it lacks");
    static const char *bad[] = {",\"max_simultaneous_relays\":9", ",\"max_simultaneous_relays\":1.5", ",\"continue_on_zone_trip\":2",
                                ",\"pc_link_abort_silence_ms\":-1", ",\"pc_link_abort_silence_ms\":\"5\""};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        err[0] = '\0';
        TEST_CHECK(!wp9_import_with(bad[i], err, sizeof(err)) && err[0] != '\0', "an invalid value refuses the restore with a message");
        TEST_CHECK(g_stub_max_simultaneous_relays == 1 && g_stub_pc_link_silence_ms == 20000.0f, "and nothing was written");
    }
}

static void test_favorites_backup(void)
{
    TEST_SECTION("backup_import_apply / export -- favorite_profiles (BACKUP-GAPS F6)");
    char err[200] = "";
    reset_stub_state();
    pf_reset();
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
    memset(&s_fav_user_stub, 0, sizeof(s_fav_user_stub));
    s_fav_builtin_stub = 0;
    profiles_slot_bitmap_set(&s_fav_user_stub, 2);
    profiles_slot_bitmap_set(&s_fav_user_stub, 40);
    s_fav_builtin_stub = 0x5u;
    TEST_CHECK(run_export() == ESP_OK && strstr(s_export_body, "\"favorite_profiles\":[2,40,128,130]") != NULL, "export lists user slots then built-ins");
    /* An older file: the board's favourites stay. */
    s_fav_set_masks_calls = 0;
    TEST_CHECK(wp9_import_with("", err, sizeof(err)) && s_fav_set_masks_calls == 0 && profiles_favorites_is(2) && profiles_favorites_is(130),
               "a file without the key leaves the favourites alone");
    /* The file's set wins, for slots that exist after the restore. */
    memset(&s_profile_present, 0, sizeof(s_profile_present));
    s_profile_present[7] = true;
    TEST_CHECK(wp9_import_with(",\"favorite_profiles\":[7,9,129]", err, sizeof(err)) && s_fav_set_masks_calls == 1 &&
                   profiles_favorites_is(7) && !profiles_favorites_is(9) && !profiles_favorites_is(2) && profiles_favorites_is(129) &&
                   !profiles_favorites_is(128) && !profiles_favorites_is(130),
               "the file's favourites replace the board's, and a slot with no profile is not a favourite");
    static const char *bad[] = {",\"favorite_profiles\":5", ",\"favorite_profiles\":[\"x\"]", ",\"favorite_profiles\":[1.5]"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s_fav_set_masks_calls = 0;
        err[0] = '\0';
        TEST_CHECK(!wp9_import_with(bad[i], err, sizeof(err)) && err[0] != '\0' && s_fav_set_masks_calls == 0, "a malformed list refuses the restore, nothing written");
    }
    /* A favourite this firmware does not know (a built-in of another version, id 200) is left out and named; the rest is restored. */
    char body[800];
    snprintf(body, sizeof(body), "%s,\"favorite_profiles\":[7,200,129]}", WP9_BODY_HEAD);
    s_send_last_body[0] = '\0';
    s_fav_set_masks_calls = 0;
    run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
    TEST_CHECK(strstr(s_send_last_body, "\"ok\":true") != NULL && s_fav_set_masks_calls == 1 && profiles_favorites_is(7) && profiles_favorites_is(129),
               "an unknown favourite id does not refuse the file; the others are restored");
    TEST_CHECK(strstr(s_send_last_body, "this firmware has no profile with id 200") != NULL, "the left-out favourite is named in the answer");
    /* A failed write of the marks is a warning; the steps before it landed and the answer says so. */
    snprintf(body, sizeof(body), "%s%s,\"favorite_profiles\":[7]}", WP9_BODY_HEAD, RC_OK);
    s_send_last_body[0] = '\0';
    s_fav_set_masks_fail = true;
    run_backup_import_job_with_body_mode(body, KILN_CFG_RESTORE_MERGE);
    s_fav_set_masks_fail = false;
    TEST_CHECK(strstr(s_send_last_body, "\"ok\":true") != NULL && strstr(s_send_last_body, "favourite marks could not be saved") != NULL,
               "a failed favourites write is a warning, not a refusal or a partial write");
    memset(&s_fav_user_stub, 0, sizeof(s_fav_user_stub));
    s_fav_builtin_stub = 0;
}

static void test_f3_full_board_export_fits_the_import_limit(void)
{
    TEST_SECTION("backup export of a full board (100 profiles of 12 segments and 8 on/off rules, 10 kiln configurations) fits BACKUP_BODY_MAX and imports (BACKUP-GAPS F3)");
    reset_stub_state();
    pf_reset();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: kiln_nvs partition is up");
    for (unsigned id = 0; id < PROFILES_MAX_COUNT; id++) {
        profile_t *p = &s_profile_slots[id];
        memset(p, 0, sizeof(*p));
        snprintf(p->name, sizeof(p->name), "Full pr %03u", id);
        p->zone_mask = 7;
        p->segment_count = PROFILE_MAX_SEGMENTS;
        for (unsigned i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
            p->segments[i].target_c = 1299.123f;
            p->segments[i].ramp_c_per_hr = 99.123f;
            p->segments[i].dwell_min = 599;
        }
        p->on_off_rule_count = PROFILE_MAX_ON_OFF_RULES;
        for (unsigned r = 0; r < PROFILE_MAX_ON_OFF_RULES; r++) {
            p->on_off_rules[r].zone_index = 0;
            p->on_off_rules[r].segment_index = (uint8_t)r;
            p->on_off_rules[r].enable = 1;
            p->on_off_rules[r].phase_mask = 3;
            p->on_off_rules[r].direction_mask = 7;
            p->on_off_rules[r].temp_source = 1;
            p->on_off_rules[r].temp_cmp = 2;
            p->on_off_rules[r].temp_threshold_c = 1299.123f;
            p->on_off_rules[r].time_start_s = 100;
            p->on_off_rules[r].time_stop_s = 65535;
            p->on_off_rules[r].invert = 1;
        }
        s_profile_present[id] = true;
    }
    char reason[160] = {0};
    char err[300] = "";
    int32_t ids[KILN_CFG_MAX_COUNT];
    test_stub_kiln_cfg_export_content_clear_zones();
    test_stub_kiln_cfg_export_content_ensure_zone();
    for (unsigned c = 0; c < KILN_CFG_MAX_COUNT; c++) {
        char nm[KILN_CFG_NAME_MAX_LEN + 1];
        snprintf(nm, sizeof(nm), "Full board kiln %02u", c);
        test_stub_kiln_cfg_export_content_set_tuning_seq(0, 100u + c);
        ids[c] = -1;
        TEST_CHECK(kiln_cfg_store_save_current(nm, -1, &ids[c], reason, sizeof(reason)), "setup: kiln configuration saved");
    }
    TEST_CHECK(run_export() == ESP_OK && s_export_body != NULL, "export of the full board succeeds");
    printf("F3: full-board export is %u bytes (BACKUP_BODY_MAX %u)\n", (unsigned)s_export_len, (unsigned)BACKUP_BODY_MAX);
    TEST_CHECK(s_export_len > 131072u, "the full board is larger than the old limit (131072), so the old limit really refused it");
    TEST_CHECK(s_export_len <= BACKUP_BODY_MAX, "the full board export fits the import limit");
    char *saved = s_export_body != NULL ? strdup(s_export_body) : NULL;
    if (saved != NULL) {
        const unsigned yields_before = g_stub_vtaskdelay_calls;
        bool f3_ok = test_backup_import_apply(saved, err, sizeof(err));
        if (!f3_ok) printf("    F3 refusal: %s\n", err);
        TEST_CHECK(f3_ok, "the board's own export imports");
        TEST_CHECK(g_stub_vtaskdelay_calls - yields_before >= 3u * PROFILES_MAX_COUNT, "the restore yields once for each of the 100 profiles in the precheck, in the validation and in the commit (5 s task watchdog)");
        /* A file with thousands of top-level keys is refused at once (the duplicate-key test is quadratic in them). */
        char *many = (char *)malloc(64 * 1024);
        if (many != NULL) {
            size_t n = 0;
            n += (size_t)snprintf(many + n, 64 * 1024 - n, "{\"kind\":\"kilnctl_backup\",\"version\":5");
            for (unsigned k = 0; k < 500; k++) n += (size_t)snprintf(many + n, 64 * 1024 - n, ",\"x%u\":1", k);
            snprintf(many + n, 64 * 1024 - n, "}");
            err[0] = '\0';
            TEST_CHECK(!test_backup_import_apply(many, err, sizeof(err)) && strstr(err, "too many top-level entries") != NULL,
                       "a file with 500 top-level keys is refused before anything is read");
            free(many);
        }
        free(saved);
    }
    for (unsigned c = 0; c < KILN_CFG_MAX_COUNT; c++) {
        if (ids[c] >= 0) (void)kiln_cfg_store_delete(ids[c], true, reason, sizeof(reason));
    }
    test_stub_kiln_cfg_export_content_reset();
    test_stub_kiln_cfg_export_content_ensure_zone();
    reset_stub_state();
}

static void test_prefs_export_round_trip(void)
{
    TEST_SECTION("backup_export_get_handler -- the six preference keys round-trip export, import, export");
    reset_stub_state();
    pf_reset();
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start(); /* set() refuses before start */
    char err[200] = "";
    TEST_CHECK(wp9_import_with(PF_FULL, err, sizeof(err)), "seed all preferences");
    TEST_CHECK(run_export() == ESP_OK, "export succeeds");
    const char *u = strstr(s_export_body, "\"unit\":1,\"ramp_assist\":false,\"ramp_assist_stretch_max_pct\":200,\"display_power\":{");
    TEST_CHECK(u != NULL && strstr(u, "\"hidden_builtin_profiles\":[128,130]") != NULL &&
                   strstr(u, "\"tz\":\"EST5EDT,M3.2.0,M11.1.0\"") != NULL &&
                   strstr(u, "\"relay_names\":[{\"relay\":1,\"name\":\"Vent \\\"fan\\\"\",\"type\":4}") != NULL,
               "exported keys carry the seeded values");
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the document");
    if (saved != NULL) {
        char first[900] = "", second[900] = "";
        const char *a = strstr(saved, "\"unit\":");
        snprintf(first, sizeof(first), "%.*s", (int)sizeof(first) - 1, a ? a : "");
        pf_reset();
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)), "the exported document imports back");
        TEST_CHECK(run_export() == ESP_OK, "re-export succeeds");
        a = strstr(s_export_body, "\"unit\":");
        snprintf(second, sizeof(second), "%.*s", (int)sizeof(second) - 1, a ? a : "");
        TEST_CHECK(first[0] != '\0' && strcmp(first, second) == 0, "preference keys byte-identical after the round trip");
        free(saved);
    }
    pf_reset();
}

static void test_prefs_hidden_catalogue_overflow_refused_before_writes(void)
{
    TEST_SECTION("backup_import_apply -- builtin catalogue wider than the hidden mask refuses before any write");
    reset_stub_state();
    pf_reset();
    char err[200] = "";
    (void)unit_pref_set(UNIT_PREF_FAHRENHEIT);
    g_pf_hidden[1] = true;
    strcpy(g_pf_tz, "JST-9");
    unit_pref_t unit0 = unit_pref_get();
    bool hidden0[32];
    memcpy(hidden0, g_pf_hidden, sizeof(hidden0));
    char tz0[sizeof(g_pf_tz)];
    memcpy(tz0, g_pf_tz, sizeof(tz0));
    g_test_builtin_count = 33;
    bool ok = wp9_import_with(",\"unit\":0,\"hidden_builtin_profiles\":[128],\"tz\":\"UTC0\"", err, sizeof(err));
    g_test_builtin_count = 28;
    TEST_CHECK(!ok, "oversized catalogue with hidden data is refused");
    TEST_CHECK(unit_pref_get() == unit0 && memcmp(hidden0, g_pf_hidden, sizeof(hidden0)) == 0 &&
                   memcmp(tz0, g_pf_tz, sizeof(tz0)) == 0,
               "prefs byte-identical to before (nothing written)");
}

static void test_prefs_commit_failure_is_partial_write_profiles_untouched(void)
{
    TEST_SECTION("backup_import_apply -- a preference setter failing at commit time is a 500 partial write, "
                 "profiles untouched (HOST_TEST_GAP_AUDIT gap 6)");
    static const struct { const char *tail; bool *flag; const char *what; } cases[] = {
        { ",\"tz\":\"EST5EDT,M3.2.0,M11.1.0\"", &g_pf_fail_tz, "tz" },
        { ",\"hidden_builtin_profiles\":[128]", &g_pf_fail_hidden, "hidden profiles" },
        { ",\"relay_names\":[{\"relay\":1,\"name\":\"Vent\"}]", &g_pf_fail_relay_name, "relay name" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_stub_state();
        pf_reset();
        kiln_cfg_plan_t plan;
        bool partial = false;
        char err[200] = "";
        *cases[i].flag = true;
        bool ok = wp9_apply_full(cases[i].tail, KILN_CFG_RESTORE_MERGE, false, -1, &plan, &partial, err, sizeof(err));
        *cases[i].flag = false;
        TEST_CHECK(!ok, cases[i].what);
        TEST_CHECK(partial, "reported as a partial write (the handler turns this into the 500)");
        TEST_CHECK(strstr(err, "a preference could not be saved") != NULL, "error text names the preference failure");
        TEST_CHECK(g_profile_save_calls == 0, "profiles are committed last: none written");
    }
}

/* HOST_TEST_GAP_AUDIT gap 7 remainder: candidate-buffer allocation failure, err_msg truncation, thermo_count. */
static void test_gap7_candidate_oom_truncation_thermo_count(void)
{
    TEST_SECTION("backup_import_apply -- PSRAM candidate buffer OOM is a clean partial-write refusal");
    {
        reset_stub_state();
        pf_reset();
        kiln_cfg_plan_t plan;
        bool partial = false;
        char err[200] = "";
        heap_caps_malloc_test_set_fail(true);
        bool ok = wp9_apply_full("", KILN_CFG_RESTORE_MERGE, false, -1, &plan, &partial, err, sizeof(err));
        heap_caps_malloc_test_set_fail(false);
        TEST_CHECK(!ok, "import refused when the candidate arrays cannot be allocated");
        TEST_CHECK(!partial, "refused in the pre-commit parse: not a partial write");
        TEST_CHECK(strstr(err, "out of memory validating the backup") != NULL, "error names the validation OOM");
        TEST_CHECK(g_profile_save_calls == 0, "no profile written");
    }

    TEST_SECTION("backup_import_apply -- an unreadable profile is skipped and named; the reason always fits the plan line (BACKUP-GAPS F1)");
    {
        const char *body = bi_profile_backup(BI_IO_SEG(9), "", "{\"index\":0,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,"
                                                                "\"settings_source\":255}", "");
        char full[256] = "";
        reset_stub_state();
        aux_bk_fresh();
        TEST_CHECK(test_backup_import_apply(body, full, sizeof(full)), "the restore goes on");
        TEST_CHECK(plan_has_line(&s_test_backup_plan, "Profile 'P' in the file could not be read and was not restored (") &&
                       plan_has_line(&s_test_backup_plan, ")."),
                   "the skipped profile is named and the line is complete");
        TEST_CHECK(full[0] == '\0', "no stale error text is left behind");
    }

    TEST_SECTION("backup_import_apply -- thermo_count is the live count: zone entries past it are refused");
    {
        reset_stub_state();
        test_stub_zones_set_thermo_count(1);
        char err[256] = "";
        g_total_write_calls = 0;
        g_profile_save_calls = 0;
        char zbody[256];
        snprintf(zbody, sizeof(zbody),
                 "{\"kind\":\"kilnctl_backup\",\"version\":%d,\"zones\":["
                 "{\"index\":2,\"pid_kp\":9,\"pid_ki\":0,\"pid_kd\":0,\"settings_source\":255}]}",
                 BACKUP_FORMAT_VERSION);
        bool ok = test_backup_import_apply(zbody, err, sizeof(err));
        test_stub_zones_set_thermo_count(3);
        TEST_CHECK(!ok, "zone index 2 refused when the live thermo_count is 1");
        TEST_CHECK(strstr(err, "not a configured zone") != NULL, "error says the zone is not configured");
        TEST_CHECK(g_total_write_calls == 0, "nothing written");
    }
}

// ---- electricity rate schedule (ROADMAP COST r1): top-level "energy_rates" export, import, round trip ----
static void er_bk_fresh(void)
{
    reset_stub_state();
    pf_reset();
    energy_rates_cfg_reset_for_test();
    (void)energy_rates_cfg_start();
}

static void er_bk_table(energy_rates_t *r, unsigned n)
{
    energy_rates_init_empty(r);
    snprintf(r->note, sizeof(r->note), "SDG&E \"TOU\" \\ \xE2\x82\xAC");
    strcpy(r->currency, "\xE2\x82\xAC");
    r->default_price = 4372;
    r->count = (uint8_t)n;
    for (unsigned i = 0; i < n; i++) {
        r->entries[i].months = (uint16_t)(1u + i);
        r->entries[i].days = (uint8_t)(1u + i);
        r->entries[i].start_min = (uint16_t)(i * 20u);
        r->entries[i].end_min = (uint16_t)(i * 20u + 10u);
        r->entries[i].price = (uint16_t)(1000u + i);
    }
}

static bool er_bk_same(const energy_rates_t *a, const energy_rates_t *b)
{
    return a->count == b->count && a->default_price == b->default_price && strcmp(a->currency, b->currency) == 0 &&
           strcmp(a->note, b->note) == 0 && memcmp(a->entries, b->entries, a->count * sizeof(a->entries[0])) == 0;
}

static void test_energy_rates_backup_round_trip(void)
{
    TEST_SECTION("backup -- the rate schedule exports under energy_rates and round-trips (24 entries, escapes)");
    er_bk_fresh();
    energy_rates_t seeded, g;
    er_bk_table(&seeded, ENERGY_RATES_MAX_ENTRIES);
    TEST_CHECK(energy_rates_cfg_set(&seeded) == ESP_OK, "seed a full 24-entry schedule");
    TEST_CHECK(run_export() == ESP_OK, "export succeeds");
    const char *k;
    k = strstr(s_export_body, ",\"energy_rates\":{\"v\":1,\"currency\":\"\\u20ac\",\"note\":\"SDG\\u0026E \\\"TOU\\\" \\\\ \\u20ac\",\"default_price\":4372,\"entries\":[{\"months\":1,\"days\":1,");
    TEST_CHECK(k != NULL, "the key carries version, escaped currency and note, price and the first entry");
    TEST_CHECK(k != NULL && strstr(k, "\"max_entries\":24,\"price_unit\":0.0001}") != NULL, "and the documented tail");
    char *saved = strdup(s_export_body);
    TEST_CHECK(saved != NULL, "copy the document");
    if (saved != NULL) {
        char first[2600] = "", second[2600] = "";
        const char *a = strstr(saved, ",\"energy_rates\":");
        snprintf(first, sizeof(first), "%.*s", (int)sizeof(first) - 1, a ? a : "");
        char err[200] = "";
        er_bk_fresh();
        energy_rates_cfg_get(&g);
        TEST_CHECK(g.count == 0, "the board is back to the empty schedule");
        TEST_CHECK(test_backup_import_apply(saved, err, sizeof(err)), "the exported document imports back");
        energy_rates_cfg_get(&g);
        TEST_CHECK(er_bk_same(&g, &seeded), "the restored schedule equals the seeded one");
        energy_rates_cfg_reset_for_test();
        (void)energy_rates_cfg_start();
        energy_rates_cfg_get(&g);
        TEST_CHECK(er_bk_same(&g, &seeded), "and it is persisted (still there after a reboot)");
        TEST_CHECK(run_export() == ESP_OK, "re-export succeeds");
        a = strstr(s_export_body, ",\"energy_rates\":");
        snprintf(second, sizeof(second), "%.*s", (int)sizeof(second) - 1, a ? a : "");
        TEST_CHECK(first[0] != '\0' && strcmp(first, second) == 0, "the key is byte-identical after the round trip");
        free(saved);
    }
    er_bk_fresh();
}

static void test_energy_rates_backup_absent_keeps(void)
{
    TEST_SECTION("backup -- a backup without energy_rates keeps the stored schedule (same as the other optional keys)");
    er_bk_fresh();
    energy_rates_t seeded, g;
    er_bk_table(&seeded, 3);
    TEST_CHECK(energy_rates_cfg_set(&seeded) == ESP_OK, "seed");
    char err[200] = "";
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "a document without the key imports");
    energy_rates_cfg_get(&g);
    TEST_CHECK(er_bk_same(&g, &seeded), "the stored schedule is kept");
    TEST_CHECK(wp9_import_with(",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[]}", err, sizeof(err)),
               "an explicit empty schedule imports");
    energy_rates_cfg_get(&g);
    TEST_CHECK(g.count == 0 && g.default_price == 0 && strcmp(g.currency, "$") == 0, "and replaces the stored one (present key = restore)");
}

static void test_energy_rates_backup_invalid_refuses_whole_restore(void)
{
    TEST_SECTION("backup -- an invalid energy_rates refuses the whole restore in pass 1, nothing written");
    static const char *bad[] = {
        ",\"energy_rates\":5",
        ",\"energy_rates\":{\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":2,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$$$$\",\"note\":\"\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"\",\"note\":\"\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"\\u0001\",\"note\":\"\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":5,\"note\":\"\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"default_price\":0,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":60001,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":-1,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":1.5,\"entries\":[]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":{}}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[5]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":0,\"days\":1,\"start_min\":0,\"end_min\":10,\"price\":5}]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":1,\"days\":0,\"start_min\":0,\"end_min\":10,\"price\":5}]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":1,\"days\":1,\"start_min\":10,\"end_min\":10,\"price\":5}]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":1,\"days\":1,\"start_min\":0,\"end_min\":1441,\"price\":5}]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":1,\"days\":1,\"start_min\":0,\"end_min\":10,\"price\":0}]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":1,\"days\":1,\"start_min\":0,\"end_min\":10,\"price\":60001}]}",
        ",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[{\"months\":1,\"days\":1,\"start_min\":0,\"end_min\":10}]}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        er_bk_fresh();
        (void)unit_pref_set(UNIT_PREF_CELSIUS);
        energy_rates_t seeded, g;
        er_bk_table(&seeded, 2);
        (void)energy_rates_cfg_set(&seeded);
        char err[200] = "";
        char tail[1000];
        snprintf(tail, sizeof(tail), ",\"unit\":1%s", bad[i]);
        bool ok = wp9_import_with(tail, err, sizeof(err));
        TEST_CHECK(!ok && strstr(err, "energy_rates") != NULL, bad[i]);
        energy_rates_cfg_get(&g);
        TEST_CHECK(er_bk_same(&g, &seeded), "nothing was written: the stored schedule is untouched");
        TEST_CHECK(unit_pref_get() == UNIT_PREF_CELSIUS, "nothing was written: the unit key of the same document is untouched");
    }
    /* 25 entries */
    er_bk_fresh();
    {
        energy_rates_t g;
        char big[2400];
        size_t o = (size_t)snprintf(big, sizeof(big), "%s,"
                                                      "\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":0,\"entries\":[", WP9_BODY_HEAD);
        for (int i = 0; i < 25; i++) {
            o += (size_t)snprintf(big + o, sizeof(big) - o, "%s{\"months\":1,\"days\":1,\"start_min\":0,\"end_min\":10,\"price\":5}", i ? "," : "");
        }
        snprintf(big + o, sizeof(big) - o, "]}}");
        char err[200] = "";
        bool ok25 = test_backup_import_apply(big, err, sizeof(err));
        TEST_CHECK(!ok25 && strstr(err, "at most 24") != NULL, "25 entries refused, named");
        energy_rates_cfg_get(&g);
        TEST_CHECK(g.count == 0, "nothing stored");
    }
}

static void test_energy_rates_backup_rejected_store_refuses_whole_restore(void)
{
    TEST_SECTION("backup -- a rejected rate store refuses the whole restore in pass 1 (nothing written); no key still restores");
    er_bk_fresh();
    (void)unit_pref_set(UNIT_PREF_CELSIUS);
    pref_cfg_fs_mark_rev_unknown(ENERGY_RATES_FILE_PATH);
    char err[300] = "";
    bool ok = wp9_import_with(",\"unit\":1,\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":5,\"entries\":[]}",
                              err, sizeof(err));
    TEST_CHECK(!ok && strstr(err, "energy_rates.dat") != NULL && strstr(err, "discard_rejected?store=energy_rates.dat") != NULL && strlen(err) < 160,
               "refused, names the store and the recovery");
    TEST_CHECK(unit_pref_get() == UNIT_PREF_CELSIUS, "nothing was written: the unit key of the same document is untouched");
    err[0] = 0;
    TEST_CHECK(wp9_import_with("", err, sizeof(err)), "a backup without energy_rates still restores");
    pref_cfg_fs_clear_rev_unknown_for_test();
}

static void test_energy_rates_backup_commit_failure_is_partial_write(void)
{
    TEST_SECTION("backup -- the schedule failing to persist at commit time is a partial write with an accurate message");
    er_bk_fresh();
    kiln_cfg_plan_t plan;
    bool partial = false;
    char err[200] = "";
    pref_cfg_fs_set_write_fn(bi_failing_cfg_write);
    bool ok = wp9_apply_full(",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":4372,\"entries\":[]}",
                             KILN_CFG_RESTORE_MERGE, false, -1, &plan, &partial, err, sizeof(err));
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(!ok && partial && strstr(err, "rate schedule could not be saved") != NULL,
               "refused as a partial write naming the schedule");
    energy_rates_t g;
    energy_rates_cfg_get(&g);
    TEST_CHECK(g.default_price == 0, "the live schedule did not change");
    TEST_CHECK(g_profile_save_calls == 0, "profiles are committed last: none written");
    /* the dry run lists it and writes nothing */
    er_bk_fresh();
    ok = wp9_apply_full(",\"energy_rates\":{\"v\":1,\"currency\":\"$\",\"note\":\"\",\"default_price\":4372,\"entries\":[]}",
                        KILN_CFG_RESTORE_MERGE, true, -1, &plan, &partial, err, sizeof(err));
    energy_rates_cfg_get(&g);
    TEST_CHECK(ok && g.default_price == 0, "a dry run restores nothing");
}

void run_test_backup_import(void)
{
    test_gap7_candidate_oom_truncation_thermo_count();
    test_prefs_commit_failure_is_partial_write_profiles_untouched();
    test_prefs_hidden_catalogue_overflow_refused_before_writes();
    test_prefs_import_applies_each_key();
    test_prefs_cooling_safe_open_round_trip();
    test_prefs_firing_limit_round_trip();
    test_prefs_hidden_past_eighth_builtin();
    test_prefs_absent_keys_preserve();
    test_kiln_size_backup();
    test_board_wide_settings_backup();
    test_f3_full_board_export_fits_the_import_limit();
    test_f8_same_name_same_content_is_not_copied();
    test_favorites_backup();
    test_prefs_invalid_refuses_whole_restore();
    test_prefs_export_round_trip();
    test_energy_rates_backup_round_trip();
    test_energy_rates_backup_absent_keeps();
    test_energy_rates_backup_invalid_refuses_whole_restore();
    test_energy_rates_backup_rejected_store_refuses_whole_restore();
    test_energy_rates_backup_commit_failure_is_partial_write();
    g_pf_ids_valid = false;
    test_update_settings_http_post();
    test_update_repo_backslash_refused();
    test_update_repo_default_value_is_unset();
    test_update_repo_dry_run_names_old_and_new();
    test_update_repo_persist_failure_is_partial_write();
    test_update_repo_pass1_refusal_skips_kiln_configs_commit();
    test_update_repo_imports_and_persists();
    test_update_repo_absent_is_noop();
    test_update_repo_invalid_refuses_whole_restore();
    test_update_repo_export_round_trip();
    test_relay_cycles_round_trip_and_absent_preserves();
    test_relay_cycles_never_lowers_live_count();
    test_relay_cycles_commit_failure_message_is_accurate();
    test_relay_cycles_bad_input_refuses_whole_restore();
    test_witness_offsets_round_trip_and_absent_preserves();
    test_witness_offsets_bad_input_refuses_whole_restore();
    test_restore_texts_in_words_and_the_users_unit();
    test_witness_offsets_unwritable_store_refuses_whole_restore();
    test_witness_offsets_unreadable_store_skips_without_refusing();
    test_aux_outputs_import_applies_and_persists();
    test_aux_outputs_absent_is_noop();
    test_aux_outputs_malformed_refuses_whole_restore();
    test_aux_outputs_quarantined_store_refuses_import();
    test_aux_outputs_conflict_with_zone_relay_refused_in_pass_1();
    test_aux_outputs_zone_and_aux_swap_applies_in_either_direction();
    test_profile_validators_run_in_pass_1_against_the_post_import_state();
    test_backup_import_tc_less_zone_refusals();
    test_backup_format_version_is_6_and_5_still_imports();
    test_aux_outputs_dry_run_and_partial_write();
    test_aux_outputs_export_round_trip();
    test_aux_outputs_phase1_reverted_when_zones_fail();
    test_aux_outputs_absent_key_named_in_dry_run_plan();
    test_backup_tuning_float_matches_huge_values();
    test_backup_import_post_refused_by_mode_gate_before_interlock();
    test_backup_import_post_refused_by_interlock_after_mode_gate_passes();
    test_backup_import_post_refused_by_sweep_reason_via_interlock();
    test_backup_import_job_rechecks_mode_gate_before_writing();
    test_backup_import_job_recheck_refused_by_sweep_reason_via_interlock();
    test_backup_import_job_refused_when_reset_mark_set();
    test_backup_import_job_clears_restore_in_flight_flag();

    test_malformed_body_writes_nothing();
    test_group_a_pass1_range_checks();
    test_group_a_prefs_bool_exact();
    test_kiln_cfg_json_field_bool_exact();
    test_group_a_header_fail_closed();
    test_backup_import_post_refusals_drain_unread_body();
    test_wrong_kind_refused();
    test_unknown_version_refused();
    test_fractional_and_huge_version_refused();
    test_plan_cap_reports_dropped_lines();
    test_version1_body_imports_under_v2_reader();
    test_out_of_range_model_rejected();
    test_overlong_zone_name_rejected();
    test_v2_body_without_sentinel_imports();
    test_sheath_tau_optional_and_bounded();
    test_model_source_optional_and_bounded();
    test_j7_thermo_mask_import();
    test_hwindow_longer_window_restores();
    test_ot01_backup_thermo_count_zero_refused();
    test_backup_only_one_count_key_refused();
    test_ot01_backup_legacy_mask_warns();
    test_ot01_backup_zero_zone_slot_skipped();
    test_ot01_backup_legacy_slot_warns();
    test_webunit_restore_refusal_uses_the_users_unit();
    test_ot01_dry_run_shows_topology_line();
    test_ot01_backup_keyless_counts();
    test_ot01_plan_warning_order();
    test_ot01_commit_warning_json();
    test_ot01_mirror_skipped_keeps_exactly_one();
    test_ot01_mirror_skipped_claims_active_first();
    test_ot01_keyless_backup_rules();
    test_ot01_wrong_typed_count_names_key();
    test_ot01_factory_board_keyless_with_zones_refused();
    test_ot01_refusal_leaves_empty_plan();
    test_ot01_mirror_skipped_name_pass_before_active_pass();
    test_ot01_backup_zero_topology_on_configured_board();
    test_topology_only_restore_does_not_mark_zones_valid();
    test_backup_relay_only_topology_mismatch_accepted();
    test_ot01_backup_restore_normalises_j7_tc_links();
    test_ot01_backup_normaliser_change_alone_is_saved();
    test_ot01_backup_j7_rewrite_of_unnamed_zone_is_warned();
    test_ot01_backup_j7_rewrite_of_named_zone_is_warned();
    test_j7_merged_cal_and_share_text();
    test_v2_body_with_stale_sentinel_still_imports();
    test_overlong_profile_name_rejected();
    test_profile_name_at_limit_accepted();
    test_import_exactly_max_count_profiles_succeeds();
    test_import_over_max_count_profiles_refused();
    test_import_live_edit_slot_id_rejected();
    test_import_id_past_max_count_rejected();
    test_import_intra_batch_duplicate_name_refused_nothing_written();
    test_import_name_collides_with_existing_non_overwritten_slot_refused();
    test_import_name_overwriting_the_slot_holding_that_name_allowed();
    test_import_write_ids_sim_matches_pass2_commit_order();
    test_import_rev_unknown_target_refused_nothing_written();
    test_import_allows_profile_named_like_a_builtin();
    test_no_hostile_backup_input_produces_a_bootable_heat_commanding_state();
    test_fuzz_hostile_backup_shapes();
    test_import_pass1b_parse_failure_is_not_a_partial_write();

    test_v4_new_fields_round_trip_distinct_values();

    test_bw04_malformed_present_coupling_cell_refuses_import();
    test_coupling_diag_k_dc_round_trips_distinct_value();
    test_v2_body_imports_new_fields_default_floats_zero_source_custom();
    test_v3_fuzzy_strength_out_of_range_rejected();
    test_v3_coupling_neighbor_fractional_rejected();
    test_v3_legacy_pair_maps_into_row_cell();
    test_v3_legacy_pair_self_reference_rejected_before_any_commit();
    test_v4_key_wins_over_legacy_pair_for_the_same_cell();
    test_v4_coupling_diagonal_rejected();
    test_v3_settings_source_self_reference_rejected();
    test_settings_source_link_to_unopened_slot_collapses();
    test_settings_source_chain_header_guards_direct();
    test_export_closed_link_exports_custom_and_reimports();
    test_export_ct_map_informational_uses_relay_key();
    test_settings_source_cross_entry_cycle_rejected_before_any_commit();
    test_settings_source_cross_entry_legal_chain_still_imports();
    test_settings_source_cycle_bounded_by_effective_thermo_count();
    test_settings_source_restore_onto_differently_configured_board_succeeds();
    test_settings_source_commit_failure_restores_pre_import_values();
    test_backup_import_batched_save_fires_exactly_once();
    test_backup_import_failure_restores_whole_batch_not_just_settings_source();
    test_backup_import_refuses_zone_relay_claimed_by_aux();
    test_backup_import_save_failure_still_applies_tc_types();
    test_backup_import_success_tracks_pico_ceiling_down_to_new_max();
    test_backup_import_refuses_max_temp_below_live_reading();
    test_backup_import_rollback_tracks_pico_ceiling_back_to_restored_max();

    test_export_heater_cfg_is_the_clamped_value();
    test_export_emits_expected_keys_and_values_for_a_known_config();
    test_export_import_roundtrips_relay_io_segments_and_onoff_rules();
    test_export_import_roundtrips_profile_trims();
    test_backup_export_kiln_config_package_present();
    test_kiln_configs_absent_key_is_a_no_op();
    test_kiln_configs_present_empty_merge_is_a_no_op();
    test_kiln_configs_pre_v28_package_restore_matches_identity();
    test_kiln_configs_malformed_entry_refuses_whole_restore();
    test_kiln_configs_restore_create_leaves_autosave_targeting_the_prior_active_slot();
    test_kiln_configs_restore_marks_active_only_on_a_reset_board_with_zones();
    test_export_emits_live_pico_tc_type_not_stale_esp_cache();
    test_export_round_trips_through_import_to_identical_config();
    test_ct_normals_and_new_fields_round_trip_through_export_import();
    test_import_of_identical_tuning_quality_does_not_bump_seq();
    test_import_refuses_duplicate_zone_index();
    test_import_onto_empty_zones_config_refused_before_any_write();
    test_backup_topology_round_trip();
    test_backup_ramp_precheck_uses_post_import_ceiling();
    test_backup_factory_omitted_zone_commits_custom();
    test_backup_topology_only_restore_is_saved();
    test_import_identity_roundtrip_keeps_tuning_seq_and_validity();
    test_import_gains_differ_invalidates_then_reinstates_matching_record();
    test_timing_profiles_bundle_round_trips_nonempty();
    test_export_preserves_coupling_matrix_when_a_zone_is_on_off();
    test_import_tau_only_cell_preserves_coeff_touching_on_off_zone();

    test_v4_coupling_tau_dead_time_round_trip_asymmetric_per_pair();
    test_export_import_export_is_byte_identical_for_non_round_floats();
    test_restore_fit_context_checked_against_the_backups_own_loss_model();
    test_v4_coupling_tau_dead_time_omitted_entirely_preserves_measured_values();
    test_v4_coupling_tau_dead_time_partial_per_cell_presence();

    test_safety_i_normal_a_export_omitted_when_unset();
    test_safety_i_normal_a_round_trips_through_export_import();
    test_safety_i_normal_a_write_failure_aborts_whole_import();
    test_safety_i_normal_a_absent_key_never_calls_write();
    test_safety_i_normal_a_import_refuses_while_writer_guard_held();
    test_rs01_job_under_async_job_claim_writes_pico_and_other_writers_still_refused();

    test_export_never_contains_credential_markers();

    test_mirror_delete_absent_ack_refuses_and_writes_nothing();
    test_mirror_delete_wrong_count_refuses_and_writes_nothing();
    test_mirror_delete_correct_count_proceeds_and_keeps_active_slot();
    test_restore_never_deletes_board_only_firing_profile();
    test_kiln_configs_partial_write_set_on_mid_pass_create_failure();
    TEST_CHECK(g_test_batch_begins > 0, "CFGOWN: the restore jobs of this file took the zones batch owner");
    TEST_CHECK(g_test_batch_depth == 0, "CFGOWN: and ended it on every path (good, refused, failed, partial)");
}
