// Host tests for App/drivers/http/ota_http.c and factory_reset.c.
//
// The AP-password HMAC scheme this file used to test (empty-password
// refusal, per-context MAC/lockout isolation, auth-before-interlock via a
// challenge nonce) was retired 2026-09-29 -- WEB_AUTH_PLAN.md item 2b, owner
// decision "Retire; open when login off". route_tier_table.h's ADMIN tier is
// now the sole gate on these routes, same as every other ADMIN route,
// whether web auth is on or off. What remains here is the genuinely
// unrelated coverage: the interlock/system-mode-gate/zone-sweep refusal
// logic, factory-reset scope/credential-survival behavior, sw_reset's
// firing/pause/autotune refusals, pico-rollback async status reporting, and
// admin/user session-based redaction on GET /api/ota/esp/status.
//
// APPROACH: this file #include's ota_http.c and factory_reset.c directly
// (rather than linking them as objects) to reach their `static` internals
// (reset_post_handler(), etc.) -- same convention test_zones_http.c/
// test_profiles_http.c use.
//
// Both .c files are #include'd into this ONE translation unit (they do not
// call each other's static internals, only the public ota_http.h surface --
// no seam conflict), which means both define a file-scope `static const
// char *TAG` with a different string literal. Two static objects with the
// SAME name in the SAME translation unit is a redefinition error in C, so
// each include is bracketed with a `#define TAG <other-name>` / `#undef` so
// the preprocessor renames it away before the clash -- the value is never
// read by any test here (nothing checks log output), so the label itself is
// arbitrary.
//
// NEGATIVE-TEST NOTE (repo rule: every check must be provable to fail): the
// remaining interlock/mode-gate tests were previously confirmed RED by
// temporarily editing ota_http.c/factory_reset.c, rebuilding, and rerunning
// this file's corresponding test, then restoring the file exactly and
// re-confirming GREEN -- see the commits that introduced each test for the
// specific edit used. The edits are not left in this file.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

// Ahead of ota_http.c's/factory_reset.c's own #includes, purely for the
// TYPES the stub bodies below need (same convention test_zones_http.c/
// test_profiles_http.c use).
#include "esp_err.h"
#include "esp_http_server.h"

// ota_http.c calls esp_restart() (ota_recovery_exit_reboot_task()) without
// including esp_system.h itself -- forward-declared here, matching real
// ESP-IDF's signature, so the compiler doesn't implicitly assume `int
// esp_restart()` before factory_reset.c's later #include "esp_system.h"
// (stubs/esp_system.h) declares the real `void esp_restart(void)` and the
// two conflict. Defined further down.
void esp_restart(void);

// asm("_binary_...") is a GCC/binutils extension (EMBED_TXTFILES,
// CMakeLists.txt) with no MSVC equivalent -- #define it away to nothing, same
// convention every other host test that #includes a driver .c with an
// embedded page uses. Real (empty) definitions of the two symbols this
// exposes follow the includes below.
#define asm(x)

// stubs/freertos/semphr.h's xSemaphoreTake() deliberately ALWAYS returns
// pdFALSE on a non-NULL handle too (test_boot_button.c's own header comment:
// "deliberately always returns pdFALSE" -- every OTHER host test that
// touches a mutex only exercises the NULL-handle pre-start guard, never the
// locked/critical-section path itself, so that shared stub can afford to be
// that blunt). This file is different: ota_http.c's interlock/update-claim
// decision logic runs INSIDE s_ota_lock, so a Take that never succeeds would
// make every test here dead-end at "internal lock timeout, refused" instead
// of reaching the code under test. Rather than change the shared stub (and
// risk test_boot_button.c's own documented assumption), this pulls in the
// real freertos/semphr.h first (under its true name, still asserting on a
// NULL handle -- the safety property test_profile_executor_prestart.c/
// test_autotune_engine_prestart.c rely on stays intact), then macro-
// redirects xSemaphoreTake to a LOCAL replacement -- real single-threaded
// mutex semantics (always succeeds for a non-NULL handle) -- for exactly the
// two files this test #includes below. Restored (#undef) immediately after,
// so nothing outside those two files' bodies is affected.
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <assert.h>
static inline BaseType_t ota_http_test_xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
    assert(sem != NULL && "xSemaphoreTake on a NULL handle -- would assert/panic on real FreeRTOS");
    (void)ticks;
    return pdTRUE; // host tests are single-threaded -- a valid handle is always available
}
#define xSemaphoreTake ota_http_test_xSemaphoreTake

// See this file's header comment for why TAG has to be renamed around each
// include rather than left alone.
#define TAG OTA_HTTP_TAG_UNUSED
#include "../drivers/http/ota_http.c"
#undef TAG
// ota_http.c split 2026-09-04 (ROADMAP.md M15 A3, "files over 1500 lines
// should be broken up where it makes sense" -- ota_http.c had grown to 2508
// lines) into ota_http.c/ota_http_esp.c/ota_http_pico.c/ota_http_recovery.c
// -- see ota_http_internal.h's header comment for the file map. This test
// reaches ota_pico_rollback_post_handler()/ota_pico_rollback_status_get_
// handler() and the pico-rollback async state directly (both now defined
// in ota_http_pico.c, see below), same "#include the .c directly" reasoning
// as ota_http.c above -- no new TAG guard needed here, `TAG` itself was
// renamed to the non-static `OTA_HTTP_TAG` by that split (ota_http_
// internal.h), so the three files below only ever `extern` it, never
// redefine it. Same wifi_prov.c split precedent as test_wifi_prov.c's own
// header comment on its four #includes.
#include "../drivers/http/ota_http_esp.c"
// boot_partition_verify.c: the set-and-read-back helper ota_http_esp.c and
// recovery_switch.c share; its own tag is a plain static, so no rename needed.
#include "../drivers/persist/boot_partition_verify.c"
#include "../drivers/http/ota_http_pico.c"
#include "../drivers/http/ota_http_recovery.c"

#define TAG FACTORY_RESET_TAG_UNUSED
#include "../drivers/http/factory_reset.c"
#undef TAG

// sw_reset_http.c -- owner request 2026-09-08's non-destructive reboot item.
// Same "#include the .c directly" reasoning as factory_reset.c just above:
// sw_reset_post_handler() is `static`, and this file needs it directly to
// prove the firing-refusal property (this pass's negative test). Its own TAG
// definition needs the same rename-around-the-include treatment.
#define TAG SW_RESET_TAG_UNUSED
#include "../drivers/http/sw_reset_http.c"
#undef TAG

#undef xSemaphoreTake
#undef asm

// web_auth_store.h -- docs/WEB_AUTH_PLAN.md item 12b's factory-reset half:
// a credential must survive every one of factory_reset.c's four scopes
// (wifi/kiln/profiles/all), none of which may erase the default `nvs`
// partition kiln_auth lives on (see factory_reset.c's kScopes[] table just
// #included above -- WIFI_NVS_PARTITION/KILN_NVS_PARTITION/
// PROFILES_NVS_PARTITION are "wifi_nvs"/"kiln_nvs"/"profiles_nvs", never
// the default partition). Linked as a REAL, separately-compiled object
// (build_host_tests.ps1's cmd8), not #include'd -- it has a public header
// and no static internals this file needs to reach, unlike ota_http.c/
// factory_reset.c above. g_stub_psa_import_key_result (just above) is the
// one extern web_auth_store.c's psa/crypto.h stub needs (ota_http.c itself
// no longer uses PSA crypto -- its AP-password HMAC scheme was retired
// 2026-09-29).
#include "web_auth_store.h"
#include "fake_kv.h" // fake_kv_reset_all() -- the credential-survival tests below need a clean
                     // hal_kv state per scope, same convention as test_web_auth_store.c's reset_all()

// GET /api/ota/esp/status build-identity redaction tests (below, near
// test_boot_guard_status_reports_count_and_recovery_mode()) need the real
// session/auth seam: http_auth_caller_is_admin() (http_auth_http.c, linked
// as a real object per build_host_tests.ps1's cmd8), the real session table
// (http_session_iface.c's http_session_table(), the same instance
// http_auth_caller_is_admin()'s own cookie resolution reads through
// http_auth_session_resolve()), web_auth_table_create_session() to mint a
// real session by hash (net/web_auth_session.h), and
// web_auth_store_set_policy() to flip web_enabled on/off (section 11's
// "auth off == today" case). All four are already linked into this exact
// test executable -- no build-script change needed.
#include "http_auth_http.h"
#include "web_auth_session.h"
#include "http_session_iface.h"

// http_session_table() has external linkage (http_session_iface.c) but is
// deliberately NOT declared in http_session_iface.h -- that header's own
// comment reserves it for section 6's login handler, forward-declared at
// its own call site rather than exposed as general public API. Same
// forward-declare-at-point-of-use precedent this file needs here.
web_auth_table_t *http_session_table(void);

// ---- ota_http.c's embedded-page symbols -----------------------------------
const uint8_t ota_page_html_gz_start[1] = { 0 };
const uint8_t ota_page_html_gz_end[1] = { 0 };

// ---------------------------------------------------------------------------
// psa/crypto.h / esp_app_desc.h test-controllable globals (declared extern
// in those stub headers, defined once here).
// ---------------------------------------------------------------------------
psa_status_t g_stub_psa_import_key_result = PSA_SUCCESS;
const esp_app_desc_t *g_stub_esp_app_desc = NULL;

// ---------------------------------------------------------------------------
// esp_wifi.h -- declared extern there (stubs/esp_wifi.h, added 2026-09-21 for
// factory_reset.c's new esp_wifi_set_storage()/esp_wifi_restore() calls --
// docs/audits/wifi_factory_reset_driver_storage_2026-09-21.md), defined once
// here since factory_reset.c is compiled directly into this file.
// ---------------------------------------------------------------------------
int g_stub_wifi_set_storage_calls = 0;
wifi_storage_t g_stub_wifi_last_storage = WIFI_STORAGE_FLASH;
int g_stub_wifi_restore_calls = 0;

// ---------------------------------------------------------------------------
// lwip/sockets.h -- declared extern there for wifi_prov.c's host tests;
// referenced by that header's static inline getsockname()/inet_ntop(), which
// MSVC still needs a body for even though neither is ever actually called by
// any test in this file (get_client_ip()'s getpeername() always fails first).
// ---------------------------------------------------------------------------
int g_stub_getsockname_result = -1;
// 2026-09-29: widened 16 -> 48 to match stubs/lwip/sockets.h's extern
// declaration (bumped for wifi_prov_request_arrived_on_ap()'s IPv4-mapped
// AF_INET6 strings) -- unused by this file's own tests either way.
char g_stub_local_ip[48] = "";

// ---------------------------------------------------------------------------
// esp_system.h -- ota_recovery_exit_post_handler()'s reboot task calls this;
// never actually invoked by any test here (that task function is never run --
// xTaskCreate() is stubbed to never call its argument), but must resolve.
// ---------------------------------------------------------------------------
void esp_restart(void) {}

// relay_cycles.c is not linked here; the reboot tasks that call this never run in this file (see above).
// Their flush-before-reboot ordering is pinned by test_lowlink_wiring.c's source-text checks.
void relay_cycles_flush_logged(const char *why) { (void)why; }

// ---------------------------------------------------------------------------
// hal_wdt.h -- HAL Phase 3 item 7 migrated factory_reset.c's reboot_task()
// and ota_http_recovery.c's ota_recovery_exit_reboot_task() off esp_restart()
// directly onto hal_wdt_reboot(). Same "never actually invoked" reasoning as
// esp_restart() above: neither reboot task ever runs in this file's tests
// (xTaskCreate() is stubbed to never call its argument), but the symbol must
// still resolve. A trivial no-op stub, not fake_wdt.c, matching this file's
// existing convention of defining its own minimal stand-ins for symbols it
// never actually exercises rather than linking a real backend/fake.
// ---------------------------------------------------------------------------
// 2026-10-09: counts calls, so the factory-reset "reboot task could not be created" path can prove it
// reboots inline (factory_reset_reboot_fallback()) instead of leaving erased storage under live RAM.
static int g_hal_wdt_reboot_calls = 0;
void hal_wdt_reboot(void) { g_hal_wdt_reboot_calls++; }

// ---------------------------------------------------------------------------
// profiles_builtin.h -- factory_reset.c's execute_scope() calls this for
// "profiles"/"all" scopes. Corrected 2026-09-21 (audit
// wifi_factory_reset_driver_storage_2026-09-21.md section 4): this symbol
// must resolve unconditionally because factory_reset.c is compiled directly
// into this file, but it is NOT true that no test here reaches a scope that
// executes -- the four test_credential_survives_factory_reset_*_scope()
// cases below call factory_reset_execute() directly (bypassing the HTTP
// handler and its interlock check) and do run execute_scope_job(), including
// the "profiles"/"all" scopes that hit this stub.
// ---------------------------------------------------------------------------
static uint32_t g_stub_profile_epoch = 0;
void live_profile_note_change(void) { g_stub_profile_epoch++; }
uint32_t live_profile_change_epoch(void) { return g_stub_profile_epoch; }
esp_err_t profiles_builtin_restore_all(void) { return ESP_OK; }
static int g_stub_profiles_discard_calls = 0;
esp_err_t profiles_builtin_discard_file(void)
{
    g_stub_profiles_discard_calls++;
    return ESP_OK;
}
// ---------------------------------------------------------------------------
// profile_executor.h -- factory_reset.c's execute_scope_job() drops the
// last-run-started RAM cache after erasing profiles_nvs (that erase destroys
// "fs_<id>" without going through firing_stats_erase()). Same "never reached
// here, but must resolve" note as the stub above: profile_executor_*.c is not
// part of this host test build. The real function is covered by
// test_profile_executor_prestart.c.
void firing_stats_cache_invalidate_all(void) {}

// ---------------------------------------------------------------------------
// cfg_fs_mount.h (2026-09-07) -- factory_reset.c's "all" scope now also
// formats the `cfg` LittleFS partition (docs/FILESYSTEM_USER_DATA.md
// section 5 step 1, owner decision). Never actually exercised by any test in
// this file (same "the interlock check always refuses first" note above --
// no test here reaches a scope's actual execute_scope_job()), but the symbol
// must still resolve since factory_reset.c is compiled directly into this
// file. cfg_fs_mount.c itself is not part of this (or any) host test build
// (it needs esp_littlefs.h/esp_partition.h, ESP-IDF only).
esp_err_t cfg_fs_confirm_format_device(void) { return ESP_OK; }

// factory_reset.c's "kiln" scope deletes the kiln_nvs cfg mirrors via
// kiln_scope_cfg_files.c (not linked into this executable); the real deletion
// is covered by test_zone_normals_cfg_fs.c. Here the stub counts calls so the
// scope wiring (kiln exactly once, wifi/profiles never) is pinned, and can be
// made to fail to prove the error is folded into the reset result.
static int g_kiln_scope_cfg_delete_calls = 0;
static esp_err_t g_kiln_scope_cfg_delete_result = ESP_OK;
esp_err_t kiln_scope_cfg_files_delete(int *out_deleted)
{
    g_kiln_scope_cfg_delete_calls++;
    if (out_deleted) {
        *out_deleted = 0;
    }
    return g_kiln_scope_cfg_delete_result;
}

// crash_report.c is not linked here: count crash_report_clear() calls so the
// scope wiring (kiln/all yes, wifi/profiles never) is pinned.
static int g_crash_report_clear_calls = 0;
static esp_err_t g_crash_report_clear_result = ESP_OK;
// Review 14 LOW-7: on the real backend hal_kv_erase_partition() de-initializes
// kiln_nvs, so crash_report_clear() must run BEFORE the partition erase. The test seeds a
// sentinel key in kiln_nvs; the stub reports whether it was still there when called.
static bool g_crash_report_clear_saw_sentinel = false;
esp_err_t crash_report_clear(void)
{
    g_crash_report_clear_calls++;
    {
        hal_kv_handle_t h;
        uint8_t b = 0;
        size_t n = sizeof(b);
        if (hal_kv_open(&h, "ordtest", HAL_KV_MODE_READ_ONLY, "kiln_nvs") == HAL_OK) {
            g_crash_report_clear_saw_sentinel = (hal_kv_get_blob(&h, "sentinel", &b, &n) == HAL_OK);
            hal_kv_close(&h);
        }
    }
    return g_crash_report_clear_result;
}

// Same for the "profiles" scope's slot/firing-history cfg mirrors
// (profiles_scope_cfg_files.c, covered for real by test_zone_normals_cfg_fs.c):
// profiles exactly once, wifi/kiln/all never ("all" formats cfg instead).
static int g_profiles_scope_cfg_delete_calls = 0;
static esp_err_t g_profiles_scope_cfg_delete_result = ESP_OK;
esp_err_t profiles_scope_cfg_files_delete(int *out_deleted)
{
    g_profiles_scope_cfg_delete_calls++;
    if (out_deleted) {
        *out_deleted = 0;
    }
    return g_profiles_scope_cfg_delete_result;
}

// ---------------------------------------------------------------------------
// uart_bridge.h/flash_worker.h (2026-09-07) -- execute_scope() now dispatches
// its NVS erase through uart_bridge_ext_run_on_flash_worker() (see
// flash_worker_lint.py's factory_reset.c entry) instead of calling
// hal_kv_erase_partition() inline. Never actually exercised by any test in
// this file (the interlock check always refuses first, same "never reach a
// scope that executes" note above), but the symbols must still resolve --
// trivial stubs that just run fn() inline, not the shared busy-modeling
// bx_worker_stub.h (that header models re-entrancy across a dispatch this
// file never performs; a plain pass-through is enough here and keeps this
// file from taking on a dependency it does not exercise).
// Factory reset in flight: counts dispatches (the erase job ran) and can refuse the dispatch
// outright, so the late-check tests can prove "nothing erased" and "mark cleared on dispatch failure".
static int g_flash_worker_dispatches = 0;
static esp_err_t g_flash_worker_result = ESP_OK;
esp_err_t uart_bridge_ext_run_on_flash_worker(void (*fn)(void *arg), void *arg)
{
    if (g_flash_worker_result != ESP_OK) {
        return g_flash_worker_result;
    }
    g_flash_worker_dispatches++;
    fn(arg);
    return ESP_OK;
}
bool uart_bridge_ext_is_on_flash_worker(void) { return false; }

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// esp_partition.h / esp_ota_ops.h -- declared in those stub headers, defined
// here. None of these is ever invoked by this file's tests (only the
// interlock/mode-gate/reset_post_handler() paths are exercised, never the
// transfer handlers), but the whole translation unit must still link.
// ---------------------------------------------------------------------------
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t dst_offset, const void *src, size_t size)
{ (void)partition; (void)dst_offset; (void)src; (void)size; return ESP_OK; }
static int g_erase_range_calls = 0;
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size)
{ (void)partition; (void)offset; (void)size; g_erase_range_calls++; return ESP_OK; }
uint32_t esp_partition_get_main_flash_sector_size(void) { return 4096u; }
// Referenced by net/pico_image_source.c, linked in for real (see
// build_host_tests.ps1's cmd8) because ota_pico_do_stage() now calls
// pico_image_source_describe() for KilnFW TODO.md 9.4's protocol-version
// warning. Never reached by a test in this file -- ota_pico_do_stage() is not
// exercised here -- but zero-fills rather than leaving the caller's buffer
// untouched, so the scan it feeds stays deterministic if that ever changes.
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t src_offset, void *dst, size_t size)
{ (void)partition; (void)src_offset; if (dst) memset(dst, 0, size); return ESP_OK; }

// Settable so test_ota_http_refusals.c can drive the ESP push handler (defaults keep this file's behaviour).
static const esp_partition_t *s_fake_next_part = NULL;
static const esp_partition_t *s_fake_running_part = NULL;
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start_from)
{ (void)start_from; return s_fake_next_part; }
const esp_partition_t *esp_ota_get_running_partition(void) { return s_fake_running_part; }

// recovery_switch.c is target-only (esp_image_verify); ota_http_recovery.c's
// recovery_boot handler only calls these two seams. Never reached by a test
// in this file except test_recovery_boot_set_failed_restores_boot_target().
static recovery_switch_result_t s_fake_select_result = RECOVERY_SWITCH_NOT_PRESENT;
static int s_fake_restore_calls = 0;
static int s_fake_select_calls = 0;
recovery_switch_result_t recovery_switch_select_boot(char *msg, size_t cap)
{ s_fake_select_calls++; if (msg && cap) msg[0] = '\0'; return s_fake_select_result; }
bool recovery_switch_restore_running(void) { s_fake_restore_calls++; return true; }
static esp_err_t s_fake_ota_begin_rc = ESP_OK;
static esp_err_t s_fake_ota_write_rc = ESP_OK;
static int s_fake_ota_write_ok_budget = -1; // >=0: that many writes succeed, then s_fake_ota_write_rc applies
static esp_err_t s_fake_ota_end_rc = ESP_OK;
static int s_fake_ota_begin_calls = 0, s_fake_ota_write_calls = 0, s_fake_ota_end_calls = 0, s_fake_ota_abort_calls = 0;
static size_t s_fake_ota_written = 0;
esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t image_size, esp_ota_handle_t *out_handle)
{ (void)partition; (void)image_size; s_fake_ota_begin_calls++; if (out_handle) *out_handle = 1; return s_fake_ota_begin_rc; }
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *data, size_t size)
{
    (void)handle; (void)data;
    s_fake_ota_write_calls++;
    if (s_fake_ota_write_ok_budget == 0) return s_fake_ota_write_rc;
    if (s_fake_ota_write_ok_budget > 0) s_fake_ota_write_ok_budget--;
    else if (s_fake_ota_write_rc != ESP_OK) return s_fake_ota_write_rc;
    s_fake_ota_written += size;
    return ESP_OK;
}
esp_err_t esp_ota_end(esp_ota_handle_t handle) { (void)handle; s_fake_ota_end_calls++; return s_fake_ota_end_rc; }
esp_err_t esp_ota_abort(esp_ota_handle_t handle) { (void)handle; s_fake_ota_abort_calls++; return ESP_OK; }
// Fakes for boot_partition_verify.c: s_fake_boot_part is what the "otadata"
// reads back as; esp_ota_set_boot_partition() copies the request into it
// unless a test sets s_fake_set_ignored (a write that reports OK but does not
// take effect) or s_fake_set_rc (a set that fails outright).
static const esp_partition_t *s_fake_boot_part = NULL;
static bool s_fake_set_ignored = false;
static esp_err_t s_fake_set_rc = ESP_OK;
const esp_partition_t *esp_ota_get_boot_partition(void) { return s_fake_boot_part; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition)
{
    if (s_fake_set_rc != ESP_OK) return s_fake_set_rc;
    if (!s_fake_set_ignored) s_fake_boot_part = partition;
    return ESP_OK;
}
esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition, esp_app_desc_t *out)
{ (void)partition; (void)out; return ESP_FAIL; }
static bool s_fake_rollback_possible = false;
bool esp_ota_check_rollback_is_possible(void) { return s_fake_rollback_possible; }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) { return ESP_FAIL; }

// ---------------------------------------------------------------------------
// External driver dependencies -- test-controllable where a test needs to
// steer the decision under test, fixed/trivial otherwise. None of the fixed
// ones is ever asserted on directly; they exist so the whole translation
// unit (every OTHER handler in ota_http.c/factory_reset.c, not just the
// functions under test) links.
// ---------------------------------------------------------------------------

// wifi_prov.h -- THE input decision 1 turns on.
static const char *g_stub_ap_password = "";
const char *wifi_prov_get_ap_password(void) { return g_stub_ap_password; }

// profile_executor.h -- instrumented: ota_http_check_interlocks() calls this
// FIRST, unconditionally, every time it runs -- used as decision 3's "did
// the interlock check actually run" probe.
bool g_probe_interlock_called = false;
// Settable so sw_reset's firing-refusal test (this pass, owner request
// 2026-09-08) can report a firing in progress; defaults to PROFILE_EXEC_IDLE
// (0) so every existing test in this file that never touches this global is
// completely unaffected.
static profile_exec_state_t g_stub_profile_state = PROFILE_EXEC_IDLE;
void profile_executor_get_status(profile_exec_status_t *out)
{
    g_probe_interlock_called = true;
    if (out) {
        memset(out, 0, sizeof(*out));
        out->state = g_stub_profile_state;
    }
}

// profile_executor.h / heat_enable.h -- WELD-REPORT: the K4 hold of a firing that just ended.
static bool g_stub_weld_hold = false;
static int g_weld_cancel_calls = 0;
static int g_weld_release_sends = 0;
bool profile_executor_weld_end_cancel(void)
{
    const bool held = g_stub_weld_hold;
    g_weld_cancel_calls++;
    g_stub_weld_hold = false;
    return held;
}
void heat_enable_service_pending_release(void) { g_weld_release_sends++; }

// autotune_engine.h -- settable so sw_reset's autotune-refusal test (this
// pass) can report autotune active; defaults false, unaffected otherwise.
static bool g_stub_autotune_active = false;
bool autotune_engine_is_active(void) { return g_stub_autotune_active; }

// relay_authority.h -- factory_reset.c's system_mode_gate wiring
// (docs/SYSTEM_MODE_GATE.md, gate-slices-2/4/5, 2026-09-25) reads this
// same profile_running/autotune_running snapshot; derive it from the SAME
// g_stub_profile_state/g_stub_autotune_active globals the fakes above use,
// so a test that sets those up for the existing sw_reset refusal checks
// exercises the identical scenario here too.
void relay_authority_heat_run_active(bool *profile_running_out, bool *autotune_running_out)
{
    if (profile_running_out) {
        *profile_running_out = (g_stub_profile_state == PROFILE_EXEC_RUNNING ||
                                 g_stub_profile_state == PROFILE_EXEC_PAUSED);
    }
    if (autotune_running_out) {
        *autotune_running_out = g_stub_autotune_active;
    }
}

// relay_authority.h -- factory reset in flight mark (factory_reset.c's execute_scope()). Depth counter
// like the real one. g_stub_run_starts_at_reset_mark models a firing that started after the entry
// mode-gate check but before the mark: it flips the run state as the mark is set, so only the late
// re-check after the mark can see it.
// g_stub_sweep_starts_at_reset_mark does the same for a zone current sweep (the sweep heat claim).
static int g_reset_in_flight_depth = 0;
static bool g_stub_run_starts_at_reset_mark = false;
static bool g_stub_sweep_starts_at_reset_mark = false;
static bool g_stub_heat_sweep_active = false;
void relay_authority_reset_in_flight_begin(void)
{
    g_reset_in_flight_depth++;
    if (g_stub_run_starts_at_reset_mark) {
        g_stub_profile_state = PROFILE_EXEC_RUNNING;
    }
    if (g_stub_sweep_starts_at_reset_mark) {
        g_stub_heat_sweep_active = true;
    }
}
bool relay_authority_heat_sweep_active(void) { return g_stub_heat_sweep_active; }

// backup_restore_state.h -- factory_reset.c refuses while a backup restore is in flight.
static bool g_stub_restore_in_flight = false;
bool backup_import_restore_in_flight(void) { return g_stub_restore_in_flight; }
/* CFGOWN: the writer claim and the zones batch owner, faked (the real ones have their own tests). */
static int g_stub_writer_owner = 0;
static int g_stub_writer_after = 0; /* n: the n-th question is answered with SWAP */
safety_cfg_writer_t safety_cfg_writer_owner(void)
{
    if (g_stub_writer_after > 0 && --g_stub_writer_after == 0) g_stub_writer_owner = SAFETY_CFG_WRITER_SWAP;
    return (safety_cfg_writer_t)g_stub_writer_owner;
}
bool zones_config_batch_begin(void) { return true; }
void zones_config_batch_end(void) {}
// profiles_http.h -- factory_reset.c refuses while a zone-to-aux conversion is running (LOW-1).
static bool g_stub_convert_busy = false;
bool profiles_http_convert_busy(void) { return g_stub_convert_busy; }
void relay_authority_reset_in_flight_end(void)
{
    if (g_reset_in_flight_depth > 0) {
        g_reset_in_flight_depth--;
    }
}
bool relay_authority_reset_in_flight(void) { return g_reset_in_flight_depth != 0; }
// Writer fence: the reset job brackets itself, and persist_reset_barrier() must run after the mark is set.
static int g_reset_job_depth = 0;
static int g_barrier_calls = 0;
static int g_barrier_saw_mark = 0;
void relay_authority_reset_job_enter(void) { g_reset_job_depth++; }
static int g_last_erases_kiln_nvs = -1;
void relay_authority_reset_set_erases_kiln_nvs(bool erases) { g_last_erases_kiln_nvs = erases ? 1 : 0; }
/* Real try_begin refuses while a reset mark is held (covered by test_link_watchdog.c). Many tests here run several
 * successful resets back to back without a reboot, so this fake refuses only when a test asks it to. */
static bool g_stub_try_begin_enforce = false;
bool relay_authority_reset_try_begin(bool erases_kiln_nvs)
{
    if (g_stub_try_begin_enforce && g_reset_in_flight_depth != 0) {
        return false;
    }
    relay_authority_reset_set_erases_kiln_nvs(erases_kiln_nvs);
    relay_authority_reset_in_flight_begin();
    return true;
}
void relay_authority_reset_job_exit(void) { g_reset_job_depth--; }
void persist_reset_barrier(void)
{
    g_barrier_calls++;
    if (g_reset_in_flight_depth != 0) {
        g_barrier_saw_mark++;
    }
}

// safety_link.h -- never actually invoked by any test here (ota_http_safety is
// left NULL for every test -- ota_http_start()'s io_or_null/safety_or_null
// arguments), but must resolve.
esp_err_t safety_link_get_status(SafetyLinkClass *link, safety_link_status_t *out)
{ (void)link; if (out) memset(out, 0, sizeof(*out)); return ESP_FAIL; }
esp_err_t safety_link_get_peer_version_status(SafetyLinkClass *link, bool *out_known, bool *out_compatible,
                                              uint16_t *out_protocol, uint16_t *out_min_compatible)
{
    (void)link;
    if (out_known) *out_known = false;
    if (out_compatible) *out_compatible = false;
    if (out_protocol) *out_protocol = 0;
    if (out_min_compatible) *out_min_compatible = 0;
    return ESP_FAIL;
}
static bool s_j7_stub_link_up = false;
static bool s_j7_stub_peer_known = true;
static uint8_t s_j7_stub_flags = 0;
static float s_j7_stub_temp = 0.0f;
static uint16_t s_j7_stub_age = 0;
esp_err_t safety_link_get_j7_sample(SafetyLinkClass *link, bool *out_link_up, bool *out_peer_known,
                                    uint16_t *out_peer_protocol, bool *out_peer_compatible, uint8_t *out_flags,
                                    float *out_tc_temp_c,
                                    uint16_t *out_age_ms)
{
    (void)link;
    *out_link_up = s_j7_stub_link_up;
    *out_peer_known = s_j7_stub_peer_known;
    *out_peer_protocol = 18; /* bench Pico: below protocol 19, must still count */
    *out_peer_compatible = false; /* v18 peer: the raw config-write J7 rule ignores compatibility */
    *out_flags = s_j7_stub_flags;
    *out_tc_temp_c = s_j7_stub_temp;
    *out_age_ms = s_j7_stub_age;
    return ESP_OK;
}
esp_err_t safety_link_send_announce_reboot(SafetyLinkClass *link) { (void)link; return ESP_OK; }

// Guard audit 2026-10-14 A1: controllable DIAG trip-reason read for sw_reset_http.c's S9 gate.
static bool g_stub_diag_fresh = false;
static uint8_t g_stub_diag_reason = 0;
esp_err_t safety_link_get_diag_trip_reason(SafetyLinkClass *link, bool *out_fresh, uint8_t *out_reason)
{
    (void)link;
    *out_fresh = g_stub_diag_fresh;
    *out_reason = g_stub_diag_reason;
    return ESP_OK;
}

// safety_link.h -- SAFETY_CMD_REBOOT (0x29). Never actually invoked by any
// test here: sw_reset_http.c's own s_safety stays NULL (sw_reset_http_start()
// is never called in this suite), so the handler takes its NO_LINK branch.
// The ESP-side SEQUENCING this stub would otherwise be needed for is covered
// without it, by testing sw_reset_classify_pico_outcome() directly -- see
// test_sw_reset_pico_outcome_mapping(). Same "must resolve, never called"
// role as the safety_link_get_status() stub above.
esp_err_t safety_link_send_reboot(SafetyLinkClass *link, safety_link_reboot_outcome_t *out_outcome,
                                   uint8_t *out_reason_code, uint8_t *out_boot_id_before,
                                   uint8_t *out_boot_id_after)
{
    (void)link;
    (void)out_reason_code;
    (void)out_boot_id_before;
    (void)out_boot_id_after;
    if (out_outcome) *out_outcome = SAFETY_LINK_REBOOT_OUTCOME_NO_REPLY;
    return ESP_OK;
}
static int s_rb_send_calls = 0;
static int s_rb_claim_held_during_send = 0;
static int s_rb_state_in_progress_during_send = 0;
esp_err_t safety_link_send_rollback_ex(SafetyLinkClass *link, safety_link_rollback_outcome_t *out_outcome,
                                        uint8_t *out_reason_code)
{
    (void)link;
    (void)out_reason_code;
    /* OW-02: only the worker-body test calls this; it records that the claim and IN_PROGRESS state are
     * still held while the attempt runs. */
    s_rb_send_calls++;
    s_rb_claim_held_during_send = (s_update_claim != OTA_UPDATE_NONE);
    s_rb_state_in_progress_during_send = (ota_http_pico_rollback_async.state == OTA_PICO_ROLLBACK_ASYNC_IN_PROGRESS);
    if (out_outcome) *out_outcome = SAFETY_LINK_ROLLBACK_OUTCOME_LINK_DOWN;
    return ESP_OK;
}

// run_state.h
bool run_state_boot_record_interrupted(void) { return false; }
bool run_state_boot_interrupted_latched(void) { return false; }
void run_state_boot_interrupted_consume(void) {}

// zones_http.h -- thermo_count=0 keeps ota_http_check_interlocks()'s per-zone
// loop a no-op for every test in this file (none of them cares about zone
// temperature/relay state -- only the ORDER interlocks run in relative to
// auth, decision 3's actual subject).
static uint8_t s_fake_thermo_count = 0; /* settable: the update-gate test turns one zone on */
uint8_t zones_config_get_thermo_count(void) { return s_fake_thermo_count; }

// B2 (opus review, 2026-08-27): ota_http_check_interlocks() now refuses
// early while a zone current sweep is active -- see
// zones_current_sweep_is_active()'s doc comment (zones_http.h). A settable
// stub (default false) so this file's existing interlock-ordering tests are
// unaffected, and test_ota_http_check_interlocks_refuses_during_zone_sweep()
// below can exercise the new refusal itself.
static bool s_test_sweep_active = false;
bool zones_current_sweep_is_active(void) { return s_test_sweep_active; }
static bool s_test_gcal_active = false;
bool ct_guided_cal_http_is_active(void) { return s_test_gcal_active; }
bool zones_config_get_relay_mask(uint8_t zone_index, uint8_t *out_mask)
{ (void)zone_index; if (out_mask) *out_mask = 0; return false; }
float zones_config_apply_cal(uint8_t zone_index, float raw_c) { (void)zone_index; return raw_c; }
static uint8_t s_fake_zone_thermo_mask = 1u;
bool zones_config_get_thermo_mask(uint8_t zone_index, uint8_t *out_mask) { (void)zone_index; if (out_mask) *out_mask = s_fake_zone_thermo_mask; return true; }
/* HIGH-2: the interlock reads a zone through thermo_zone_raw_with_j7(); the stub records the mask it was asked for and
 * answers from a settable validity (default invalid, as before). */
static uint8_t s_zone_raw_mask_seen = 0;
static bool s_zone_raw_valid = false;
static float s_zone_raw_c = 25.0f;
/* HOTSAVE: when s_raw_by_mask_mode is set, mask 8 (the Pico's J7) and every other mask answer separately. */
static bool s_raw_by_mask_mode = false;
static bool s_raw_j7_valid = false;
static float s_raw_j7_c = 0.0f;
static bool s_raw_ch_override = false; /* L4: channels answer separately by mask 1/2/4 */
static bool s_raw_ch_valid[3];
static float s_raw_ch_c[3];
float thermo_zone_raw_with_j7(const MAX31856Reading *r, size_t n, uint8_t m, bool *v)
{
    (void)r; (void)n;
    s_zone_raw_mask_seen = m;
    if (s_raw_ch_override && (m == 1u || m == 2u || m == 4u)) {
        const int ci = (m == 1u) ? 0 : (m == 2u) ? 1 : 2;
        if (v) *v = s_raw_ch_valid[ci];
        return s_raw_ch_valid[ci] ? s_raw_ch_c[ci] : NAN;
    }
    if (s_raw_by_mask_mode && m == 8u) {
        if (v) *v = s_raw_j7_valid;
        return s_raw_j7_valid ? s_raw_j7_c : NAN;
    }
    if (v) *v = s_zone_raw_valid;
    return s_zone_raw_valid ? s_zone_raw_c : NAN;
}

// thermo_owner.h / kiln_io_owner.h -- never reached (thermo_count == 0 above
// skips the loop that would call these), must resolve.
// docs/HTTP_HANDLER_OWNERSHIP.md Batch A (2026-09-22) routed
// ota_http_check_interlocks() through these owner accessors instead of
// MAX31856_read_all()/kiln_io_read() directly -- stubs renamed to match.
esp_err_t thermo_owner_command_read_all(MAX31856Reading *out, size_t max_readings, size_t *out_count)
{ (void)out; (void)max_readings; if (out_count) *out_count = 0; return ESP_FAIL; }
static esp_err_t s_fake_io_read_result = ESP_FAIL;
static uint8_t s_fake_io_relay_shadow = 0; // settable: bits 0..3 are K1..K4 energized
esp_err_t kiln_io_owner_command_read(kiln_io_state_t *out)
{ if (out) { memset(out, 0, sizeof(*out)); out->relay_shadow = s_fake_io_relay_shadow; } return s_fake_io_read_result; }

// ota_pico_relay.h -- never called by ota_http.c's own tests, but review
// finding D6 adds a direct test of pico_img_stage.c (linked in for real,
// see build_host_tests.ps1's cmd8) below, which needs a non-NULL partition
// to stage into. Sized generously (1 MiB) so ordinary test payloads never
// trip the "too large" path by accident.
static esp_partition_t s_fake_pico_img_partition = {
    .address = 0, .size = 0x100000u, .label = "pico_img", .type = 1, .subtype = 0, .encrypted = false,
};
const esp_partition_t *ota_pico_img_partition(void) { return &s_fake_pico_img_partition; }
const char *ota_pico_relay_phase_str(ota_pico_relay_phase_t phase) { (void)phase; return "idle"; }
static bool s_fake_relay_start_rc = false;
static int s_fake_relay_start_calls = 0;
bool ota_pico_relay_start(SafetyLinkClass *link, uint32_t image_length, uint32_t image_crc32,
                          const char *version16_or_null, const uint8_t image_sha256_or_null[32])
{
    (void)link; (void)image_length; (void)image_crc32; (void)version16_or_null; (void)image_sha256_or_null;
    s_fake_relay_start_calls++;
    return s_fake_relay_start_rc;
}
void ota_pico_relay_get_status(ota_pico_relay_status_t *out) { if (out) memset(out, 0, sizeof(*out)); }

// wifi_provision_http.h -- ota_http_start()/factory_reset_http_start() both
// call this; NULL makes both bail out (ESP_ERR_INVALID_STATE) right after
// doing whatever RAM-only setup they needed (ota_http_start()'s mutex/state
// init already ran by the time it checks this -- see that function's own
// body), before touching an httpd handle this stub cannot provide.
static httpd_handle_t s_fake_http_server = NULL;
httpd_handle_t wifi_provision_http_get_server(void) { return s_fake_http_server; }

// boot_guard.h
static bool s_stub_recovery_mode = false;
static bool s_stub_mark_healthy_result = true;
static int s_stub_mark_healthy_calls = 0;
bool boot_guard_is_recovery_mode(void) { return s_stub_recovery_mode; }
bool boot_guard_mark_healthy(void) { s_stub_mark_healthy_calls++; return s_stub_mark_healthy_result; }
// Test-controllable so ota_boot_guard_reset_post_handler()'s success/failure
// reporting can be exercised without pulling in the real boot_guard.c (its
// own NVS-backed clear-and-verify sequence is covered directly by
// test_boot_guard.c) -- see run_test_ota_http()'s reset before each test.
static bool s_stub_boot_guard_reset_verified = true;
static uint32_t s_stub_boot_guard_count = 0;
bool boot_guard_reset_counter(void) { return s_stub_boot_guard_reset_verified; }
uint32_t boot_guard_get_boot_count(void) { return s_stub_boot_guard_count; }
// Test-controllable third state (present/value/absent) so the handlers'
// persisted_count field -- added so a caller can tell "really cleared just
// now" apart from boot_count's fixed-for-the-boot value -- can be exercised
// without the real NVS-backed boot_guard.c (covered directly by
// test_boot_guard.c's own persisted-count tests).
static bool s_stub_boot_guard_persisted_available = true;
static uint32_t s_stub_boot_guard_persisted_count = 0;
bool boot_guard_get_persisted_count(uint32_t *out_count)
{
    if (!s_stub_boot_guard_persisted_available) {
        return false;
    }
    *out_count = s_stub_boot_guard_persisted_count;
    return true;
}

// web_encoding.h -- only reached from page GET handlers, never called here.
bool web_client_accepts_gzip(httpd_req_t *req) { (void)req; return true; }
esp_err_t web_send_gzip_not_acceptable(httpd_req_t *req, const char *tag, const char *page_name)
{ (void)req; (void)tag; (void)page_name; return ESP_OK; }
void web_set_asset_cache_headers(httpd_req_t *r) { (void)r; }

// ota_interlock.h / heat_interlock.h -- linked for real (see
// build_host_tests.ps1's 8th step) EXCEPT heat_interlock_check(), which
// ota_http.c's ota_http_heat_blocked_by_update() calls and no test here
// reaches; stubbed trivially so the link doesn't need heat_interlock.c too.
static bool s_last_heat_snap_fetch_busy;
heat_interlock_result_t heat_interlock_check(const heat_interlock_snapshot_t *snap, char *reason_out,
                                             size_t reason_cap)
{
    s_last_heat_snap_fetch_busy = snap != NULL && snap->fetch_busy;
    if (reason_out && reason_cap) reason_out[0] = '\0';
    return (snap != NULL && snap->fetch_busy) ? HEAT_INTERLOCK_REFUSED : HEAT_INTERLOCK_OK;
}

// ---------------------------------------------------------------------------
// esp_http_server.h stub bodies -- httpd_req_get_hdr_value_len/_str are
// TEST-CONTROLLABLE (a tiny field->value map a test populates before calling
// a handler), everything else is a fixed no-op that also records the LAST
// error code/message sent, which the ordering tests (decision 3) use to
// confirm which stage of reset_post_handler actually ran.
// ---------------------------------------------------------------------------

#define STUB_HDR_MAX 4
// value[] widened from 80 to 300 (2026-09-17, Finding 3 coverage) so a test
// can stage a Cookie header >= the OLD fixed 128-byte httpd-stack buffer
// http_auth_extract_session_token() used to copy it into -- this is host-
// test fixture storage on the test binary's own stack/data, not the ESP
// httpd task's 8 KB stack, so it is not subject to that stack budget.
typedef struct { const char *field; char value[300]; bool set; } stub_hdr_t;
static stub_hdr_t s_stub_hdrs[STUB_HDR_MAX];

static void stub_headers_reset(void)
{
    memset(s_stub_hdrs, 0, sizeof(s_stub_hdrs));
}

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

// Registration capture (test_ota_http_refusals.c): every (uri, method, handler) the code under test registers.
#define STUB_REG_MAX 64
static struct { char uri[96]; int method; void *handler; } s_reg[STUB_REG_MAX];
static int s_reg_count = 0;
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri_handler)
{
    (void)handle;
    if (s_reg_count < STUB_REG_MAX && uri_handler) {
        strncpy(s_reg[s_reg_count].uri, uri_handler->uri, sizeof(s_reg[0].uri) - 1);
        s_reg[s_reg_count].method = (int)uri_handler->method;
        s_reg[s_reg_count].handler = (void *)uri_handler->handler;
        s_reg_count++;
    }
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { (void)r; (void)type; return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{ (void)r; (void)field; (void)value; return ESP_OK; }
// opus-review finding 3's tests below (ota_pico_rollback_status_get_handler(),
// the async POST returning promptly) need to see what a handler actually
// sent, not just whether it returned ESP_OK -- s_last_err_code/_msg above
// only capture the httpd_resp_send_err() path. Same capture shape, for the
// ordinary httpd_resp_send()/httpd_resp_set_status() path.
static char s_last_resp_body[512] = "";
static char s_last_resp_status[32] = "";
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long long buf_len)
{
    (void)r;
    size_t n = (buf_len < 0) ? (buf ? strlen(buf) : 0) : (size_t)buf_len;
    if (n >= sizeof(s_last_resp_body)) {
        n = sizeof(s_last_resp_body) - 1;
    }
    if (buf && n > 0) {
        memcpy(s_last_resp_body, buf, n);
    }
    s_last_resp_body[n] = '\0';
    return ESP_OK;
}
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *buf, size_t buf_len) { (void)r; (void)buf; (void)buf_len; return ESP_OK; }

static int s_last_err_code = 0;
static char s_last_err_msg[256] = "";
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    (void)r;
    s_last_err_code = (int)error;
    if (msg) {
        strncpy(s_last_err_msg, msg, sizeof(s_last_err_msg) - 1);
        s_last_err_msg[sizeof(s_last_err_msg) - 1] = '\0';
    } else {
        s_last_err_msg[0] = '\0';
    }
    return ESP_OK;
}
esp_err_t httpd_resp_send_custom_err(httpd_req_t *r, const char *status, const char *msg)
{
    (void)httpd_resp_set_status(r, status);
    return httpd_resp_send(r, msg, HTTPD_RESP_USE_STRLEN);
}
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status)
{
    (void)r;
    if (status) {
        strncpy(s_last_resp_status, status, sizeof(s_last_resp_status) - 1);
        s_last_resp_status[sizeof(s_last_resp_status) - 1] = '\0';
    } else {
        s_last_resp_status[0] = '\0';
    }
    return ESP_OK;
}
// Records the last success-path body so a test can assert on its WORDING,
// not just on the absence of an error code. Added 2026-09-09 for
// test_sw_reset_body_does_not_claim_trip_clearing(); every pre-existing
// caller is unaffected (this only ever writes to a file-static buffer).
static char s_last_sendstr_body[1024];
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    (void)r;
    s_last_sendstr_body[0] = '\0';
    if (s) {
        strncpy(s_last_sendstr_body, s, sizeof(s_last_sendstr_body) - 1);
        s_last_sendstr_body[sizeof(s_last_sendstr_body) - 1] = '\0';
    }
    return ESP_OK;
}
// Body source for the factory-reset late-check test; NULL (default) keeps the old "no body" behavior.
static const char *s_fake_recv_body = NULL;
static size_t s_fake_recv_off = 0;
// Binary body source (NULL = off): serves s_fake_recv_bin_len bytes from s_fake_recv_bin (or zeros when
// s_fake_recv_bin is NULL), at most s_fake_recv_max_chunk per call, and returns -1 once
// s_fake_recv_fail_after bytes were served (>=0). Takes precedence over s_fake_recv_body.
static const unsigned char *s_fake_recv_bin = NULL;
static size_t s_fake_recv_bin_len = 0;
static size_t s_fake_recv_bin_off = 0;
static size_t s_fake_recv_max_chunk = 4096;
static long s_fake_recv_fail_after = -1;
static int s_fake_recv_calls = 0;
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
    (void)r;
    s_fake_recv_calls++;
    if (s_fake_recv_bin_len > 0) {
        if (s_fake_recv_fail_after >= 0 && (long)s_fake_recv_bin_off >= s_fake_recv_fail_after) return -1;
        size_t left = s_fake_recv_bin_len - s_fake_recv_bin_off;
        size_t n = left < buf_len ? left : buf_len;
        if (n > s_fake_recv_max_chunk) n = s_fake_recv_max_chunk;
        if (s_fake_recv_fail_after >= 0 && s_fake_recv_bin_off + n > (size_t)s_fake_recv_fail_after) {
            n = (size_t)s_fake_recv_fail_after - s_fake_recv_bin_off;
        }
        if (s_fake_recv_bin) memcpy(buf, s_fake_recv_bin + s_fake_recv_bin_off, n); else memset(buf, 0, n);
        s_fake_recv_bin_off += n;
        return (int)n;
    }
    if (!s_fake_recv_body) {
        return 0;
    }
    size_t left = strlen(s_fake_recv_body) - s_fake_recv_off;
    size_t n = left < buf_len ? left : buf_len;
    memcpy(buf, s_fake_recv_body + s_fake_recv_off, n);
    s_fake_recv_off += n;
    return (int)n;
}

// ---------------------------------------------------------------------------
// Test helpers
// ---------------------------------------------------------------------------

// The AP-password HMAC scheme (context strings, nonce, per-context lockout,
// ota_http_verify_request()) was retired 2026-09-29 -- WEB_AUTH_PLAN.md item
// 2b, owner decision "Retire; open when login off". The tests that used to
// live here (context-string-length bound, empty-password refusal, BOOT-
// button bypass ordering, cross-context MAC rejection, per-context lockout
// isolation) exercised exactly that removed mechanism and are gone with it.
// route_tier_table.h's ADMIN tier is now the only gate on these routes, on
// or off, same as every other ADMIN route -- covered by the existing ADMIN-
// tier host tests (http_auth_http.c's own suite), not by this file.

static void test_authenticated_request_does_reach_interlock(void)
{
    TEST_SECTION("reset_post_handler -- a request reaches the interlock check (auth is ADMIN-tier only now)");
    stub_headers_reset(); // no X-Ota-Mac header needed any more -- ADMIN tier is the only gate
    g_probe_interlock_called = false;
    s_last_err_code = 0;
    s_last_err_msg[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "reset_post_handler must always return ESP_OK");
    TEST_CHECK(s_last_err_code != 400, "no request here is refused at a (removed) auth-header step");
    TEST_CHECK(g_probe_interlock_called,
              "the interlock check runs for an ordinary request -- proving reset_post_handler() still "
              "reaches profile_executor_get_status() now that the auth-header step is gone");
}

static void test_recovery_boot_set_failed_restores_boot_target(void)
{
    TEST_SECTION("recovery_boot -- SET_FAILED restores the running boot target and answers 500, not a clean 409");
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK; /* relay_shadow == 0: relays off */
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    stub_headers_reset();
    stub_header_set("X-Ota-Ack-No-Safety", "1"); /* no safety link in this fixture */
    s_fake_select_result = RECOVERY_SWITCH_SET_FAILED;
    s_fake_restore_calls = 0;
    s_last_resp_status[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_recovery_boot_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "ota_recovery_boot_post_handler must always return ESP_OK");
    TEST_CHECK(s_fake_restore_calls == 1,
              "SET_FAILED may already have erased otadata -- the handler must call recovery_switch_restore_running()");
    TEST_CHECK(strncmp(s_last_resp_status, "500", 3) == 0,
              "SET_FAILED is a 500, never the 409 that claims nothing was written");

    /* A plain refusal (image invalid) wrote nothing and must NOT restore. */
    s_fake_select_result = RECOVERY_SWITCH_INVALID;
    s_fake_restore_calls = 0;
    s_last_resp_status[0] = '\0';
    (void)ota_recovery_boot_post_handler(&req);
    TEST_CHECK(s_fake_restore_calls == 0, "INVALID writes nothing, so no restore");
    TEST_CHECK(strncmp(s_last_resp_status, "409", 3) == 0, "INVALID stays a 409");

    s_fake_select_result = RECOVERY_SWITCH_NOT_PRESENT;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_factory_reset_refused_by_system_mode_gate_during_firing(void)
{
    TEST_SECTION("reset_post_handler -- system_mode_gate refuses with a 409 while a firing is active (owner Q3, 2026-09-25)");
    g_stub_profile_state = PROFILE_EXEC_RUNNING;
    stub_headers_reset();

    g_probe_interlock_called = false;
    s_last_resp_status[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "reset_post_handler must always return ESP_OK");
    TEST_CHECK(strcmp(s_last_resp_status, "409 Conflict") == 0,
              "system_mode_gate's refusal is a distinct 409, never the OTA interlock's 428");
    TEST_CHECK(!g_probe_interlock_called,
              "the system_mode_gate check runs BEFORE the OTA interlock check and short-circuits it -- "
              "unconditional, unlike the interlock's ack-header escape hatch");

    g_stub_profile_state = PROFILE_EXEC_IDLE;
}

// ---------------------------------------------------------------------------
// B2 (opus review, 2026-08-27) -- ota_http_check_interlocks() must refuse,
// specifically because of the sweep and BEFORE ever consulting profile/
// autotune/link state, while zones_current_sweep_is_active() is true.
// ---------------------------------------------------------------------------

static void test_check_interlocks_refuses_during_zone_sweep(void)
{
    TEST_SECTION("ota_http_check_interlocks() refuses while a zone current sweep is active (B2)");
    g_probe_interlock_called = false;
    s_test_sweep_active = true;

    char reason[OTA_INTERLOCK_REASON_MAX];
    reason[0] = '\0';
    ota_interlock_result_t r = ota_http_check_interlocks(false, reason, sizeof(reason));

    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "a live zone sweep must refuse the update, not merely warn");
    TEST_CHECK(strstr(reason, "sweep") != NULL, "the refusal reason must name the sweep, not a generic message");
    TEST_CHECK(!g_probe_interlock_called,
              "the sweep-active check must short-circuit BEFORE profile_executor_get_status() runs -- "
              "cheapest and orthogonal to kiln state, same reasoning as the update-mutex check");

    s_test_sweep_active = false;
}

static void test_check_interlocks_refuses_during_guided_ct_cal(void)
{
    TEST_SECTION("ota_http_check_interlocks() refuses while a guided CT calibration is active");
    g_probe_interlock_called = false;
    s_test_gcal_active = true;

    char reason[OTA_INTERLOCK_REASON_MAX];
    reason[0] = '\0';
    ota_interlock_result_t r = ota_http_check_interlocks(false, reason, sizeof(reason));

    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "a live guided CT calibration must refuse the update");
    TEST_CHECK(strstr(reason, "CT calibration") != NULL, "the refusal reason must name the calibration");
    TEST_CHECK(!g_probe_interlock_called, "short-circuits before the profile/autotune snapshot");

    s_test_gcal_active = false;
    reason[0] = '\0';
    g_probe_interlock_called = false;
    (void)ota_http_check_interlocks(false, reason, sizeof(reason));
    TEST_CHECK(strstr(reason, "CT calibration") == NULL, "idle calibration does not refuse");
}

// Owner decision 2026-11-27: the firmware-update gate skips the zone
// temperature check (an open thermocouple must not block an update) but
// refuses on ANY energized or unreadable relay. Exercises the real snapshot
// glue in ota_http.c, not just the pure ota_interlock_check().
// Owner decision 2026-12-26 ("don't lock any settings while idle"): the settings gates (zone-config write, backup
// restore, factory reset, kiln config apply) have NO temperature rule. A hot working zone, a hot J7, a faulted zone and
// a stale J7 all pass while idle; an energized or unreadable relay, a running profile and a down link still refuse.
// Owner 2026-12-26 (HOTSAVE): the live-reading source for the max-temperature value check. Hottest VALID RAW reading
// among the active zones' own sensors and the Pico's J7; a faulted/missing one is not counted; none valid -> false.
static void test_live_hottest_for_ceiling(void)
{
    TEST_SECTION("ota_http_live_hottest_for_ceiling -- hottest valid raw reading of ALL working channels plus J7 (L4), sentence names the lowest saving value (L1)");
    s_raw_by_mask_mode = true;
    s_fake_thermo_count = 1;
    s_fake_zone_thermo_mask = 1u;
    s_zone_raw_valid = true; /* channel 0 */
    s_zone_raw_c = 700.0f;
    s_raw_j7_valid = true;
    s_raw_j7_c = 900.0f;
    float hot = 0.0f;
    char text[160];
    TEST_CHECK(ota_http_live_hottest_for_ceiling(&hot, text, sizeof(text)) && hot == 900.0f,
               "the J7 (the Pico's own thermocouple) counts and the hottest wins");
    char want[64];
    snprintf(want, sizeof(want), "to %.0f %s or more",
             (double)ceilf(unit_pref_convert(910.0f, unit_pref_get(), UNIT_PREF_KIND_ABSOLUTE)), unit_pref_suffix(unit_pref_get()));
    TEST_CHECK(strstr(text, "The kiln is at ") != NULL && strstr(text, want) != NULL && strstr(text, "after the kiln cools") != NULL,
               "the sentence names the lowest saving value: the reading plus 10 C, rounded up in the selected unit");
    s_raw_j7_valid = false;
    TEST_CHECK(ota_http_live_hottest_for_ceiling(&hot, text, sizeof(text)) && hot == 700.0f,
               "a faulted/stale J7 is not counted: the zone reading answers");
    s_zone_raw_valid = false;
    text[0] = '\0';
    TEST_CHECK(!ota_http_live_hottest_for_ceiling(&hot, text, sizeof(text)) && text[0] == '\0',
               "no valid reading at all: false and no sentence (never refuses)");
    /* L4: the current wiring is irrelevant -- a factory-reset board (zone count 0) with a hot channel 2 is judged on it */
    s_fake_thermo_count = 0;
    s_fake_zone_thermo_mask = 0u;
    s_raw_ch_override = true;
    s_raw_ch_valid[2] = true;
    s_raw_ch_c[2] = 850.0f;
    TEST_CHECK(ota_http_live_hottest_for_ceiling(&hot, text, sizeof(text)) && hot == 850.0f,
               "L4: an unassigned channel's reading counts (zone count 0 after a factory reset)");
    s_raw_ch_valid[2] = false; /* faulted / open / over-range / stale */
    TEST_CHECK(!ota_http_live_hottest_for_ceiling(&hot, text, sizeof(text)), "L4: a faulted channel is not counted");
    s_raw_ch_override = false;
    s_raw_by_mask_mode = false;
    s_fake_thermo_count = 0;
    s_zone_raw_valid = false;
}

static void test_config_write_interlocks(void)
{
    TEST_SECTION("settings gates: hot or faulted kiln is never refused for temperature; relay/run/link still refuse "
                 "(owner 2026-12-26)");
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    SafetyLinkClass *saved_safety = ota_http_safety;
    static SafetyLinkClass fake_link;
    s_test_sweep_active = false;
    s_update_claim = OTA_UPDATE_NONE;
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_fake_thermo_count = 1;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK;
    s_fake_io_relay_shadow = 0;
    ota_http_safety = &fake_link;
    s_j7_stub_link_up = true;
    s_j7_stub_flags = SAFETY_FLAG_TEMP_VALID;
    s_j7_stub_temp = 1200.0f; /* hot safety thermocouple */
    s_j7_stub_age = 100;
    s_zone_raw_valid = true;
    s_zone_raw_c = 1300.0f; /* hot zone */

    char reason[OTA_INTERLOCK_REASON_MAX];
    reason[0] = '\0';
    ota_interlock_result_t r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "hot zone (1300 C) and hot J7 (1200 C), idle, relays off -> the settings gate allows it");
    r = ota_http_check_update_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "the update gate allows the same hot kiln");

    s_zone_raw_valid = false;
    s_j7_stub_age = 3001;
    r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "faulted zone and stale J7 (no reading at all) -> allowed, no 'no reading' refusal");
    s_j7_stub_age = 100;

    s_fake_io_relay_shadow = 0x08;
    reason[0] = '\0';
    r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED && strstr(reason, "relay") != NULL, "an energized relay refuses");
    s_fake_io_relay_shadow = 0;

    s_fake_io_read_result = ESP_FAIL;
    r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "an unreadable relay state refuses");
    s_fake_io_read_result = ESP_OK;

    g_stub_profile_state = PROFILE_EXEC_RUNNING;
    r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "a running profile refuses");
    g_stub_profile_state = PROFILE_EXEC_IDLE;

    s_test_sweep_active = true;
    r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "a running current sweep refuses");
    s_test_sweep_active = false;

    /* L6: software reset and factory reset: an UNREADABLE relay state does not refuse on a board with no zones, but a
     * relay that reads ON still does, and a configured zone still refuses on unreadable. */
    s_fake_thermo_count = 0;
    s_fake_io_read_result = ESP_FAIL;
    r = ota_http_check_reset_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "L6: reset gate, no zones, relay state unreadable: allowed");
    r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "L6: the ordinary gate still refuses an unreadable relay state with no zones");
    s_fake_io_read_result = ESP_OK;
    s_fake_io_relay_shadow = 0x01;
    r = ota_http_check_reset_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "L6: reset gate, no zones, a relay that is ON: refused");
    s_fake_io_relay_shadow = 0;
    s_fake_thermo_count = 1;
    s_fake_io_read_result = ESP_FAIL;
    r = ota_http_check_reset_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "L6: reset gate, a configured zone, relay state unreadable: refused");
    s_fake_io_read_result = ESP_OK;

    s_zone_raw_valid = false;
    s_fake_thermo_count = 0;
    s_fake_io_read_result = ESP_FAIL;
    s_j7_stub_link_up = false;
    ota_http_safety = saved_safety;
    s_io = saved_io;
}

static void test_update_interlocks_ignore_temperature_refuse_relays(void)
{
    TEST_SECTION("ota_http_check_update_interlocks() ignores an unreadable zone temperature, "
                 "refuses an energized or unreadable relay (owner 2026-11-27)");
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_test_sweep_active = false;
    s_update_claim = OTA_UPDATE_NONE;
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_fake_thermo_count = 1; /* zone 0 active, no thermo bus: temperature not available */
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK;
    s_fake_io_relay_shadow = 0;

    char reason[OTA_INTERLOCK_REASON_MAX];
    reason[0] = '\0';
    ota_interlock_result_t r = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "the general gate no longer judges a zone with no temperature (2026-12-26)");

    reason[0] = '\0';
    r = ota_http_check_update_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "update gate: idle, relays off, TC unreadable -> allowed");

    s_fake_io_relay_shadow = 0x08; /* K4: owned by no zone */
    reason[0] = '\0';
    r = ota_http_check_update_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED && strstr(reason, "relay") != NULL,
              "update gate: a relay no zone owns is energized -> refused");
    s_fake_io_relay_shadow = 0;

    s_fake_io_read_result = ESP_FAIL;
    r = ota_http_check_update_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "update gate: relay state unreadable -> refused");

    s_fake_io_read_result = ESP_OK;
    g_stub_profile_state = PROFILE_EXEC_RUNNING;
    r = ota_http_check_update_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "update gate: a running profile -> refused");

    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_fake_thermo_count = 0;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_check_interlocks_ok_when_no_sweep(void)
{
    TEST_SECTION("ota_http_check_interlocks() is unaffected when no sweep is running (B2 control case)");
    g_probe_interlock_called = false;
    s_test_sweep_active = false;

    char reason[OTA_INTERLOCK_REASON_MAX];
    reason[0] = '\0';
    ota_http_check_interlocks(false, reason, sizeof(reason));

    TEST_CHECK(g_probe_interlock_called,
              "with no sweep active, the check must proceed past the new gate into the real interlock logic");
}

// ---------------------------------------------------------------------------
// opus-review finding 3 -- POST /api/ota/pico/rollback used to block its one
// httpd worker task for up to ~6.3s inside safety_link_send_rollback_ex().
// It now hands the whole attempt to a background task (ota_pico_rollback_
// task()) and returns a 202 "pending" immediately; the outcome is polled
// from GET /api/ota/pico/rollback/status. xTaskCreate() is stubbed (this
// file's own header comment on esp_restart()) to accept the task but never
// actually run it, so a test that reaches the async branch and observes an
// immediate 202 response -- with safety_link_send_rollback_ex() never
// having been called synchronously -- is a direct proof the handler no
// longer blocks on it.
// ---------------------------------------------------------------------------

static SafetyLinkClass s_rollback_test_safety;

// Lets a test reach ota_pico_rollback_post_handler()'s interlock/mutex gate
// with one call (ADMIN tier is the only auth gate now -- no header to build).
static void set_pico_rollback_headers_for(const char *password)
{
    (void)password;
    stub_headers_reset();
    // Bypasses the "safety link is down" interlock refusal (safety_link_
    // get_status() is stubbed to always fail/return link_up=false in this
    // file) -- an operator acknowledgement, not part of authentication; see
    // ota_http_req_ack_no_safety()'s own doc comment in ota_http.c.
    stub_header_set("X-Ota-Ack-No-Safety", "1");
}

static void test_pico_rollback_post_returns_pending_without_blocking(void)
{
    TEST_SECTION("ota_pico_rollback_post_handler -- opus-review finding 3: returns 202 'pending' "
                 "immediately, WITHOUT calling safety_link_send_rollback_ex() synchronously");
    /* owner 2026-11-27 update gate: relays must read back off */
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK; /* relay_shadow == 0: relays off */
    s_test_sweep_active = false;
    s_update_claim = OTA_UPDATE_NONE; // ensure no earlier test left the mutex claimed
    memset(&s_rollback_test_safety, 0, sizeof(s_rollback_test_safety));
    ota_http_safety = &s_rollback_test_safety;
    memset(&ota_http_pico_rollback_async, 0, sizeof(ota_http_pico_rollback_async));

    set_pico_rollback_headers_for(g_stub_ap_password);
    s_last_resp_status[0] = '\0';
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_pico_rollback_post_handler(&req);

    ota_http_safety = NULL; // restore -- every other test in this file expects ota_http_safety == NULL

    TEST_CHECK(err == ESP_OK, "the handler itself always returns ESP_OK");
    TEST_CHECK(strcmp(s_last_resp_status, "202 Accepted") == 0,
              "202 Accepted, not the old synchronous 200/409/500 -- the request was accepted for "
              "async processing, the outcome is not known yet");
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"pending\"") != NULL,
              "the immediate body reports 'pending', not a final outcome");
    TEST_CHECK(ota_http_pico_rollback_async.state == OTA_PICO_ROLLBACK_ASYNC_IN_PROGRESS,
              "the assertion that can fail: the handler marks the async state IN_PROGRESS and hands "
              "off to the background task BEFORE returning -- if it fell back to calling safety_link_"
              "send_rollback_ex() synchronously (the old blocking behavior) this would instead already "
              "be DONE by the time the handler returns, defeating the entire point of this fix");
    TEST_CHECK(s_update_claim != OTA_UPDATE_NONE,
              "the update-claim mutex is still held across the async attempt -- it is the background "
              "task's job to release it (xTaskCreate() is stubbed to never actually run that task in "
              "this file, so the claim is expected to still be held here; a real board's task releases "
              "it once safety_link_send_rollback_ex() returns)");

    // Cleanup: this stub environment's xTaskCreate() never runs the task
    // that would normally release the claim, so release it here by hand --
    // otherwise every test after this one in the same process sees an
    // update "already in progress" that never clears.
    s_update_claim = OTA_UPDATE_NONE;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_pico_rollback_worker_is_created_once_and_rearmed(void)
{
    TEST_SECTION("OR-08: the Pico rollback worker is one static task created once; later POSTs only re-arm it");
    /* owner 2026-11-27 update gate: relays must read back off */
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK; /* relay_shadow == 0: relays off */
    s_test_sweep_active = false;
    memset(&s_rollback_test_safety, 0, sizeof(s_rollback_test_safety));
    ota_http_safety = &s_rollback_test_safety;
    set_pico_rollback_headers_for(g_stub_ap_password);
    httpd_req_t req;
    memset(&req, 0, sizeof(req));

    /* create fails: 500, claim released, handle stays NULL, nothing notified */
    s_ota_pico_rollback_task = NULL;
    s_update_claim = OTA_UPDATE_NONE;
    g_test_stub_static_task_fail = 1;
    int gives0 = g_test_stub_notify_gives;
    int xc0 = g_test_stub_xtaskcreate_calls;
    s_last_resp_status[0] = '\0';
    ota_pico_rollback_post_handler(&req);
    g_test_stub_static_task_fail = 0;
    TEST_CHECK(strstr(s_last_resp_status, "500") != NULL, "OR-08: static create failure answers 500");
    TEST_CHECK(s_update_claim == OTA_UPDATE_NONE, "OR-08: create failure releases the update claim");
    TEST_CHECK(s_ota_pico_rollback_task == NULL, "OR-08: failed create leaves the handle NULL for a retry");
    TEST_CHECK(g_test_stub_notify_gives == gives0, "OR-08: nothing notified after a failed create");

    /* retry creates once and notifies */
    int c0 = g_test_stub_static_task_creates;
    s_last_resp_status[0] = '\0';
    ota_pico_rollback_post_handler(&req);
    TEST_CHECK(strstr(s_last_resp_status, "202") != NULL, "OR-08: retry after a failed create is accepted");
    TEST_CHECK(g_test_stub_static_task_creates == c0 + 1, "OR-08: worker created exactly once");
    TEST_CHECK(g_test_stub_notify_gives == gives0 + 1, "OR-08: first POST notifies the worker");

    /* second POST (claim released by the worker): no new create, notified again */
    s_update_claim = OTA_UPDATE_NONE;
    s_last_resp_status[0] = '\0';
    ota_pico_rollback_post_handler(&req);
    TEST_CHECK(strstr(s_last_resp_status, "202") != NULL, "OR-08: second POST accepted");
    TEST_CHECK(g_test_stub_static_task_creates == c0 + 1, "OR-08: second POST does not create another task");
    TEST_CHECK(g_test_stub_notify_gives == gives0 + 2, "OR-08: second POST re-arms the same worker");
    TEST_CHECK(g_test_stub_xtaskcreate_calls == xc0, "OR-08: no heap-stack xTaskCreate on the rollback path");

    s_update_claim = OTA_UPDATE_NONE;
    ota_http_safety = NULL;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_pico_rollback_worker_body_runs_and_releases_claim(void)
{
    TEST_SECTION("OW-02: POST notifies the static worker; one run of the worker body stores the outcome, "
                 "then releases the update claim");
    /* owner 2026-11-27 update gate: relays must read back off */
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK; /* relay_shadow == 0: relays off */
    s_test_sweep_active = false;
    memset(&s_rollback_test_safety, 0, sizeof(s_rollback_test_safety));
    ota_http_safety = &s_rollback_test_safety;
    set_pico_rollback_headers_for(g_stub_ap_password);
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_ota_pico_rollback_task = NULL;
    s_update_claim = OTA_UPDATE_NONE;
    g_test_stub_notify_last = NULL;
    s_last_resp_status[0] = '\0';
    ota_pico_rollback_post_handler(&req);
    TEST_CHECK(strstr(s_last_resp_status, "202") != NULL, "OW-02: POST accepted");
    TEST_CHECK(s_ota_pico_rollback_task != NULL && g_test_stub_notify_last == s_ota_pico_rollback_task,
               "OW-02: the notify targets s_ota_pico_rollback_task");
    TEST_CHECK(s_update_claim != OTA_UPDATE_NONE, "OW-02: claim held until the worker runs");

    int calls0 = s_rb_send_calls;
    ota_pico_rollback_run(); /* one worker-loop iteration (the loop body after ulTaskNotifyTake) */
    TEST_CHECK(s_rb_send_calls == calls0 + 1, "OW-02: the worker body runs exactly one rollback attempt");
    TEST_CHECK(s_rb_claim_held_during_send && s_rb_state_in_progress_during_send,
               "OW-02: claim held and state IN_PROGRESS while the attempt runs");
    TEST_CHECK(ota_http_pico_rollback_async.state == OTA_PICO_ROLLBACK_ASYNC_DONE &&
                   ota_http_pico_rollback_async.outcome == SAFETY_LINK_ROLLBACK_OUTCOME_LINK_DOWN,
               "OW-02: the run stores DONE and the outcome");
    TEST_CHECK(s_update_claim == OTA_UPDATE_NONE, "OW-02: the claim is released after the run");

    /* ordering: the outcome store precedes ota_http_update_end() inside ota_pico_rollback_run() */
    const char *cands[] = {"../drivers/http/ota_http_pico.c", "App/drivers/http/ota_http_pico.c",
                           "firmware/KilnFW/App/drivers/http/ota_http_pico.c"};
    char *t = test_read_source_anchored(__FILE__, "../drivers/http/ota_http_pico.c", cands, 3);
    TEST_CHECK(t != NULL, "OW-02: ota_http_pico.c readable for the ordering scan");
    const char *body = t ? strstr(t, "static void ota_pico_rollback_run(void);") : NULL;
    body = body ? strstr(body + 10, "static void ota_pico_rollback_run(void)") : NULL; /* the definition */
    const char *store = body ? strstr(body, "ota_http_pico_rollback_async.state = OTA_PICO_ROLLBACK_ASYNC_DONE") : NULL;
    const char *rel = body ? strstr(body, "ota_http_update_end();") : NULL;
    TEST_CHECK(store != NULL && rel != NULL && store < rel,
               "OW-02: the DONE/outcome store comes before ota_http_update_end() in the worker body");
    free(t);

    s_update_claim = OTA_UPDATE_NONE;
    ota_http_safety = NULL;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_reboot_handlers_reply_only_after_task_created(void)
{
    TEST_SECTION("rollback / recovery_exit -- reply ok:true 'rebooting' only after the reboot task exists and "
                 "the boot-guard clear verified; otherwise 500 (campaign 9b LOW)");
    /* owner 2026-11-27 update gate: relays must read back off */
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK; /* relay_shadow == 0: relays off */
    httpd_req_t req;
    memset(&req, 0, sizeof(req));

    /* --- rollback: task creation fails -> 500, claim released, no ok:true --- */
    s_test_sweep_active = false;
    s_update_claim = OTA_UPDATE_NONE;
    memset(&s_rollback_test_safety, 0, sizeof(s_rollback_test_safety));
    ota_http_safety = &s_rollback_test_safety;
    s_fake_rollback_possible = true;
    set_pico_rollback_headers_for(g_stub_ap_password);
    s_stub_timer_start_once_result = ESP_FAIL; /* OR-03: timer arm fails */
    s_last_resp_status[0] = '\0';
    s_last_resp_body[0] = '\0';
    s_last_sendstr_body[0] = '\0';
    (void)ota_esp_rollback_post_handler(&req);
    TEST_CHECK(strncmp(s_last_resp_status, "500", 3) == 0, "rollback with a failed timer arm answers 500");
    TEST_CHECK(strstr(s_last_resp_body, "\"ok\":true") == NULL && strstr(s_last_sendstr_body, "\"ok\":true") == NULL,
               "rollback never claims ok:true when no reboot timer was armed");
    TEST_CHECK(s_update_claim == OTA_UPDATE_NONE, "rollback releases the update claim when the timer cannot be armed");

    /* --- rollback: success path still replies ok:true rebooting --- */
    s_stub_timer_start_once_result = ESP_OK;
    int timer_calls_before = s_stub_timer_start_once_calls;
    int task_calls_before = g_test_stub_xtaskcreate_calls;
    s_last_resp_status[0] = '\0';
    s_last_resp_body[0] = '\0';
    (void)ota_esp_rollback_post_handler(&req);
    TEST_CHECK(s_stub_timer_start_once_calls == timer_calls_before + 1, "OR-03: rollback arms exactly one one-shot timer");
    TEST_CHECK(s_stub_timer_last_timeout_us == 500000u, "OR-03: rollback reboot delay stays 500 ms");
    TEST_CHECK(g_test_stub_xtaskcreate_calls == task_calls_before, "OR-03: rollback creates no task");
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"rebooting\"") != NULL, "rollback success replies rebooting");
    TEST_CHECK(s_last_resp_status[0] == '\0', "rollback success keeps the default 200 status");
    s_update_claim = OTA_UPDATE_NONE;
    s_fake_rollback_possible = false;
    ota_http_safety = NULL;

    /* --- recovery_exit --- */
    s_stub_recovery_mode = true;
    s_stub_mark_healthy_result = true;
    g_test_stub_xtaskcreate_result = 0;
    s_last_resp_status[0] = '\0';
    s_last_sendstr_body[0] = '\0';
    (void)ota_recovery_exit_post_handler(&req);
    TEST_CHECK(strncmp(s_last_resp_status, "500", 3) == 0, "recovery_exit with a failed task create answers 500");
    TEST_CHECK(strstr(s_last_sendstr_body, "\"ok\":true") == NULL, "recovery_exit never claims ok:true without a task");

    g_test_stub_xtaskcreate_result = 1;
    s_stub_mark_healthy_result = false;
    s_last_resp_status[0] = '\0';
    s_last_sendstr_body[0] = '\0';
    (void)ota_recovery_exit_post_handler(&req);
    TEST_CHECK(strncmp(s_last_resp_status, "500", 3) == 0, "recovery_exit with an unverified boot-guard clear answers 500");
    TEST_CHECK(strstr(s_last_sendstr_body, "\"ok\":true") == NULL, "no ok:true when the clear did not verify");

    s_stub_mark_healthy_result = true;
    s_last_resp_status[0] = '\0';
    s_last_sendstr_body[0] = '\0';
    (void)ota_recovery_exit_post_handler(&req);
    TEST_CHECK(strstr(s_last_sendstr_body, "\"status\":\"rebooting\"") != NULL, "recovery_exit success replies rebooting");
    TEST_CHECK(s_last_resp_status[0] == '\0', "recovery_exit success keeps status 200");
    s_stub_recovery_mode = false;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

/* ET-02: source scan. The esp_timer task is registered with stack_margin once at boot (main_network_http.c),
 * never at rollback time (the rollback reboots 500 ms later so the row would never be readable). */
static void test_esp_timer_stack_margin_registered_at_boot_et02(void)
{
    TEST_SECTION("ET-02: esp_timer task stack_margin registration happens at boot, not in the rollback path");
    const char *c1[] = {"../main_network_http.c", "App/main_network_http.c", "firmware/KilnFW/App/main_network_http.c"};
    char *boot = test_read_source_anchored(__FILE__, "../main_network_http.c", c1, 3);
    TEST_CHECK(boot != NULL, "ET-02: main_network_http.c readable");
    if (boot) {
        const char *h = strstr(boot, "xTaskGetHandle(\"esp_timer\")");
        const char *r = strstr(boot, "stack_margin_register(\"esp_timer\"");
        TEST_CHECK(h != NULL && r != NULL && h < r, "ET-02: boot code resolves then registers the esp_timer task");
        TEST_CHECK(r != NULL && strstr(r, "CONFIG_ESP_TIMER_TASK_STACK_SIZE") != NULL && strstr(r, "CONFIG_ESP_TIMER_TASK_STACK_SIZE") < r + 80,
                   "ET-02: registered with CONFIG_ESP_TIMER_TASK_STACK_SIZE");
        free(boot);
    }
    const char *c2[] = {"../drivers/http/ota_http_esp.c", "App/drivers/http/ota_http_esp.c",
                        "firmware/KilnFW/App/drivers/http/ota_http_esp.c"};
    char *esp = test_read_source_anchored(__FILE__, "../drivers/http/ota_http_esp.c", c2, 3);
    TEST_CHECK(esp != NULL, "ET-02: ota_http_esp.c readable");
    if (esp) {
        TEST_CHECK(strstr(esp, "stack_margin_register(") == NULL && strstr(esp, "xTaskGetHandle(") == NULL,
                   "ET-02: no rollback-time esp_timer registration remains");
        free(esp);
    }
}

static void test_rollback_timer_create_failure_and_rearm_et03(void)
{
    TEST_SECTION("ota_esp_rollback_post_handler -- ET-03: esp_timer_create failure answers 500 and releases "
                 "the claim; a retry after a failed callback re-arms the same timer");
    /* owner 2026-11-27 update gate: relays must read back off */
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK; /* relay_shadow == 0: relays off */
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    s_test_sweep_active = false;
    s_update_claim = OTA_UPDATE_NONE;
    memset(&s_rollback_test_safety, 0, sizeof(s_rollback_test_safety));
    ota_http_safety = &s_rollback_test_safety;
    s_fake_rollback_possible = true;
    set_pico_rollback_headers_for(g_stub_ap_password);

    /* create failure: reset the lazily created static handle first */
    s_ota_rollback_reboot_timer = NULL;
    s_stub_timer_create_result = ESP_FAIL;
    s_last_resp_status[0] = '\0';
    s_last_resp_body[0] = '\0';
    s_last_sendstr_body[0] = '\0';
    int starts_before = s_stub_timer_start_once_calls;
    (void)ota_esp_rollback_post_handler(&req);
    TEST_CHECK(strncmp(s_last_resp_status, "500", 3) == 0, "ET-03: esp_timer_create failure answers 500");
    TEST_CHECK(strstr(s_last_resp_body, "\"ok\":true") == NULL && strstr(s_last_sendstr_body, "\"ok\":true") == NULL,
               "ET-03: no ok:true when the timer could not be created");
    TEST_CHECK(s_update_claim == OTA_UPDATE_NONE, "ET-03: create failure releases the OTA claim");
    TEST_CHECK(s_ota_rollback_reboot_timer == NULL, "ET-03: create failure leaves the handle NULL");
    TEST_CHECK(s_stub_timer_start_once_calls == starts_before, "ET-03: nothing is armed after a create failure");

    /* create ok: arms once */
    s_stub_timer_create_result = ESP_OK;
    int creates_before = s_stub_timer_create_calls;
    s_last_resp_body[0] = '\0';
    (void)ota_esp_rollback_post_handler(&req);
    TEST_CHECK(s_stub_timer_create_calls == creates_before + 1, "ET-03: timer created on first successful use");
    TEST_CHECK(s_stub_timer_start_once_calls == starts_before + 1, "ET-03: first request arms the timer");
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"rebooting\"") != NULL, "ET-03: success replies rebooting");

    /* the callback fails (stub reboot returns ESP_FAIL) and releases the claim; a retry re-arms */
    ota_rollback_reboot_timer_cb(NULL);
    TEST_CHECK(s_update_claim == OTA_UPDATE_NONE, "ET-03: failed callback released the claim");
    s_last_resp_body[0] = '\0';
    (void)ota_esp_rollback_post_handler(&req);
    TEST_CHECK(s_stub_timer_start_once_calls == starts_before + 2, "ET-03: retry after a failed callback re-arms");
    TEST_CHECK(s_stub_timer_create_calls == creates_before + 1, "ET-03: re-arm reuses the existing timer handle");
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"rebooting\"") != NULL, "ET-03: retry replies rebooting");

    s_update_claim = OTA_UPDATE_NONE;
    s_fake_rollback_possible = false;
    ota_http_safety = NULL;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_pico_rollback_status_reports_idle_before_any_request(void)
{
    TEST_SECTION("ota_pico_rollback_status_get_handler -- reports 'idle' before any rollback has "
                 "ever been requested this boot");
    memset(&ota_http_pico_rollback_async, 0, sizeof(ota_http_pico_rollback_async));
    ota_http_pico_rollback_async.state = OTA_PICO_ROLLBACK_ASYNC_IDLE;
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_pico_rollback_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"idle\"") != NULL, "reports idle");
}

static void test_pico_rollback_status_reports_pending_while_in_progress(void)
{
    TEST_SECTION("ota_pico_rollback_status_get_handler -- reports 'pending' while the background "
                 "task is still running");
    memset(&ota_http_pico_rollback_async, 0, sizeof(ota_http_pico_rollback_async));
    ota_http_pico_rollback_async.state = OTA_PICO_ROLLBACK_ASYNC_IN_PROGRESS;
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_pico_rollback_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"pending\"") != NULL, "reports pending");
}

// The mandatory "four-way outcome still reaches the operator" + "a timeout
// must never be reported as success" checks, now exercised through the
// STATUS endpoint (the outcome's new home) rather than the old synchronous
// POST response.
static void test_pico_rollback_status_reports_all_four_outcomes_honestly(void)
{
    TEST_SECTION("ota_pico_rollback_status_get_handler -- once DONE, all four honest outcomes "
                 "(refused-with-reason / accepted / link-down / unknown) reach the operator, and "
                 "UNKNOWN_TIMEOUT is never reported as success text");

    struct {
        safety_link_rollback_outcome_t outcome;
        uint8_t reason_code;
        const char *want_status;
        const char *want_ok;
    } cases[] = {
        { SAFETY_LINK_ROLLBACK_OUTCOME_LINK_DOWN, 0, "\"status\":\"link_down\"", "\"ok\":false" },
        { SAFETY_LINK_ROLLBACK_OUTCOME_SEND_FAILED, 0, "\"status\":\"send_failed\"", "\"ok\":false" },
        { SAFETY_LINK_ROLLBACK_OUTCOME_REFUSED, KILNLINK_ROLLBACK_RESULT_REASON_ARMED, "\"status\":\"refused\"",
          "\"ok\":false" },
        { SAFETY_LINK_ROLLBACK_OUTCOME_UNKNOWN_TIMEOUT, 0, "\"status\":\"unknown\"", "\"ok\":true" },
        { SAFETY_LINK_ROLLBACK_OUTCOME_ACCEPTED, 0, "\"status\":\"rebooting\"", "\"ok\":true" },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(&ota_http_pico_rollback_async, 0, sizeof(ota_http_pico_rollback_async));
        ota_http_pico_rollback_async.state = OTA_PICO_ROLLBACK_ASYNC_DONE;
        ota_http_pico_rollback_async.outcome = cases[i].outcome;
        ota_http_pico_rollback_async.reason_code = cases[i].reason_code;
        s_last_resp_body[0] = '\0';

        httpd_req_t req;
        memset(&req, 0, sizeof(req));
        esp_err_t err = ota_pico_rollback_status_get_handler(&req);

        TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
        TEST_CHECK(strstr(s_last_resp_body, cases[i].want_status) != NULL, "reports the right status field");
        TEST_CHECK(strstr(s_last_resp_body, cases[i].want_ok) != NULL, "reports the right ok field");
    }

    // The specific assertion this whole feature exists to guarantee: an
    // UNKNOWN_TIMEOUT body must never contain the word this code uses for a
    // real success ("rebooting"), and an ACCEPTED body must not claim
    // "unknown" -- i.e. the two are not accidentally sharing one template.
    memset(&ota_http_pico_rollback_async, 0, sizeof(ota_http_pico_rollback_async));
    ota_http_pico_rollback_async.state = OTA_PICO_ROLLBACK_ASYNC_DONE;
    ota_http_pico_rollback_async.outcome = SAFETY_LINK_ROLLBACK_OUTCOME_UNKNOWN_TIMEOUT;
    s_last_resp_body[0] = '\0';
    httpd_req_t req2;
    memset(&req2, 0, sizeof(req2));
    (void)ota_pico_rollback_status_get_handler(&req2);
    TEST_CHECK(strstr(s_last_resp_body, "\"status\":\"rebooting\"") == NULL,
              "UNKNOWN_TIMEOUT must NEVER be reported with the ACCEPTED path's 'rebooting' status");
}

// ---------------------------------------------------------------------------
// sw_reset_http.c -- owner request 2026-09-08's non-destructive reboot item.
// Exercised through the real (static, #include'd) sw_reset_post_handler(),
// same idiom as reset_post_handler() above. Every test authenticates for
// OTA_HTTP_CONTEXT_SW_RESET and sets X-Ota-Ack-No-Safety: 1 so it reaches
// PAST the "no safety link" precondition (ota_http_safety is NULL for the
// whole file -- see that stub's own comment) into the profile-state check
// that is this section's actual subject.
// ---------------------------------------------------------------------------

static bool sw_reset_authenticate(void)
{
    stub_headers_reset();
    stub_header_set("X-Ota-Ack-No-Safety", "1");
    return true;
}

// THE NEGATIVE-TEST TARGET (task's "test that matters most"): a firing in
// progress must refuse the reboot. Proven RED by temporarily changing
// sw_reset_post_handler()'s interlock call in sw_reset_http.c to
// `ota_interlock_result_t gate = OTA_INTERLOCK_OK;` (skipping
// ota_http_check_interlocks() entirely) -- with that edit in place this
// test's TEST_CHECK(gate != OTA_INTERLOCK_OK) / "reboot must be refused"
// line below fails: `s_last_err_code == 0 ("reboot must be refused while a
// firing (PROFILE_EXEC_RUNNING) is in progress")`. The edit was applied
// directly to sw_reset_http.c, this test rerun to confirm the failure and
// its exact message, then reversed by hand (the file was restored to match
// this pass's original edit exactly) and this test rerun again to confirm
// GREEN -- see this pass's report for the same red/green pair quoted
// verbatim. The driver file itself carries no trace of the temporary edit.
// Owner 2026-12-26: every caller of the interlock now requires every relay readable and off (no temperature rule), so a
// handler test that wants the gate to PASS must give it a readable kiln_io with all relays off.
static int s_gate_dummy_io;
static kiln_io_t *s_gate_saved_io;
static void test_gate_relays_off(void)
{
    s_gate_saved_io = s_io;
    s_io = (kiln_io_t *)&s_gate_dummy_io;
    s_fake_io_read_result = ESP_OK;
    s_fake_io_relay_shadow = 0;
}
static void test_gate_relays_restore(void)
{
    s_io = s_gate_saved_io;
    s_fake_io_read_result = ESP_FAIL;
}

static void test_sw_reset_refuses_during_firing(void)
{
    TEST_SECTION("sw_reset_post_handler -- refuses while a firing (PROFILE_EXEC_RUNNING) is in progress");
    sw_reset_authenticate();
    g_stub_profile_state = PROFILE_EXEC_RUNNING;
    s_last_err_code = 0;
    s_last_err_msg[0] = '\0';
    s_last_resp_status[0] = '\0';
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = sw_reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "sw_reset_post_handler must always return ESP_OK");
    // Interlock refusals go through httpd_resp_set_status()+httpd_resp_send()
    // (ota_http_send_interlock_refusal()), not httpd_resp_send_err() -- see
    // that function's own doc comment on the 409/428 split -- so the
    // refusal is observed via s_last_resp_status, not s_last_err_code.
    TEST_CHECK(strstr(s_last_resp_status, "409") != NULL,
              "reboot must be refused (409) while a firing (PROFILE_EXEC_RUNNING) is in progress");
    TEST_CHECK(g_probe_interlock_called, "the interlock check must actually have run");

    g_stub_profile_state = PROFILE_EXEC_IDLE; // restore for later tests
}

// Guard audit 2026-10-14 A1: sw_reset refuses with 409 while the Pico reports S9.
static void test_sw_reset_refuses_while_pico_s9_latched(void)
{
    TEST_SECTION("A1 sw_reset_post_handler -- 409 while the Pico reports S9 TRIP_INEFFECTIVE (fresh DIAG)");
    TEST_CHECK(sw_reset_s9_refusal_needed(true, SAFETY_LINK_TRIP_REASON_INEFFECTIVE),
               "fresh + reason 10 -> refuse");
    TEST_CHECK(!sw_reset_s9_refusal_needed(false, SAFETY_LINK_TRIP_REASON_INEFFECTIVE),
               "stale DIAG -> do not refuse");
    TEST_CHECK(!sw_reset_s9_refusal_needed(true, 6u), "S6a (main fault) is NOT refused");
    TEST_CHECK(!sw_reset_s9_refusal_needed(true, 0u), "no trip is NOT refused");

    sw_reset_authenticate();
    test_gate_relays_off();
    static int dummy_link;
    SafetyLinkClass *saved = s_safety;
    s_safety = (SafetyLinkClass *)&dummy_link;
    g_stub_diag_fresh = true;
    g_stub_diag_reason = SAFETY_LINK_TRIP_REASON_INEFFECTIVE;
    s_last_resp_status[0] = '\0';
    s_last_resp_body[0] = '\0';
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = sw_reset_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_status, "409") != NULL, "S9 latched -> 409");
    TEST_CHECK(strstr(s_last_sendstr_body, "S9") != NULL, "the refusal names S9");
    g_stub_diag_fresh = false;
    g_stub_diag_reason = 0;
    s_safety = saved;
    test_gate_relays_restore();
}

static void test_a1_pico_reason_mapping(void)
{
    TEST_SECTION("A1 Pico TRIP_INEFFECTIVE refusal reason mapping");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_REFUSED,
                                              KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE) ==
                   SW_RESET_PICO_REFUSED_S9,
               "reboot reason TRIP_INEFFECTIVE maps to REFUSED_S9");
    TEST_CHECK(strstr(sw_reset_pico_sentence(SW_RESET_PICO_REFUSED_S9), "S9") != NULL,
               "the REFUSED_S9 sentence names S9");
    TEST_CHECK(strstr(ota_http_pico_rollback_reason_str(KILNLINK_ROLLBACK_RESULT_REASON_TRIP_INEFFECTIVE),
                      "S9") != NULL,
               "rollback reason string names S9, not 'unknown reason'");
}

// Same property, the other running-shaped state: PAUSED is still a firing
// the operator can resume, not an ended one (ota_interlock.h's own doc
// comment on check #4).
static void test_sw_reset_refuses_while_paused(void)
{
    TEST_SECTION("sw_reset_post_handler -- refuses while a firing is PAUSED");
    sw_reset_authenticate();
    g_stub_profile_state = PROFILE_EXEC_PAUSED;
    s_last_resp_status[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    (void)sw_reset_post_handler(&req);

    TEST_CHECK(strstr(s_last_resp_status, "409") != NULL,
              "reboot must be refused while a firing is PAUSED, same as RUNNING");

    g_stub_profile_state = PROFILE_EXEC_IDLE;
}

// Autotune-active refusal -- the OTHER heat-in-progress state
// ota_interlock_check() gates on, independent of profile_state.
static void test_sw_reset_refuses_during_autotune(void)
{
    TEST_SECTION("sw_reset_post_handler -- refuses while autotune is active");
    sw_reset_authenticate();
    g_stub_autotune_active = true;
    s_last_resp_status[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    (void)sw_reset_post_handler(&req);

    TEST_CHECK(strstr(s_last_resp_status, "409") != NULL, "reboot must be refused while autotune is active");

    g_stub_autotune_active = false;
}

// Control case: idle kiln, correctly authenticated -> accepted (no error
// status set; sw_reset_post_handler()'s success path only ever calls
// httpd_resp_sendstr(), which this file's stub does not record as an error).
static void test_sw_reset_ok_when_idle(void)
{
    TEST_SECTION("sw_reset_post_handler -- accepted when idle (control case for the refusal tests above)");
    sw_reset_authenticate();
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_last_err_code = 0;

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = sw_reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "sw_reset_post_handler must always return ESP_OK");
    TEST_CHECK(s_last_err_code == 0, "an idle kiln's reboot request must not be refused");
}

// WELD-REPORT: K4 may still be closed for up to 12 s after a firing (the stuck-relay look). DONE passes every gate, so
// each way to a restart must end that look itself.
static void test_restart_opens_k4_held_after_a_firing(void)
{
    TEST_SECTION("WELD-REPORT: software reset, factory reset and every update claim end the K4 hold of a firing that just ended; a refused one does not");
    httpd_req_t req;
    sw_reset_authenticate();
    test_gate_relays_off();
    g_stub_weld_hold = true;
    g_weld_cancel_calls = g_weld_release_sends = 0;
    g_stub_profile_state = PROFILE_EXEC_RUNNING;
    memset(&req, 0, sizeof(req));
    (void)sw_reset_post_handler(&req);
    TEST_CHECK(g_weld_cancel_calls == 0 && g_stub_weld_hold, "a refused reset touches nothing");
    g_stub_profile_state = PROFILE_EXEC_DONE;
    s_last_err_code = 0;
    s_last_resp_status[0] = '\0';
    memset(&req, 0, sizeof(req));
    (void)sw_reset_post_handler(&req);
    TEST_CHECK(s_last_err_code == 0 && strstr(s_last_resp_status, "409") == NULL, "setup: a finished firing does not refuse the reset");
    TEST_CHECK(!g_stub_weld_hold && g_weld_release_sends == 1, "software reset: the look is ended and the release is on the wire before the Pico is asked to restart");
    memset(&req, 0, sizeof(req));
    (void)sw_reset_post_handler(&req);
    TEST_CHECK(g_weld_release_sends == 1, "nothing held: nothing extra is sent");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_stub_weld_hold = true;
    ota_http_update_end();
    g_stub_restore_in_flight = true;
    TEST_CHECK(!ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP) && g_stub_weld_hold, "a refused update claim touches nothing");
    g_stub_restore_in_flight = false;
    TEST_CHECK(ota_http_update_try_begin(OTA_HTTP_CONTEXT_PICO) && !g_stub_weld_hold, "an update claim (upload, rollback, recovery boot) ends the look");
    ota_http_update_end();
    g_stub_weld_hold = true;
    reboot_task(NULL); /* the host hal_wdt_reboot() returns */
    TEST_CHECK(!g_stub_weld_hold, "factory reset: its restart task ends the look");
    g_stub_weld_hold = true;
    factory_reset_reboot_fallback();
    TEST_CHECK(!g_stub_weld_hold, "factory reset without a task: the inline restart ends it too");
    test_gate_relays_restore();
}

// 2026-09-09 regression guard for da506105's confirmed defect: that commit
// shipped UI copy and a commit message claiming this route clears "a stuck
// S6a trip". It does not and cannot -- S6a is unconditional in
// safety_guards.c (reboot_grace_active gates only S6b), an ESP reset floats
// GPIO6 and so reads AS mainFault at the Pico, and nothing on this path
// calls safety_link_send_clear_trip(). Pinning the accepted response's
// wording is what stops the claim drifting back in: the body must state
// plainly that a latched trip is NOT cleared, and must name the route that
// does clear one, so an operator is never told the opposite of the truth.
//
// Negative-tested by deleting the "does NOT clear" sentence from
// sw_reset_http.c's own snprintf (production code, not a copy here),
// confirming RED, and restoring it by hand.
static void test_sw_reset_body_does_not_claim_trip_clearing(void)
{
    TEST_SECTION("sw_reset_post_handler -- the accepted body denies clearing a trip and names the real clear path");
    sw_reset_authenticate();
    test_gate_relays_off();
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_last_err_code = 0;
    s_last_sendstr_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    (void)sw_reset_post_handler(&req);

    TEST_CHECK(s_last_err_code == 0, "control: the idle path must be accepted so a body is actually sent");
    TEST_CHECK(strstr(s_last_sendstr_body, "WILL latch a safety trip") != NULL,
               "the body must state that this reboot CREATES a latched trip -- 2026-09-09: the "
               "earlier wording only denied clearing one, which still let an operator be "
               "surprised by the S6a latch this route reliably causes");
    TEST_CHECK(strstr(s_last_sendstr_body, "nothing on this path clears it") != NULL,
               "the body must still state that a latched safety trip is NOT cleared by this reboot");
    TEST_CHECK(strstr(s_last_sendstr_body, "/api/safety/clear_trip") != NULL
                   && strstr(s_last_sendstr_body, "Clear latched trip") != NULL,
               "the body must name the real clear path -- the route AND the button an operator "
               "can actually press (\"Clear latched trip\" on the Safety page)");
    TEST_CHECK(strstr(s_last_sendstr_body, "REQUIRED FOLLOW-UP") != NULL,
               "clearing the trip must be presented as a required follow-up before heating, not "
               "as optional background information");
    test_gate_relays_restore();
}

// 2026-09-09 regression guard for the second confirmed defect in this route:
// xTaskCreatePinnedToCoreWithCaps()'s return value was DISCARDED, and the
// response then said this controller was rebooting no matter what. On a
// PSRAM allocation failure that is a lie, and -- because the Pico had
// already been commanded and may already be resetting -- a lie about a
// half-reset system. Two properties are pinned here: the failure is
// reported (not swallowed), and the report says NEITHER processor rebooted,
// which is only true because the task is now created BEFORE the Pico is
// commanded.
//
// Negative-tested by restoring the discarded-return-value form in
// sw_reset_http.c (production code, not a copy here), confirming RED, and
// reversing that edit by hand.
static void test_sw_reset_reports_task_creation_failure(void)
{
    TEST_SECTION("sw_reset_post_handler -- a failed reboot-task creation is reported, and nothing is left half-reset");
    sw_reset_authenticate();
    test_gate_relays_off();
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_last_err_code = 0;
    s_last_sendstr_body[0] = '\0';
    g_stub_task_create_result = pdFAIL;

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = sw_reset_post_handler(&req);
    g_stub_task_create_result = pdPASS; /* leave the shared default as the other tests expect */

    TEST_CHECK(err == ESP_OK, "sw_reset_post_handler must always return ESP_OK");
    TEST_CHECK(strstr(s_last_sendstr_body, "FAILED") != NULL,
               "a failed task creation must be reported as a failure, never as \"ok -- rebooting\"");
    TEST_CHECK(strstr(s_last_sendstr_body, "NEITHER processor was rebooted") != NULL,
               "the report must say neither processor rebooted -- the task is created before the "
               "safety processor is commanded precisely so that this is true");
    test_gate_relays_restore();
}

// THE "does not touch configuration" property (task requirement 2): runs
// the ACCEPTED path (idle kiln, authenticated) against a real fake_kv-backed
// NVS partition with a pre-existing key, and confirms that key is
// byte-for-byte unchanged afterward. sw_reset_http.c links against no
// hal_kv_*() function at all (grep its own source -- true by construction),
// so this is a belt-and-suspenders runtime confirmation of that fact using
// the exact partition/namespace factory_reset.c's "kiln" scope would erase,
// proving this is a genuinely different code path, not just an untested one.
static void test_sw_reset_does_not_touch_nvs(void)
{
    TEST_SECTION("sw_reset_post_handler -- the accepted path leaves an existing kiln_nvs key untouched");

    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs partition");
    TEST_CHECK(hal_kv_open(&h, "probe_ns", HAL_KV_MODE_READ_WRITE, "kiln_nvs") == HAL_OK,
              "setup: open a handle on kiln_nvs");
    const uint8_t sentinel[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    TEST_CHECK(hal_kv_set_blob(&h, "probe_key", sentinel, sizeof(sentinel)) == HAL_OK,
              "setup: write a sentinel key");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "setup: commit the sentinel so it would survive a real erase's "
                                             "de-init/re-init, matching what a genuine wipe would have to beat");

    sw_reset_authenticate();
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_last_err_code = 0;

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = sw_reset_post_handler(&req);
    TEST_CHECK(err == ESP_OK, "sw_reset_post_handler must always return ESP_OK");
    TEST_CHECK(s_last_err_code == 0, "setup sanity: the accepted path must not have been refused");

    uint8_t readback[4] = { 0 };
    size_t readback_len = sizeof(readback);
    TEST_CHECK(hal_kv_get_blob(&h, "probe_key", readback, &readback_len) == HAL_OK,
              "the sentinel key must still exist after sw_reset -- an erase would have de-inited "
              "the partition out from under this handle");
    TEST_CHECK(readback_len == sizeof(sentinel) && memcmp(readback, sentinel, sizeof(sentinel)) == 0,
              "the sentinel key's bytes must be byte-for-byte unchanged -- no config was touched");

    hal_kv_close(&h);
}

// ---------------------------------------------------------------------------
// docs/WEB_AUTH_PLAN.md item 12b, factory-reset half: a credential set
// through web_auth_store_set_password()/_set_pin() must survive EVERY one
// of factory_reset.c's four scopes. Calls the real, non-static
// factory_reset_execute() directly (not through reset_post_handler()'s
// auth/interlock gate, which this file's other tests already cover and
// which is orthogonal to this property) so the real hal_kv_erase_partition()
// calls on wifi_nvs/kiln_nvs/profiles_nvs actually run against the real
// fake_kv backend. A synthetic credential is used throughout -- never a
// real password.
// ---------------------------------------------------------------------------
static const uint8_t WEBAUTH12B_SALT[WEB_AUTH_SALT_LEN] = {
    0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8,
    0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB0};
#define WEBAUTH12B_SYNTHETIC_PASSWORD "Synthetic-Test-Secret-9"
#define WEBAUTH12B_SYNTHETIC_PIN "482913"

static void seed_webauth12b_credential(void)
{
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK,
              "setup: init the default nvs partition (kiln_auth's home)");
    TEST_CHECK(web_auth_store_set_password(WEB_AUTH_ROLE_ADMINISTRATOR, "synthtestuser",
                                            WEBAUTH12B_SYNTHETIC_PASSWORD, WEBAUTH12B_SALT,
                                            false) == HAL_OK,
              "setup: seed a synthetic administrator password");
    TEST_CHECK(web_auth_store_set_pin(WEB_AUTH_ROLE_USER, WEBAUTH12B_SYNTHETIC_PIN,
                                       WEBAUTH12B_SALT) == HAL_OK,
              "setup: seed a synthetic user LCD PIN");
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR,
                                               WEBAUTH12B_SYNTHETIC_PASSWORD),
              "setup sanity: the seeded password verifies before any reset scope runs");
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_USER, WEBAUTH12B_SYNTHETIC_PIN),
              "setup sanity: the seeded PIN verifies before any reset scope runs");
}

static void assert_webauth12b_credential_survived(const char *scope_name)
{
    TEST_CHECK(web_auth_store_verify_password(WEB_AUTH_ROLE_ADMINISTRATOR,
                                               WEBAUTH12B_SYNTHETIC_PASSWORD),
              scope_name);
    TEST_CHECK(web_auth_store_verify_pin(WEB_AUTH_ROLE_USER, WEBAUTH12B_SYNTHETIC_PIN),
              scope_name);
}

// Task 1d (docs/SYSTEM_MODE_GATE.md known gap): the UART path
// (SYSTEM_CMD_FACTORY_RESET, uart_bridge_system.c) never goes through
// reset_post_handler()'s HTTP auth/interlock gate above -- it calls
// factory_reset_execute() directly and switches on ITS return code, per
// uart_bridge_system.c's own comment: FACTORY_RESET_ERR_MODE_GATE_REFUSED is
// logged as a refusal ("nothing erased"), distinct from a genuine erase
// failure (which still reboots). This proves the return-code contract that
// mapping depends on: a direct call during an active run returns exactly
// that sentinel, and nothing is actually erased -- never ESP_ERR_INVALID_STATE
// (which the erase loop can also legitimately return, the exact ambiguity
// factory_reset.h's own doc comment warns about, see uart_bridge_system.c's
// 2026-09-25 review-fix comment on this same overlap).
static void test_factory_reset_execute_refused_by_mode_gate_during_firing(void)
{
    TEST_SECTION("factory_reset_execute() -- returns FACTORY_RESET_ERR_MODE_GATE_REFUSED directly "
                 "(the UART path's own call site, no HTTP handler involved) while a firing is active, "
                 "and erases nothing");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init the default nvs partition");
    seed_webauth12b_credential();
    g_stub_profile_state = PROFILE_EXEC_RUNNING;

    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);

    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED,
              "must return exactly the mode-gate sentinel, not ESP_ERR_INVALID_STATE or ESP_OK -- "
              "uart_bridge_system.c's if/else chain switches on this exact value");
    assert_webauth12b_credential_survived("factory_reset_execute() refused by the mode gate must erase "
                                          "nothing at all, not even the scopes it would normally touch");

    g_stub_profile_state = PROFILE_EXEC_IDLE;
}

// Factory reset in flight, reset side: a firing that starts after the entry mode-gate check (modeled
// by g_stub_run_starts_at_reset_mark) is seen by the late re-check taken after the reset mark is set.
// The reset refuses with the mode gate's sentinel, dispatches no erase, and clears its mark.
// Writer fence: a reset that proceeds runs the writer barrier once, AFTER the mark is set, and brackets
// its job with relay_authority_reset_job_enter/exit; a refused reset runs no barrier.
static void test_factory_reset_execute_runs_writer_barrier_after_mark(void)
{
    TEST_SECTION("factory_reset_execute() -- writer barrier runs once, after the reset mark is set");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_barrier_calls = 0;
    g_barrier_saw_mark = 0;
    g_reset_job_depth = 0;
    (void)factory_reset_execute(FACTORY_RESET_SCOPE_WIFI);
    TEST_CHECK(g_barrier_calls == 1, "barrier ran exactly once");
    TEST_CHECK(g_barrier_saw_mark == 1, "the mark was already set when the barrier ran");
    TEST_CHECK(g_reset_job_depth == 0, "job enter/exit balanced");
    TEST_CHECK(g_last_erases_kiln_nvs == 0, "wifi scope does not arm the kiln_nvs writer fence (fwbatch13 LOW-4)");
    g_reset_in_flight_depth = 0;
    g_last_erases_kiln_nvs = -1;
    (void)factory_reset_execute(FACTORY_RESET_SCOPE_KILN);
    TEST_CHECK(g_last_erases_kiln_nvs == 1, "kiln scope arms the kiln_nvs writer fence");
    g_reset_in_flight_depth = 0;

    g_barrier_calls = 0;
    g_stub_run_starts_at_reset_mark = true;
    (void)factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    g_stub_run_starts_at_reset_mark = false;
    TEST_CHECK(g_barrier_calls == 0, "a refused reset runs no barrier");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
}

static void test_factory_reset_profiles_scopes_move_live_profile_epoch(void)
{
    TEST_SECTION("factory_reset_execute() -- scopes that erase profiles_nvs bump live_profile_change_epoch (WP10 follow-up)");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    uint32_t e0 = live_profile_change_epoch();
    (void)factory_reset_execute(FACTORY_RESET_SCOPE_WIFI);
    TEST_CHECK(live_profile_change_epoch() == e0, "wifi scope leaves the profile epoch alone");
    g_reset_in_flight_depth = 0;
    e0 = live_profile_change_epoch();
    (void)factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES);
    TEST_CHECK(live_profile_change_epoch() != e0, "profiles scope moves the epoch");
    g_reset_in_flight_depth = 0;
    e0 = live_profile_change_epoch();
    (void)factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    TEST_CHECK(live_profile_change_epoch() != e0, "all scope (factory reset) moves the epoch");
    g_reset_in_flight_depth = 0;
}

static void test_factory_reset_execute_refused_when_run_starts_during_dispatch(void)
{
    TEST_SECTION("factory_reset_execute() -- a run started after the entry check is refused at dispatch, "
                 "nothing erased, reset mark cleared");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;
    g_stub_run_starts_at_reset_mark = true;

    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    g_stub_run_starts_at_reset_mark = false;

    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED,
              "a run that started during the dispatch must refuse the reset with the mode-gate sentinel");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is cleared on the refusal path");

    g_stub_profile_state = PROFILE_EXEC_IDLE;
}

// Same race through POST /api/factory_reset: the late refusal is the mode gate's 409, not a 500.
static void test_factory_reset_http_refused_when_run_starts_during_dispatch(void)
{
    TEST_SECTION("reset_post_handler -- a run started after the entry check answers the mode gate's 409 "
                 "at dispatch, nothing erased, reset mark cleared");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;
    stub_headers_reset();
    stub_header_set("X-Ota-Ack-No-Safety", "1"); /* no safety link in this fixture */
    s_last_resp_status[0] = '\0';
    s_last_err_code = 0;
    static const char body[] = "scope=all";
    s_fake_recv_body = body;
    s_fake_recv_off = 0;
    g_stub_run_starts_at_reset_mark = true;

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = sizeof(body) - 1;
    esp_err_t err = reset_post_handler(&req);
    g_stub_run_starts_at_reset_mark = false;
    s_fake_recv_body = NULL;

    TEST_CHECK(err == ESP_OK, "reset_post_handler must always return ESP_OK");
    TEST_CHECK(s_last_err_code == 0, "setup: the interlock passes and the body/scope are accepted");
    TEST_CHECK(strcmp(s_last_resp_status, "409 Conflict") == 0,
              "the late refusal is the system mode gate's 409, never a 500 erase failure");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is cleared on the refusal path");

    g_stub_profile_state = PROFILE_EXEC_IDLE;
}

// fwlow16 LOW-2: a second reset while one is in flight is refused by try_begin (nothing erased, first mark kept).
static void test_factory_reset_refused_when_another_reset_in_flight(void)
{
    TEST_SECTION("factory reset -- try_begin refusal (another reset in flight): sentinel, 409, nothing erased");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 1;
    g_stub_try_begin_enforce = true;
    g_flash_worker_dispatches = 0;

    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED, "execute refuses with the mode-gate sentinel");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched");
    TEST_CHECK(g_reset_in_flight_depth == 1, "the first reset's mark is left alone");

    stub_headers_reset();
    stub_header_set("X-Ota-Ack-No-Safety", "1");
    s_last_resp_status[0] = '\0';
    s_last_err_code = 0;
    static const char body[] = "scope=all";
    s_fake_recv_body = body;
    s_fake_recv_off = 0;
    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = sizeof(body) - 1;
    err = reset_post_handler(&req);
    s_fake_recv_body = NULL;
    TEST_CHECK(err == ESP_OK, "handler returns ESP_OK");
    TEST_CHECK(strcmp(s_last_resp_status, "409 Conflict") == 0, "HTTP answers 409");
    TEST_CHECK(g_flash_worker_dispatches == 0, "HTTP path dispatches nothing");

    g_stub_try_begin_enforce = false;
    g_reset_in_flight_depth = 0;
}

// The mark is cleared when the erase job could not be dispatched (nothing erased), and kept once the
// erase ran (the board reboots next).
static void test_factory_reset_mark_cleared_on_dispatch_failure_kept_after_erase(void)
{
    TEST_SECTION("factory_reset_execute() -- reset mark cleared on dispatch failure, kept after the erase");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init the default nvs partition");
    g_profiles_scope_cfg_delete_result = ESP_OK;
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;

    g_flash_worker_result = ESP_FAIL;
    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES);
    g_flash_worker_result = ESP_OK;
    TEST_CHECK(err == ESP_FAIL, "a dispatch failure is reported");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the mark is cleared when nothing was erased");

    BaseType_t saved_task_result = g_stub_task_create_result;
    g_stub_task_create_result = pdPASS;
    err = factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES);
    g_stub_task_create_result = saved_task_result;
    TEST_CHECK(err == ESP_OK, "the erase and the reboot-task creation both succeed");
    TEST_CHECK(g_flash_worker_dispatches == 1, "setup: the erase job ran");
    TEST_CHECK(g_reset_in_flight_depth == 1,
              "the mark stays set after the erase, so no run can start before the reboot");
    g_reset_in_flight_depth = 0;
}

// MED-1 (review of ffcea431), reset side, UART entry: factory_reset_execute() has no interlock call, so
// it must refuse a running zone current sweep itself, and a backup restore in flight (MED-2).
static void test_factory_reset_execute_refused_by_sweep_or_restore(void)
{
    TEST_SECTION("factory_reset_execute() -- refused while a zone current sweep runs or a backup restore "
                 "is in flight, nothing erased, reset mark clear");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;

    g_stub_heat_sweep_active = true;
    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    g_stub_heat_sweep_active = false;
    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED, "a running sweep refuses the UART reset");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched under a sweep");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is not left set");

    g_stub_restore_in_flight = true;
    err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    g_stub_restore_in_flight = false;
    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED, "a backup restore in flight refuses the reset");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched under a restore");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is not left set");

    g_stub_convert_busy = true;
    err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    g_stub_convert_busy = false;
    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED, "a running zone-to-aux conversion refuses the reset");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched under a conversion");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is not left set");
}

// MED-1, reset side, late check: a sweep that starts after the entry check (its claim published before
// the reset mark is visible to it) is seen by the late re-check taken after the mark is set.
static void test_factory_reset_execute_refused_when_sweep_starts_during_dispatch(void)
{
    TEST_SECTION("factory_reset_execute() -- a sweep started after the entry check is refused at dispatch");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;
    g_stub_sweep_starts_at_reset_mark = true;

    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_ALL);
    g_stub_sweep_starts_at_reset_mark = false;
    g_stub_heat_sweep_active = false;

    TEST_CHECK(err == FACTORY_RESET_ERR_MODE_GATE_REFUSED,
              "a sweep that started during the dispatch must refuse the reset");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is cleared on the refusal path");
}

// Same sweep race through POST /api/factory_reset (the entry interlock saw no sweep): 409, not 500.
static void test_factory_reset_http_refused_when_sweep_starts_during_dispatch(void)
{
    TEST_SECTION("reset_post_handler -- a sweep started after the entry check answers 409 at dispatch");
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;
    stub_headers_reset();
    stub_header_set("X-Ota-Ack-No-Safety", "1");
    s_last_resp_status[0] = '\0';
    s_last_err_code = 0;
    static const char body[] = "scope=all";
    s_fake_recv_body = body;
    s_fake_recv_off = 0;
    g_stub_sweep_starts_at_reset_mark = true;

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = sizeof(body) - 1;
    esp_err_t err = reset_post_handler(&req);
    g_stub_sweep_starts_at_reset_mark = false;
    g_stub_heat_sweep_active = false;
    s_fake_recv_body = NULL;

    TEST_CHECK(err == ESP_OK, "reset_post_handler must always return ESP_OK");
    TEST_CHECK(s_last_err_code == 0, "setup: the interlock passes and the body/scope are accepted");
    TEST_CHECK(strcmp(s_last_resp_status, "409 Conflict") == 0, "the late sweep refusal is a 409");
    TEST_CHECK(g_flash_worker_dispatches == 0, "no erase job is dispatched");
    TEST_CHECK(g_reset_in_flight_depth == 0, "the reset mark is cleared on the refusal path");
}

// LOW-2: the erase ran but the reboot task could not be created. UART entry: a distinct error, the
// mark stays set (storage is erased; no run may start before the reboot).
static void test_factory_reset_execute_reboot_task_failure_is_distinct(void)
{
    TEST_SECTION("factory_reset_execute() -- reboot task failure after the erase returns "
                 "FACTORY_RESET_ERR_REBOOT_FAILED and keeps the mark");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init the default nvs partition");
    g_profiles_scope_cfg_delete_result = ESP_OK;
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;
    BaseType_t saved_task_result = g_stub_task_create_result;
    g_stub_task_create_result = pdFAIL;

    esp_err_t err = factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES);
    g_stub_task_create_result = saved_task_result;

    TEST_CHECK(err == FACTORY_RESET_ERR_REBOOT_FAILED,
              "a reboot task that cannot be created is FACTORY_RESET_ERR_REBOOT_FAILED, not ESP_ERR_NO_MEM");
    TEST_CHECK(g_flash_worker_dispatches == 1, "setup: the erase job ran");
    TEST_CHECK(g_reset_in_flight_depth == 1, "the mark stays set: storage is already erased");
    g_reset_in_flight_depth = 0;
}

// LOW-2, HTTP: 500 with the exact operator text, then an inline reboot (hal_wdt_reboot()).
static void test_factory_reset_http_reboot_task_failure_reboots_inline(void)
{
    TEST_SECTION("reset_post_handler -- reboot task failure after the erase answers 500 "
                 "\"storage erased, reboot failed -- power-cycle now\" and reboots inline");
    fake_kv_reset_all();
    test_gate_relays_off();
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init the default nvs partition");
    g_profiles_scope_cfg_delete_result = ESP_OK;
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    g_reset_in_flight_depth = 0;
    g_flash_worker_dispatches = 0;
    g_hal_wdt_reboot_calls = 0;
    stub_headers_reset();
    stub_header_set("X-Ota-Ack-No-Safety", "1");
    s_last_resp_status[0] = '\0';
    s_last_sendstr_body[0] = '\0';
    s_last_err_code = 0;
    static const char body[] = "scope=profiles";
    s_fake_recv_body = body;
    s_fake_recv_off = 0;
    BaseType_t saved_task_result = g_stub_task_create_result;
    g_stub_task_create_result = pdFAIL;

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = sizeof(body) - 1;
    esp_err_t err = reset_post_handler(&req);
    g_stub_task_create_result = saved_task_result;
    s_fake_recv_body = NULL;

    TEST_CHECK(err == ESP_OK, "reset_post_handler must always return ESP_OK");
    TEST_CHECK(s_last_err_code == 0, "setup: the interlock passes and the body/scope are accepted");
    TEST_CHECK(g_flash_worker_dispatches == 1, "setup: the erase job ran");
    TEST_CHECK(strcmp(s_last_resp_status, "500 Internal Server Error") == 0, "the reply is a 500");
    TEST_CHECK(strcmp(s_last_sendstr_body, "storage erased, reboot failed -- power-cycle now") == 0,
              "the reply names what happened and what the operator must do");
    TEST_CHECK(g_hal_wdt_reboot_calls == 1, "the handler reboots inline once the reply is sent");
    TEST_CHECK(g_reset_in_flight_depth == 1, "the mark stays set until the reboot");
    g_reset_in_flight_depth = 0;
    test_gate_relays_restore();
}

static void test_credential_survives_factory_reset_wifi_scope(void)
{
    TEST_SECTION("factory_reset_execute(FACTORY_RESET_SCOPE_WIFI) -- a kiln_auth credential must survive");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("wifi_nvs") == HAL_OK, "setup: init wifi_nvs");
    seed_webauth12b_credential();
    g_kiln_scope_cfg_delete_calls = 0;
    g_profiles_scope_cfg_delete_calls = 0;
    g_crash_report_clear_calls = 0;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_WIFI) == ESP_OK,
              "factory_reset_execute(WIFI) must succeed");
    TEST_CHECK(g_crash_report_clear_calls == 0, "the wifi scope never erases the coredump/crash record");
    TEST_CHECK(g_kiln_scope_cfg_delete_calls == 0, "the wifi scope never deletes the kiln_nvs cfg mirrors");
    TEST_CHECK(g_profiles_scope_cfg_delete_calls == 0, "the wifi scope never deletes the profiles_nvs cfg mirrors");
    assert_webauth12b_credential_survived(
        "the administrator password must still verify after a WIFI-scope factory reset");
}

static void test_credential_survives_factory_reset_kiln_scope(void)
{
    TEST_SECTION("factory_reset_execute(FACTORY_RESET_SCOPE_KILN) -- a kiln_auth credential must survive");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition (legacy kiln_cfg erase)");
    seed_webauth12b_credential();
    g_kiln_scope_cfg_delete_calls = 0;
    g_profiles_scope_cfg_delete_calls = 0;
    g_crash_report_clear_calls = 0;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) == ESP_OK,
              "factory_reset_execute(KILN) must succeed");
    TEST_CHECK(g_crash_report_clear_calls == 1, "the kiln scope clears the crash report/coredump exactly once");
    TEST_CHECK(g_kiln_scope_cfg_delete_calls == 1, "the kiln scope deletes its cfg mirrors exactly once");
    TEST_CHECK(g_profiles_scope_cfg_delete_calls == 0, "the kiln scope never deletes the profiles_nvs cfg mirrors");
    g_kiln_scope_cfg_delete_result = ESP_FAIL;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) == ESP_FAIL,
              "a cfg mirror that cannot be deleted fails the kiln reset (a stale file would undo it)");
    g_kiln_scope_cfg_delete_result = ESP_OK;
    g_crash_report_clear_result = ESP_FAIL;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) == ESP_FAIL, "a coredump erase failure fails the kiln reset");
    g_crash_report_clear_result = ESP_OK;
    g_stub_task_create_result = pdFAIL;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) == FACTORY_RESET_ERR_REBOOT_FAILED,
              "a reboot task that cannot be created fails the reset");
    g_stub_task_create_result = pdPASS;
    assert_webauth12b_credential_survived(
        "the administrator password must still verify after a KILN-scope factory reset");
}

static void test_credential_survives_factory_reset_profiles_scope(void)
{
    TEST_SECTION("factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES) -- a kiln_auth credential must survive");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition (legacy kiln_cfg erase)");
    seed_webauth12b_credential();
    g_stub_profiles_discard_calls = 0;
    g_kiln_scope_cfg_delete_calls = 0;
    g_profiles_scope_cfg_delete_calls = 0;
    g_profiles_scope_cfg_delete_result = ESP_OK;
    g_crash_report_clear_calls = 0;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES) == ESP_OK,
              "factory_reset_execute(PROFILES) must succeed");
    TEST_CHECK(g_crash_report_clear_calls == 0, "the profiles scope never erases the coredump/crash record");
    TEST_CHECK(g_stub_profiles_discard_calls == 1,
              "PROFILES scope must call profiles_builtin_discard_file() exactly once");
    TEST_CHECK(g_kiln_scope_cfg_delete_calls == 0, "the profiles scope never deletes the kiln_nvs cfg mirrors");
    TEST_CHECK(g_profiles_scope_cfg_delete_calls == 1,
              "the profiles scope deletes its slot/history cfg mirrors exactly once");
    g_profiles_scope_cfg_delete_result = ESP_FAIL;
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES) == ESP_FAIL,
              "a profiles cfg mirror that cannot be deleted fails the profiles reset (a stale file would undo it)");
    g_profiles_scope_cfg_delete_result = ESP_OK;
    assert_webauth12b_credential_survived(
        "the administrator password must still verify after a PROFILES-scope factory reset");
}

static void test_credential_survives_factory_reset_all_scope(void)
{
    TEST_SECTION("factory_reset_execute(FACTORY_RESET_SCOPE_ALL) -- a kiln_auth credential must survive "
                 "even the full factory-default wipe");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("wifi_nvs") == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs");
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition (legacy kiln_cfg erase)");
    seed_webauth12b_credential();
    g_stub_profiles_discard_calls = 0;
    g_kiln_scope_cfg_delete_calls = 0;
    g_profiles_scope_cfg_delete_calls = 0;
    g_crash_report_clear_calls = 0;
    g_crash_report_clear_saw_sentinel = false;
    {
        hal_kv_handle_t h;
        uint8_t one = 1;
        TEST_CHECK(hal_kv_open(&h, "ordtest", HAL_KV_MODE_READ_WRITE, "kiln_nvs") == HAL_OK, "setup: sentinel handle");
        TEST_CHECK(hal_kv_set_blob(&h, "sentinel", &one, 1) == HAL_OK && hal_kv_commit(&h) == HAL_OK, "setup: sentinel written");
        hal_kv_close(&h);
    }
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_ALL) == ESP_OK,
              "factory_reset_execute(ALL) must succeed");
    TEST_CHECK(g_crash_report_clear_calls == 1, "the all scope clears the crash report/coredump exactly once (review 14 LOW-7)");
    TEST_CHECK(g_crash_report_clear_saw_sentinel,
               "crash_report_clear() ran BEFORE the kiln_nvs partition erase (the erase de-initializes it on the real backend)");
    TEST_CHECK(g_kiln_scope_cfg_delete_calls == 0 && g_profiles_scope_cfg_delete_calls == 0,
              "ALL formats cfg instead of deleting per-scope mirrors");
    TEST_CHECK(g_stub_profiles_discard_calls == 1,
              "ALL scope must call profiles_builtin_discard_file() exactly once");
    assert_webauth12b_credential_survived(
        "the administrator password must still verify after an ALL-scope (factory-default) reset");
}

// --- esp_wifi_restore() is called for wifi/all scopes only, never kiln/profiles ---
//
// docs/audits/wifi_factory_reset_driver_storage_2026-09-21.md section 5 step
// 2: the IDF Wi-Fi driver keeps its own persisted copy of the STA/AP config
// in the default nvs partition (nvs.net80211), independent of wifi_nvs.
// execute_scope_job()'s new loop must clear it (esp_wifi_restore()) whenever
// the scope's partition list includes wifi_nvs, and must never touch it for
// scopes that don't -- kiln/profiles reset kiln or profile data only, and
// must not perturb Wi-Fi state at all.
static void reset_wifi_restore_stub_counters(void)
{
    g_stub_wifi_set_storage_calls = 0;
    g_stub_wifi_last_storage = WIFI_STORAGE_FLASH;
    g_stub_wifi_restore_calls = 0;
}

// ---------------------------------------------------------------------------
// Follow-up 2026-10-09 (docs/audits/NVS_WRITER_INVENTORY_2026-10-09.md): the
// legacy pre-split copies in the DEFAULT partition's "kiln_cfg" namespace
// (zones_cfg, run_state, relay_cyc; prof_used, prof0..7) are what the boot
// migrations copy back into a just-erased kiln_nvs/profiles_nvs. kiln scope
// must erase the first three, profiles scope the second set, all both, wifi
// neither -- and the kiln_auth credential beside them must survive.
// ---------------------------------------------------------------------------
static const char *const LEGACY_KILN_KEYS[] = { "zones_cfg", "run_state", "relay_cyc" };
static const char *const LEGACY_PROFILE_KEYS[] = { "prof_used", "prof0", "prof3", "prof7" };

extern void fake_kv_script_write_status_after(unsigned skip, hal_status_t status);
extern bool fake_kv_has_uncommitted_writes(const char *partition);

static void seed_legacy_default_keys(void)
{
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("wifi_nvs") == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs");
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    seed_webauth12b_credential(); // inits the default partition too
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, "kiln_cfg", HAL_KV_MODE_READ_WRITE, NULL) == HAL_OK, "setup: open legacy ns");
    const uint8_t blob[4] = { 1, 2, 3, 4 };
    for (size_t i = 0; i < sizeof(LEGACY_KILN_KEYS) / sizeof(LEGACY_KILN_KEYS[0]); i++) {
        TEST_CHECK(hal_kv_set_blob(&h, LEGACY_KILN_KEYS[i], blob, sizeof(blob)) == HAL_OK, "setup: seed kiln key");
    }
    for (size_t i = 0; i < sizeof(LEGACY_PROFILE_KEYS) / sizeof(LEGACY_PROFILE_KEYS[0]); i++) {
        TEST_CHECK(hal_kv_set_blob(&h, LEGACY_PROFILE_KEYS[i], blob, sizeof(blob)) == HAL_OK,
                   "setup: seed profile key");
    }
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "setup: commit legacy keys");
    hal_kv_close(&h);
    TEST_CHECK(hal_kv_open(&h, "wifi_cfg", HAL_KV_MODE_READ_WRITE, NULL) == HAL_OK, "setup: open legacy wifi ns");
    TEST_CHECK(hal_kv_set_str(&h, "ssid", "oldnet") == HAL_OK, "setup: seed legacy wifi ssid");
    TEST_CHECK(hal_kv_set_u8(&h, "has_creds", 1) == HAL_OK, "setup: seed legacy wifi has_creds");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "setup: commit legacy wifi keys");
    hal_kv_close(&h);
}

static bool legacy_wifi_key_present(void)
{
    hal_kv_handle_t h;
    if (hal_kv_open(&h, "wifi_cfg", HAL_KV_MODE_READ_ONLY, NULL) != HAL_OK) {
        return false;
    }
    uint8_t u = 0;
    hal_status_t st = hal_kv_get_u8(&h, "has_creds", &u);
    hal_kv_close(&h);
    return st == HAL_OK;
}

static bool legacy_key_present(const char *key)
{
    hal_kv_handle_t h;
    if (hal_kv_open(&h, "kiln_cfg", HAL_KV_MODE_READ_ONLY, NULL) != HAL_OK) {
        return false;
    }
    uint8_t buf[8];
    size_t len = sizeof(buf);
    hal_status_t st = hal_kv_get_blob(&h, key, buf, &len);
    hal_kv_close(&h);
    return st == HAL_OK;
}

static void check_legacy_state(const char *what, bool kiln_gone, bool profiles_gone)
{
    for (size_t i = 0; i < sizeof(LEGACY_KILN_KEYS) / sizeof(LEGACY_KILN_KEYS[0]); i++) {
        TEST_CHECK(legacy_key_present(LEGACY_KILN_KEYS[i]) == !kiln_gone, what);
    }
    for (size_t i = 0; i < sizeof(LEGACY_PROFILE_KEYS) / sizeof(LEGACY_PROFILE_KEYS[0]); i++) {
        TEST_CHECK(legacy_key_present(LEGACY_PROFILE_KEYS[i]) == !profiles_gone, what);
    }
}

static void test_factory_reset_erases_legacy_default_partition_keys(void)
{
    TEST_SECTION("factory_reset_execute -- legacy default-partition kiln_cfg keys are erased per scope");
    seed_legacy_default_keys();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_WIFI) == ESP_OK, "wifi scope succeeds");
    check_legacy_state("wifi scope leaves every kiln/profile legacy key", false, false);
    TEST_CHECK(!legacy_wifi_key_present(), "wifi scope erases the legacy default-partition wifi_cfg keys");
    assert_webauth12b_credential_survived("kiln_auth survives the legacy erase (wifi)");

    seed_legacy_default_keys();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) == ESP_OK, "kiln scope succeeds");
    TEST_CHECK(legacy_wifi_key_present(), "kiln scope leaves the legacy wifi_cfg keys");
    check_legacy_state("kiln scope erases zones_cfg/run_state/relay_cyc only", true, false);
    assert_webauth12b_credential_survived("kiln_auth survives the legacy erase (kiln)");

    seed_legacy_default_keys();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES) == ESP_OK, "profiles scope succeeds");
    check_legacy_state("profiles scope erases prof_used/profN only", false, true);
    assert_webauth12b_credential_survived("kiln_auth survives the legacy erase (profiles)");

    seed_legacy_default_keys();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_ALL) == ESP_OK, "all scope succeeds");
    TEST_CHECK(!legacy_wifi_key_present(), "all scope erases the legacy wifi_cfg keys");
    check_legacy_state("all scope erases both sets", true, true);
    assert_webauth12b_credential_survived("kiln_auth survives the legacy erase (all)");
}

static void test_factory_reset_fails_loudly_when_legacy_erase_fails(void)
{
    TEST_SECTION("factory_reset_execute -- an unerasable legacy default-partition copy fails the reset");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs (default partition NOT inited)");
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) != ESP_OK,
               "kiln reset reports failure when the legacy default-partition copy cannot be erased");
}

static void test_legacy_erase_mid_loop_and_commit_failures_are_reported(void)
{
    TEST_SECTION("legacy default-partition erase: a mid-loop erase failure or a commit failure is reported, "
                 "never ESP_OK (HOST_TEST_GAP_AUDIT gap 7)");
    bool saw_fail = false;
    for (unsigned skip = 0; skip < 14; skip++) {
        seed_legacy_default_keys();
        fake_kv_script_write_status_after(skip, HAL_NO_MEM);
        esp_err_t e = legacy_default_nvs_erase_profiles();
        fake_kv_script_write_status_after(0, HAL_OK);
        if (e != ESP_OK) saw_fail = true;
        hal_kv_handle_t h;
        TEST_CHECK(hal_kv_open(&h, "kiln_cfg", HAL_KV_MODE_READ_ONLY, NULL) == HAL_OK, "reopen legacy ns");
        char b[8];
        size_t l = sizeof(b);
        bool used_present = hal_kv_get_blob(&h, "prof_used", b, &l) != HAL_NOT_FOUND;
        hal_kv_close(&h);
        /* An armed fault that fires must surface as an error; a clean ESP_OK means the fault never fired
         * (skip beyond the last write-class call) and the erase fully landed. */
        TEST_CHECK(e != ESP_OK || !used_present, "ESP_OK only if the erase fully landed");
        TEST_CHECK(e != ESP_OK || !fake_kv_has_uncommitted_writes(NULL),
                   "ESP_OK only if the erase was committed (a swallowed commit failure leaves it pending)");
        if (e != ESP_OK) {
            TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES) == ESP_OK,
                       "a retry after the failure completes the reset");
        }
    }
    TEST_CHECK(saw_fail, "some injected failure (mid-loop erase or commit) was reported as an error");
}

static void test_factory_reset_wifi_scope_calls_esp_wifi_restore(void)
{
    TEST_SECTION("factory_reset_execute(WIFI) must call esp_wifi_restore() exactly once");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("wifi_nvs") == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default partition (always mounted on target; the wifi scope legacy erase opens it)");
    reset_wifi_restore_stub_counters();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_WIFI) == ESP_OK,
              "factory_reset_execute(WIFI) must succeed");
    TEST_CHECK(g_stub_wifi_restore_calls == 1,
              "esp_wifi_restore() called exactly once for the WIFI scope");
    TEST_CHECK(g_stub_wifi_last_storage == WIFI_STORAGE_RAM,
              "storage left in RAM mode after the restore's FLASH/RAM bracket");
}

static void test_factory_reset_all_scope_calls_esp_wifi_restore(void)
{
    TEST_SECTION("factory_reset_execute(ALL) must call esp_wifi_restore() exactly once");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("wifi_nvs") == HAL_OK, "setup: init wifi_nvs");
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs");
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition (legacy kiln_cfg erase)");
    reset_wifi_restore_stub_counters();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_ALL) == ESP_OK,
              "factory_reset_execute(ALL) must succeed");
    TEST_CHECK(g_stub_wifi_restore_calls == 1,
              "esp_wifi_restore() called exactly once for the ALL scope");
}

static void test_factory_reset_kiln_scope_never_calls_esp_wifi_restore(void)
{
    TEST_SECTION("factory_reset_execute(KILN) must never call esp_wifi_restore()");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("kiln_nvs") == HAL_OK, "setup: init kiln_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition (legacy kiln_cfg erase)");
    reset_wifi_restore_stub_counters();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_KILN) == ESP_OK,
              "factory_reset_execute(KILN) must succeed");
    TEST_CHECK(g_stub_wifi_restore_calls == 0,
              "esp_wifi_restore() must not be called for a scope that never touches wifi_nvs");
}

static void test_factory_reset_profiles_scope_never_calls_esp_wifi_restore(void)
{
    TEST_SECTION("factory_reset_execute(PROFILES) must never call esp_wifi_restore()");
    fake_kv_reset_all();
    TEST_CHECK(hal_kv_init_partition("profiles_nvs") == HAL_OK, "setup: init profiles_nvs");
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition (legacy kiln_cfg erase)");
    reset_wifi_restore_stub_counters();
    TEST_CHECK(factory_reset_execute(FACTORY_RESET_SCOPE_PROFILES) == ESP_OK,
              "factory_reset_execute(PROFILES) must succeed");
    TEST_CHECK(g_stub_wifi_restore_calls == 0,
              "esp_wifi_restore() must not be called for a scope that never touches wifi_nvs");
}

// --- ESP-side sequencing for the Pico half (SAFETY_CMD_REBOOT, 0x29) -------
//
// sw_reset_post_handler() commands the Pico on the REQUEST task and reports
// the answer in its own HTTP response. The load-bearing part of that
// sequencing is the classification: what the ESP is willing to CLAIM about
// the safety processor for each thing safety_link_send_reboot() can return.
// sw_reset_classify_pico_outcome() is the whole of that decision, and it is
// exercised here directly against the real (non-static) function in
// sw_reset_http.c -- not a copy of its logic.
//
// THE PROPERTY: only an explicit, wire-visible accepted=1 may ever produce
// SW_RESET_PICO_ACCEPTED. Silence, a dead link, a local send failure, a
// driver error, and any outcome enumerator added in the future must all read
// as UNCONFIRMED. This is the "a timeout must never be misreported as
// success" rule the rollback path documents at length, applied to the one
// place where this feature could quietly claim both processors rebooted when
// only one did.
static void test_sw_reset_pico_outcome_mapping(void)
{
    TEST_SECTION("sw_reset_classify_pico_outcome -- only an explicit accepted=1 reads as ACCEPTED, "
                 "and a REFUSED outcome maps to the reason the wire actually sent");

    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_ACCEPTED,
                                              KILNLINK_REBOOT_RESULT_REASON_NONE) ==
                   SW_RESET_PICO_ACCEPTED,
               "an explicit ACCEPTED outcome reports the safety processor as accepted");

    // 2026-09-09 fix: the reason byte is decoded into a DISTINCT report per
    // refusal reason, not collapsed onto one fixed "relay armed" claim --
    // KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE has nothing to do with
    // relay state and must never render as if it did.
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_REFUSED,
                                              KILNLINK_REBOOT_RESULT_REASON_ARMED) ==
                   SW_RESET_PICO_REFUSED_ARMED,
               "REFUSED + ARMED reason reports the relay-armed refusal");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_REFUSED,
                                              KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE) ==
                   SW_RESET_PICO_REFUSED_TRANSFER,
               "REFUSED + TRANSFER_ACTIVE reason reports the transfer-in-progress refusal, "
               "NOT the relay-armed one");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_REFUSED,
                                              KILNLINK_REBOOT_RESULT_REASON_UNKNOWN) ==
                   SW_RESET_PICO_REFUSED_OTHER,
               "REFUSED + an explicit UNKNOWN reason reports the generic refusal, not a specific claim");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_REFUSED,
                                              (uint8_t)(KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE + 1)) ==
                   SW_RESET_PICO_REFUSED_OTHER,
               "REFUSED + a reason byte this build's enum does not name (a newer peer) reports the "
               "generic refusal rather than aliasing onto ARMED or TRANSFER");

    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_NO_REPLY, 0) ==
                   SW_RESET_PICO_UNCONFIRMED,
               "silence (a Pico predating this command, or a lost reply) is UNCONFIRMED, never accepted");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_LINK_DOWN, 0) ==
                   SW_RESET_PICO_UNCONFIRMED,
               "a link that was already down is UNCONFIRMED, never accepted");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_SEND_FAILED, 0) ==
                   SW_RESET_PICO_UNCONFIRMED,
               "a local send failure is UNCONFIRMED, never accepted");

    // A driver-level error must not be able to smuggle an ACCEPTED through
    // on the back of whatever happened to be left in *out_outcome.
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_ERR_INVALID_STATE,
                                              SAFETY_LINK_REBOOT_OUTCOME_ACCEPTED, 0) ==
                   SW_RESET_PICO_UNCONFIRMED,
               "a non-ESP_OK return is UNCONFIRMED even when the outcome argument says ACCEPTED");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_ERR_INVALID_ARG,
                                              SAFETY_LINK_REBOOT_OUTCOME_REFUSED,
                                              KILNLINK_REBOOT_RESULT_REASON_ARMED) ==
                   SW_RESET_PICO_UNCONFIRMED,
               "a non-ESP_OK return is UNCONFIRMED rather than a refusal it cannot actually vouch for");

    // Any future enumerator this switch has not been taught about must fall
    // through to UNCONFIRMED, not to accepted. Cast a value past the end of
    // the enum to stand in for one.
    // 2026-09-23: NO_REPLY + 1 is now CONFIRMED_BY_BOOT_ID, a real, named
    // value with its own explicit case -- use the next slot past that
    // instead to stand in for a genuinely future/unrecognized enumerator.
    TEST_CHECK(sw_reset_classify_pico_outcome(
                   ESP_OK, (safety_link_reboot_outcome_t)(SAFETY_LINK_REBOOT_OUTCOME_CONFIRMED_BY_BOOT_ID + 1),
                   0) == SW_RESET_PICO_UNCONFIRMED,
               "an unrecognized outcome value reads as UNCONFIRMED, so a future outcome cannot "
               "silently become success");

    // 2026-09-23: no REBOOT_RESULT arrived, but the bounded fallback watch
    // saw the peer's boot_id actually change -- this is positive evidence,
    // distinct from both plain silence (UNCONFIRMED) and a wire-visible
    // accepted=1 (ACCEPTED), and must get its own report value.
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_OK, SAFETY_LINK_REBOOT_OUTCOME_CONFIRMED_BY_BOOT_ID, 0) ==
                   SW_RESET_PICO_CONFIRMED_BY_BOOT_ID,
               "a boot_id change observed within the fallback watch is CONFIRMED_BY_BOOT_ID, "
               "not UNCONFIRMED and not ACCEPTED");
    TEST_CHECK(sw_reset_classify_pico_outcome(ESP_ERR_INVALID_STATE,
                                              SAFETY_LINK_REBOOT_OUTCOME_CONFIRMED_BY_BOOT_ID, 0) ==
                   SW_RESET_PICO_UNCONFIRMED,
               "a non-ESP_OK return is UNCONFIRMED even when the outcome argument says "
               "CONFIRMED_BY_BOOT_ID");
}

// The operator-facing half of the same property: the text this route puts in
// its HTTP response (and the settings page shows verbatim) must not claim the
// safety processor rebooted unless it did. A mapping that is right while the
// sentence lies would be exactly as harmful as the mapping being wrong.
static void test_sw_reset_pico_sentences_are_honest(void)
{
    TEST_SECTION("sw_reset_pico_sentence -- no non-accepted outcome claims the safety processor rebooted");

    const char *accepted = sw_reset_pico_sentence(SW_RESET_PICO_ACCEPTED);
    const char *refused_armed = sw_reset_pico_sentence(SW_RESET_PICO_REFUSED_ARMED);
    const char *refused_transfer = sw_reset_pico_sentence(SW_RESET_PICO_REFUSED_TRANSFER);
    const char *refused_other = sw_reset_pico_sentence(SW_RESET_PICO_REFUSED_OTHER);
    const char *unconfirmed = sw_reset_pico_sentence(SW_RESET_PICO_UNCONFIRMED);
    const char *no_link = sw_reset_pico_sentence(SW_RESET_PICO_NO_LINK);
    const char *confirmed_by_boot_id = sw_reset_pico_sentence(SW_RESET_PICO_CONFIRMED_BY_BOOT_ID);

    TEST_CHECK(strstr(accepted, "accepted") != NULL,
               "the accepted sentence says the safety processor accepted");
    TEST_CHECK(strstr(refused_armed, "REFUSED") != NULL, "the armed-refusal sentence says REFUSED");
    TEST_CHECK(strstr(refused_transfer, "REFUSED") != NULL,
               "the transfer-refusal sentence says REFUSED");
    TEST_CHECK(strstr(refused_other, "REFUSED") != NULL,
               "the generic-refusal sentence says REFUSED");
    TEST_CHECK(strstr(unconfirmed, "NOT confirmed") != NULL,
               "the unconfirmed sentence says NOT confirmed, in as many words");

    // The load-bearing property from the 2026-09-09 fix: the transfer-active
    // refusal must NOT claim the relay is armed, and the generic/unknown
    // refusal must not claim EITHER specific cause -- an unrecognized reason
    // must never render as a specific claim.
    TEST_CHECK(strstr(refused_transfer, "relay") == NULL,
               "the transfer-in-progress refusal sentence must never mention the relay -- that "
               "was the defect: every refusal used to render as \"its heating relay is armed\" "
               "regardless of the real reason");
    TEST_CHECK(strstr(refused_transfer, "transfer") != NULL,
               "the transfer-in-progress refusal sentence names the real cause");
    TEST_CHECK(strstr(refused_other, "relay") == NULL && strstr(refused_other, "transfer") == NULL,
               "the generic/unrecognized-reason refusal sentence must not claim either specific "
               "cause");

    TEST_CHECK(strstr(refused_armed, "accepted") == NULL,
               "the armed-refusal sentence must never contain the word accepted");
    TEST_CHECK(strstr(refused_transfer, "accepted") == NULL,
               "the transfer-refusal sentence must never contain the word accepted");
    TEST_CHECK(strstr(refused_other, "accepted") == NULL,
               "the generic-refusal sentence must never contain the word accepted");
    TEST_CHECK(strstr(unconfirmed, "accepted") == NULL,
               "the unconfirmed sentence must never contain the word accepted");
    TEST_CHECK(strstr(no_link, "accepted") == NULL,
               "the no-safety-processor sentence must never contain the word accepted");

    // 2026-09-23: the fallback-generic sentence must not claim an explicit
    // accepted=1 was ever seen -- it is inferred from a boot_id change, not
    // wire-visible acceptance.
    TEST_CHECK(strstr(confirmed_by_boot_id, "accepted") == NULL,
               "the boot_id-fallback sentence must never contain the word accepted -- no "
               "accepted=1 was ever observed on the wire");

    // Every outcome must have its own distinct sentence -- a duplicate would
    // mean two genuinely different results read identically to the operator.
    const char *all[] = {accepted,     refused_armed, refused_transfer,    refused_other,
                         unconfirmed, no_link,       confirmed_by_boot_id};
    const size_t n = sizeof(all) / sizeof(all[0]);
    bool all_distinct = true;
    for (size_t i = 0; i < n && all_distinct; i++) {
        for (size_t j = i + 1; j < n; j++) {
            if (strcmp(all[i], all[j]) == 0) {
                all_distinct = false;
                break;
            }
        }
    }
    // 2026-09-23: was "all six" -- confirmed_by_boot_id is a seventh outcome
    // that Opus review of 5719982c found missing from this distinctness
    // check entirely, so a collision with it would have gone undetected.
    TEST_CHECK(all_distinct, "all seven outcome sentences are distinct");
}

// The X-Ota-Mac header parse/length-check drift guard (all six mutating OTA
// routes vs. a shared helper) tested exactly the retired HMAC scheme and is
// gone with it -- see the removal note near test_authenticated_request_does_
// reach_interlock() above. Header shape no longer matters: ADMIN tier is the
// only gate.

// ---------------------------------------------------------------------------
// POST /api/ota/esp/boot_guard_reset -- docs/audits/
// boot_guard_post_flash_recovery_footgun_2026-09-08.md's tool-driven trigger.
// boot_guard_reset_counter() itself (NVS write/verify/retry) is covered by
// test_boot_guard.c against the real boot_guard.c; this file's stub
// (s_stub_boot_guard_reset_verified) exists purely to exercise the HTTP
// layer's own honest ok:true/false reporting (its former auth-ordering
// coverage is gone along with the AP-password HMAC scheme -- ADMIN tier is
// the only gate now).
// ---------------------------------------------------------------------------

static void test_boot_guard_reset_authenticated_reports_success(void)
{
    TEST_SECTION("ota_boot_guard_reset_post_handler -- calls boot_guard_reset_counter() and reports "
                 "ok:true when it verifies");
    s_stub_boot_guard_reset_verified = true;
    s_stub_boot_guard_count = 0;
    s_stub_boot_guard_persisted_available = true;
    s_stub_boot_guard_persisted_count = 0;
    stub_headers_reset();
    s_last_err_code = 0;
    s_last_err_msg[0] = '\0';
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_boot_guard_reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(s_last_err_code == 0, "an ordinary request is not refused");
    TEST_CHECK(strstr(s_last_resp_body, "\"ok\":true") != NULL,
              "reports ok:true when boot_guard_reset_counter() verifies its clear");
    TEST_CHECK(strstr(s_last_resp_body, "\"persisted_count\":0") != NULL,
              "reports the live persisted count (re-read AFTER the reset), not just boot_count -- "
              "boot_count alone never moves across this call and used to make a genuine clear read "
              "like a no-op");
}

static void test_boot_guard_reset_omits_persisted_count_when_unavailable(void)
{
    TEST_SECTION("ota_boot_guard_reset_post_handler -- omits persisted_count rather than fabricating "
                 "a value when boot_guard_get_persisted_count() itself cannot read it back");
    s_stub_boot_guard_reset_verified = true;
    s_stub_boot_guard_count = 0;
    s_stub_boot_guard_persisted_available = false;
    stub_headers_reset();
    s_last_err_code = 0;
    s_last_err_msg[0] = '\0';
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_boot_guard_reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"ok\":true") != NULL, "still reports ok:true from the reset itself");
    TEST_CHECK(strstr(s_last_resp_body, "persisted_count") == NULL,
              "omits the field entirely rather than printing a fabricated 0 or null when the "
              "read-back itself failed");
    s_stub_boot_guard_persisted_available = true;
}

static void test_boot_guard_reset_authenticated_reports_failure_honestly(void)
{
    TEST_SECTION("ota_boot_guard_reset_post_handler -- reports ok:false, not a bare 200 that implies "
                 "success, when boot_guard_reset_counter() could NOT verify the clear");
    s_stub_boot_guard_reset_verified = false; // the lying-write case, from the caller's side
    s_stub_boot_guard_persisted_available = true;
    s_stub_boot_guard_persisted_count = 2;
    stub_headers_reset();
    s_last_err_code = 0;
    s_last_err_msg[0] = '\0';
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_boot_guard_reset_post_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK -- it still responds 200 either way, "
              "the honesty is in the body, not the HTTP status");
    TEST_CHECK(s_last_err_code == 0, "an ordinary request is not refused at an auth step");
    TEST_CHECK(strstr(s_last_resp_body, "\"ok\":false") != NULL,
              "reports ok:false -- a caller (flash_firmware()) trusting a bare 200 as success would "
              "wrongly believe the recovery-mode counter was actually cleared");
}

// ---------------------------------------------------------------------------
// GET /api/ota/esp/status -- OPEN tier (route_tier_table.h), reachable with
// no session so pre-auth OTA clients keep working, but commit/dirty/
// build_date must be redacted to JSON null for a non-admin caller (the fix
// for the build-identity leak this route's OPEN test does not cover; see
// ota_esp_status_get_handler()'s own comment). recovery_mode/version/
// active_slot/etc. stay unredacted for every caller.
// ---------------------------------------------------------------------------

// Mints a real ADMIN or USER session in the real session table
// (http_session_table()) and returns the raw bearer token to hand to
// stub_header_set("Cookie", ...) -- exactly the path a real login would
// produce (web_auth_table_create_session() keyed by SHA-256 of the token,
// same hash http_auth_session_resolve() recomputes from the cookie it is
// given), so this exercises the real seam rather than a transcribed copy of
// it.
static const char *ota_status_test_make_session(web_auth_session_role_t role, const char *token) {
    uint8_t hash[32];
    size_t hash_len = 0;
    psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)token, strlen(token), hash, sizeof(hash), &hash_len);
    // Finding 1 fix (2026-09-17 web-auth adversarial review):
    // http_auth_session_resolve() now binds a session to the client IP it
    // was minted for, exact match. This file's ota_http_get_client_ip()
    // always falls back to the literal string "unknown" (getpeername()
    // has nothing real to answer against in a host test) -- the session
    // must be minted against that same fallback string, or resolution
    // correctly (and, before this fix, silently) fails.
    web_auth_table_create_session(http_session_table(), hash, "unknown", role, (uint32_t)0);
    return token;
}

// 2026-09-17 audit finding 6, corrected the same day: this test previously
// asserted that auth-off redacts commit/dirty/build_date (the AND-of-both-
// conjuncts gate, `is_admin = http_auth_policy_web_enabled() &&
// http_auth_caller_is_admin(req)`) -- but that redacted the build identity
// from EVERYONE on a default, never-configured board, including this
// project's own tooling (flash_firmware()'s post-flash verification has no
// session and never will). With auth off, any caller can already resolve as
// admin via http_auth_caller_is_admin() (the deliberate bootstrap behaviour
// WEB_AUTH_PLAN.md section 11 relies on for setting the first admin
// password), so redacting from that same caller protects nothing. Corrected
// gate: `may_see_build_identity = !http_auth_policy_web_enabled() ||
// http_auth_caller_is_admin(req)` -- show the real values whenever auth is
// off, and redact only once auth is on and the caller isn't an admin (the
// next three tests below).
static void test_ota_esp_status_web_auth_off_shows_build_identity(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- web auth OFF (default/never-configured board): "
                 "commit/dirty/build_date show their real values -- redacting from a caller who can "
                 "already bootstrap as admin protects nothing (corrected 2026-09-17)");
    web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    stub_headers_reset();
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":\"stub\"") != NULL,
              "auth off (default board) -- real commit value present (stub build_info.h)");
    TEST_CHECK(strstr(s_last_resp_body, "\"dirty\":false") != NULL,
              "auth off (default board) -- real dirty value present (FW_GIT_DIRTY stubbed to 0)");
    TEST_CHECK(strstr(s_last_resp_body, "\"build_date\":\"1970-01-01 00:00:00\"") != NULL,
              "auth off (default board) -- real build_date value present (stub build_info.h)");
    TEST_CHECK(strstr(s_last_resp_body, "\"recovery_mode\":false") != NULL,
              "recovery_mode still NOT redacted regardless of auth state");
    TEST_CHECK(strstr(s_last_resp_body, "\"version\":") != NULL,
              "version is still NOT redacted regardless of auth state");
}

static void test_ota_esp_status_unauthenticated_redacts_build_identity(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- web auth ON, no cookie: commit/dirty/build_date "
                 "redacted to null, recovery_mode still present");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    stub_headers_reset();
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":null") != NULL,
              "no session -- commit redacted to null");
    TEST_CHECK(strstr(s_last_resp_body, "\"dirty\":null") != NULL,
              "no session -- dirty redacted to null");
    TEST_CHECK(strstr(s_last_resp_body, "\"build_date\":null") != NULL,
              "no session -- build_date redacted to null");
    TEST_CHECK(strstr(s_last_resp_body, "\"recovery_mode\":false") != NULL,
              "recovery_mode is NOT redacted -- app.js's OPEN-tier dashboard banner needs it "
              "pre-auth (2026-09-08 incident fix)");
    TEST_CHECK(strstr(s_last_resp_body, "\"version\":") != NULL, "version is NOT redacted");
}

static void test_ota_esp_status_user_session_redacts_build_identity(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- web auth ON, USER-role session: still redacted, "
                 "identical to no session");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    const char *token = ota_status_test_make_session(WEB_AUTH_SESSION_ROLE_USER, "user-token-1");
    stub_headers_reset();
    char cookie[64];
    snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
    stub_header_set("Cookie", cookie);
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":null") != NULL,
              "USER role -- commit still redacted, not just NONE");
    TEST_CHECK(strstr(s_last_resp_body, "\"dirty\":null") != NULL,
              "USER role -- dirty still redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"build_date\":null") != NULL,
              "USER role -- build_date still redacted");
}

static void test_ota_esp_status_admin_session_gets_full_payload(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- web auth ON, ADMIN-role session: real "
                 "commit/dirty/build_date values");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    const char *token = ota_status_test_make_session(WEB_AUTH_SESSION_ROLE_ADMIN, "admin-token-1");
    stub_headers_reset();
    char cookie[64];
    snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
    stub_header_set("Cookie", cookie);
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":\"stub\"") != NULL,
              "ADMIN role -- real commit value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"dirty\":false") != NULL,
              "ADMIN role -- real dirty value present");
    TEST_CHECK(strstr(s_last_resp_body, "\"build_date\":\"1970-01-01 00:00:00\"") != NULL,
              "ADMIN role -- real build_date value present");
}

// Item 3 fix (2026-09-17 adversarial review, 1179e2d3): resolve_timeout_s()
// (http_session_iface.c) used to return WEB_AUTH_TIMEOUT_NEVER_S (0) whenever
// the policy record failed to load, and web_auth_session_is_valid() treats 0
// as "never expires" -- so a policy record that goes UNREADABLE (a bad CRC
// from flash corruption, say) failed CLOSED on the enable flag but OPEN on
// expiry: an admin session minted while the policy was healthy would stay
// valid forever once the record turned unreadable, instead of being treated
// as expired/denied like every other failure of that record. This test
// mints a real ADMIN session while the policy is healthy, then corrupts the
// LAST byte of the persisted policy blob (falls inside its trailing crc32
// field -- confirmed by reading web_auth_store.c's web_auth_policy_blob_t
// layout: {version, web_enabled, lcd_enabled, reserved[2], web_timeout_s,
// web_timeout_s, crc32}) via the public hal_kv_get_blob/hal_kv_set_blob API
// only -- this file links web_auth_store.c as a compiled object, not
// #include, so it has no access to that struct's definition or to
// load_blob()/set_blob_verified(), unlike test_web_auth_store.c's own
// unreadable-record test. A previously-valid ADMIN session must then be
// denied full payload, exactly as if it had expired.
static void test_ota_esp_status_admin_session_denied_when_policy_unreadable(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- policy record UNREADABLE: a previously-valid ADMIN "
                 "session is denied (fail closed on expiry, item 3), not treated as never-expiring");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted while healthy");
    const char *token = ota_status_test_make_session(WEB_AUTH_SESSION_ROLE_ADMIN, "admin-token-unreadable");

    // Corrupt the persisted policy blob's CRC via the public hal_kv API only.
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, "kiln_auth", HAL_KV_MODE_READ_WRITE, NULL) == HAL_OK,
              "setup: open kiln_auth namespace for corruption");
    uint8_t blob[64];
    size_t blob_len = sizeof(blob);
    TEST_CHECK(hal_kv_get_blob(&h, "auth_policy", blob, &blob_len) == HAL_OK,
              "setup: read back the persisted policy blob");
    TEST_CHECK(blob_len > 0 && blob_len <= sizeof(blob), "setup: policy blob length sane");
    blob[blob_len - 1] ^= 0xFFu; // flip the last byte -- inside the trailing crc32 field
    TEST_CHECK(hal_kv_set_blob(&h, "auth_policy", blob, blob_len) == HAL_OK,
              "setup: write back the corrupted policy blob");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "setup: commit the corruption");
    hal_kv_close(&h);

    stub_headers_reset();
    char cookie[64];
    snprintf(cookie, sizeof(cookie), HTTP_SESSION_COOKIE_NAME "=%s", token);
    stub_header_set("Cookie", cookie);
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":null") != NULL,
              "policy unreadable -- previously-valid ADMIN session now denied, commit redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"dirty\":null") != NULL,
              "policy unreadable -- dirty still redacted");
    TEST_CHECK(strstr(s_last_resp_body, "\"build_date\":null") != NULL,
              "policy unreadable -- build_date still redacted");
}

// 2026-09-17 review of the section 6 login route (WEB_AUTH_PLAN.md section
// 2b): resolve_role_for_request() (http_auth_http.c) used to SHA-256 the
// WHOLE raw Cookie header instead of parsing the named session cookie
// (HTTP_SESSION_COOKIE_NAME), so a second cookie on the same path -- legal
// per RFC 6265, and exactly what a real browser sends once anything else
// ever sets one -- silently changed the resolved session. These two tests
// exercise the real fix (extract_named_cookie() inside http_auth_http.c,
// exercised only indirectly here since it is file-static) via the same
// public handler the tests above use, with decoy cookies before and after
// the real one.
static void test_ota_esp_status_admin_session_survives_decoy_cookies(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- a Cookie header carrying OTHER cookies around "
                 "kiln_sid must still resolve the real session (the header-hashing bug this "
                 "fixes would have made this depend on which decoys are present)");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    const char *token = ota_status_test_make_session(WEB_AUTH_SESSION_ROLE_ADMIN, "admin-token-2");
    stub_headers_reset();
    char cookie[96];
    snprintf(cookie, sizeof(cookie), "a=1; " HTTP_SESSION_COOKIE_NAME "=%s; theme=dark", token);
    stub_header_set("Cookie", cookie);
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":\"stub\"") != NULL,
              "decoy cookies before/after kiln_sid do not prevent ADMIN resolution");
}

static void test_ota_esp_status_unnamed_cookie_value_is_not_a_session(void)
{
    TEST_SECTION("ota_esp_status_get_handler -- a Cookie header with NO kiln_sid= name (the "
                 "pre-fix format, a bare token) must resolve to no session, not accidentally "
                 "match by matching the whole header's hash");
    web_auth_policy_t policy = { .web_enabled = true, .lcd_enabled = false,
                                  .web_timeout_s = -1, .lcd_timeout_s = -1 };
    TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
    const char *token = ota_status_test_make_session(WEB_AUTH_SESSION_ROLE_ADMIN, "admin-token-3");
    stub_headers_reset();
    char cookie[64];
    snprintf(cookie, sizeof(cookie), "%s", token); // bare token, no "kiln_sid=" name
    stub_header_set("Cookie", cookie);
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_esp_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"commit\":null") != NULL,
              "no named kiln_sid cookie -- redacted exactly like no session at all");
}

// ---------------------------------------------------------------------------
// GET /api/boot_guard -- unauthenticated diagnostics, same exposure level as
// GET /api/status. Reports whatever boot_guard reports, honestly, with no
// auth gate to bypass first.
// ---------------------------------------------------------------------------

static void test_boot_guard_status_reports_count_and_recovery_mode(void)
{
    TEST_SECTION("ota_boot_guard_status_get_handler -- unauthenticated, reports the real count and "
                 "recovery-mode flag with no auth gate");
    s_stub_boot_guard_count = 7;
    s_stub_boot_guard_persisted_available = true;
    s_stub_boot_guard_persisted_count = 3;
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_boot_guard_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"boot_count\":7") != NULL, "reports the real boot count");
    TEST_CHECK(strstr(s_last_resp_body, "\"recovery_mode\":false") != NULL,
              "reports the real recovery-mode flag (this file's boot_guard_is_recovery_mode() stub "
              "always returns false)");
    TEST_CHECK(strstr(s_last_resp_body, "\"persisted_count\":3") != NULL,
              "also reports the live persisted count, distinct from boot_count");
    s_stub_boot_guard_count = 0;
}

static void test_boot_guard_status_omits_persisted_count_when_unavailable(void)
{
    TEST_SECTION("ota_boot_guard_status_get_handler -- omits persisted_count rather than fabricating "
                 "a value when the read-back itself fails");
    s_stub_boot_guard_count = 7;
    s_stub_boot_guard_persisted_available = false;
    s_last_resp_body[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    esp_err_t err = ota_boot_guard_status_get_handler(&req);

    TEST_CHECK(err == ESP_OK, "handler always returns ESP_OK");
    TEST_CHECK(strstr(s_last_resp_body, "\"boot_count\":7") != NULL, "still reports boot_count");
    TEST_CHECK(strstr(s_last_resp_body, "persisted_count") == NULL,
              "omits the field entirely rather than a fabricated value");
    s_stub_boot_guard_count = 0;
    s_stub_boot_guard_persisted_available = true;
}

// ---------------------------------------------------------------------------
// Finding 2 / Finding 3 coverage (2026-09-17 web-auth session review) --
// http_auth_extract_session_token()/extract_named_cookie() (http_auth_http.c)
// are linked into this executable for real (see the file header above), and
// this file's own stub_header_set()/stub_headers_reset() (defined further up
// for the httpd_req_get_hdr_value_len/_str stubs) give exactly the
// test-controllable "Cookie" header those functions need -- no separate
// executable required.

static void test_extract_session_token_skips_malformed_occurrence(void)
{
    // Finding 2: a malformed (empty-value) kiln_sid occurrence used to abort
    // the whole scan; the real cookie must still be found afterward.
    TEST_SECTION("http_auth_extract_session_token -- an earlier empty kiln_sid= does not hide a later valid one "
                 "(Finding 2)");
    stub_headers_reset();
    stub_header_set("Cookie", "kiln_sid=; other=1; kiln_sid=deadbeefcafef00d");

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    char out[128];
    bool ok = http_auth_extract_session_token(&req, out, sizeof(out));

    TEST_CHECK(ok, "scan continues past the malformed occurrence instead of failing outright");
    TEST_CHECK(strcmp(out, "deadbeefcafef00d") == 0, "the later, valid kiln_sid value is the one returned");
}

static void test_extract_session_token_large_cookie_header(void)
{
    // Finding 3: a Cookie header >= the old fixed 128-byte stack buffer must
    // still be parsed correctly (not silently dropped) now that the buffer
    // is heap-allocated to the header's real length.
    TEST_SECTION("http_auth_extract_session_token -- a >=128 byte Cookie header is still parsed (Finding 3)");
    stub_headers_reset();
    char big_cookie[300];
    // Several unrelated, longish cookies followed by a real kiln_sid --
    // total length deliberately well past 128 bytes.
    snprintf(big_cookie, sizeof(big_cookie),
             "unrelated_a=%s; unrelated_b=%s; kiln_sid=%s",
             "1111111111111111111111111111", "2222222222222222222222222222",
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcd");
    TEST_CHECK(strlen(big_cookie) >= 128, "test fixture is actually >= 128 bytes (sanity check on the fixture itself)");
    stub_header_set("Cookie", big_cookie);

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    char out[128];
    bool ok = http_auth_extract_session_token(&req, out, sizeof(out));

    TEST_CHECK(ok, "a Cookie header >= 128 bytes is still parsed, not silently dropped");
    TEST_CHECK(strcmp(out, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcd") == 0,
               "the real kiln_sid value at the end of the long header is extracted correctly");
}

// 2026-09-17 adversarial review of the Finding-1 fix (client_ip buffer
// size): ota_http_get_client_ip() used to pass inet_ntop()'s output buffer
// straight through without checking its return value. lwip's inet_ntop(),
// like BSD's, does not write to its output on failure, so that failure path
// left the caller's buffer holding whatever was already on the stack --
// undefined content then fed into a strcmp() security comparison. The fix
// pulls the "what goes in `out` on success vs. every failure" decision into
// ota_http_client_ip_finalize() (ota_http_util.h/.c), a pure function this
// test exercises directly without needing a real socket.
static void test_client_ip_finalize_writes_real_address_on_success(void)
{
    TEST_SECTION("ota_http_client_ip_finalize -- a resolved address is copied verbatim and reports true");
    char out[46];
    memset(out, 0x5A, sizeof(out)); // poison pattern -- would survive untouched if the function did nothing
    bool known = ota_http_client_ip_finalize(out, sizeof(out), "192.0.2.7");
    TEST_CHECK(known, "a real formatted address reports true (a real client IP)");
    TEST_CHECK(strcmp(out, "192.0.2.7") == 0, "the real address is copied into out verbatim");
}

static void test_client_ip_finalize_defined_on_null_formatted_addr(void)
{
    // This is the exact case the review flagged: formatted_addr == NULL
    // models httpd_req_to_sockfd() < 0, getpeername() != 0, OR inet_ntop()
    // returning NULL -- every failure path collapses to this one call.
    TEST_SECTION("ota_http_client_ip_finalize -- NULL formatted_addr (any failure path) leaves out defined, not "
                 "untouched/uninitialized, and reports false");
    char out[46];
    memset(out, 0x5A, sizeof(out)); // poison pattern
    bool known = ota_http_client_ip_finalize(out, sizeof(out), NULL);
    TEST_CHECK(!known, "an undetermined address reports false");
    TEST_CHECK(strcmp(out, "unknown") == 0, "out holds the defined sentinel \"unknown\", not leftover poison bytes");
    TEST_CHECK(out[0] != (char)0x5A, "the poison byte at out[0] was actually overwritten");
}

static void test_client_ip_finalize_terminates_with_undersized_buffer(void)
{
    // snprintf() truncates rather than overflows even when out_len is too
    // small for "unknown" (7 chars + NUL) -- confirms this function never
    // hands back a non-NUL-terminated buffer regardless of caller sizing.
    TEST_SECTION("ota_http_client_ip_finalize -- undersized out_len still NUL-terminates, never overflows");
    char out[4];
    memset(out, 0x5A, sizeof(out));
    bool known = ota_http_client_ip_finalize(out, sizeof(out), NULL);
    TEST_CHECK(!known, "still reports false (undetermined) even when the sentinel had to be truncated");
    TEST_CHECK(out[sizeof(out) - 1] == '\0', "out is NUL-terminated within the caller's buffer size");
}

// Bench 2026-10-03: with the single-slot table esp_ota_get_next_update_partition()
// returns the RUNNING `app` partition, and the application's POST /api/ota/esp
// went on to esp_ota_begin() (PARTITION_CONFLICT). The pure target check refuses
// that up front. ota_http_esp.c itself is target-only; the handler wiring is
// pinned by tools/check_ota_esp_refuses_running_target.ps1.
static void test_esp_target_usable_refuses_running_partition(void)
{
    TEST_SECTION("ota_http_esp_target_usable -- the running partition and NULL are refused, a distinct slot is allowed");
    // Distinct, non-const objects stand in for two esp_partition_t: const ints with
    // identical values can be folded to one address by /Gw + /OPT:ICF.
    static int slot_a = 1, slot_b = 2;
    TEST_CHECK(!ota_http_esp_target_usable(&slot_a, &slot_a), "target == running is refused (single-slot self-push)");
    TEST_CHECK(!ota_http_esp_target_usable(NULL, &slot_a), "a NULL target is refused");
    TEST_CHECK(!ota_http_esp_target_usable(NULL, NULL), "NULL target with NULL running is still refused");
    TEST_CHECK(ota_http_esp_target_usable(&slot_a, &slot_b), "a target distinct from the running partition is allowed");
}

// esp_ota_set_boot_partition() reporting OK is not proof: the helper reads the
// boot partition back and compares address and subtype.
static void test_boot_partition_set_and_verify(void)
{
    TEST_SECTION("boot_partition_set_and_verify -- read-back match passes, mismatch/NULL/set failure never report success");
    esp_partition_t want = { .address = 0x110000, .subtype = 0x10, .label = "app" };
    esp_partition_t other = { .address = 0x10000, .subtype = 0x00, .label = "recovery" };
    esp_partition_t same_addr_other_subtype = { .address = 0x110000, .subtype = 0x11, .label = "app" };

    TEST_CHECK(boot_partition_matches(&want, &want), "identical partition matches");
    TEST_CHECK(!boot_partition_matches(&want, &other), "different address does not match");
    TEST_CHECK(!boot_partition_matches(&want, &same_addr_other_subtype), "same address, different subtype does not match");
    TEST_CHECK(!boot_partition_matches(NULL, &want) && !boot_partition_matches(&want, NULL), "NULL on either side does not match");

    s_fake_boot_part = NULL; s_fake_set_ignored = false; s_fake_set_rc = ESP_OK;
    TEST_CHECK(boot_partition_set_and_verify(&want) == ESP_OK, "set that takes effect verifies OK");

    s_fake_boot_part = &other; s_fake_set_ignored = true;
    TEST_CHECK(boot_partition_set_and_verify(&want) == ESP_ERR_INVALID_STATE,
               "set reporting OK while the boot partition reads back as another one is an error");
    s_fake_boot_part = NULL;
    TEST_CHECK(boot_partition_set_and_verify(&want) == ESP_ERR_INVALID_STATE, "a NULL read-back is an error");
    s_fake_boot_part = &same_addr_other_subtype;
    TEST_CHECK(boot_partition_set_and_verify(&want) == ESP_ERR_INVALID_STATE, "a subtype-only mismatch is an error");

    s_fake_set_ignored = false; s_fake_set_rc = ESP_FAIL;
    TEST_CHECK(boot_partition_set_and_verify(&want) == ESP_FAIL, "a failed set propagates its own error");
    s_fake_set_rc = ESP_OK;
    TEST_CHECK(boot_partition_set_and_verify(NULL) == ESP_ERR_INVALID_ARG, "a NULL request is refused");
    s_fake_boot_part = NULL; // never leave it dangling at this function's stack locals
}

// Bounded drain after an early refusal: DONE only on a 0 read, FAIL on a
// negative read or an exhausted cap, CONTINUE otherwise.
static void test_refusal_drain_verdict(void)
{
    TEST_SECTION("ota_http_drain_verdict -- done on 0, fail on error or cap, otherwise continue");
    TEST_CHECK(ota_http_drain_verdict(0, 0, 30000u) == OTA_DRAIN_DONE, "0 bytes left is DONE");
    TEST_CHECK(ota_http_drain_verdict(0, 99999u, 30000u) == OTA_DRAIN_DONE, "a complete drain is DONE even past the cap");
    TEST_CHECK(ota_http_drain_verdict(4096, 100u, 30000u) == OTA_DRAIN_CONTINUE, "data read, time left is CONTINUE");
    TEST_CHECK(ota_http_drain_verdict(1, 29999u, 30000u) == OTA_DRAIN_CONTINUE, "one ms under the cap is CONTINUE");
    TEST_CHECK(ota_http_drain_verdict(4096, 30000u, 30000u) == OTA_DRAIN_FAIL, "cap reached is FAIL");
    TEST_CHECK(ota_http_drain_verdict(-1, 0, 30000u) == OTA_DRAIN_FAIL, "a read error is FAIL");
}

// ---------------------------------------------------------------------------
// Review finding D6: pico_img_stage.c (linked in for real above) writes
// offset/CRC bookkeeping that a caller's own chunk-length arithmetic must
// not be able to break. pico_img_stage_begin() erases only
// ceil(total_len / sector_size) sectors -- writing past total_len would
// land in un-erased flash -- so pico_img_stage_write_chunk() must refuse an
// overrun rather than trust every caller. s_fake_pico_img_partition above
// backs these calls; esp_partition_write() above is faked to always
// succeed, so this exercises pico_img_stage.c's own bookkeeping, not flash
// I/O.

static void test_pico_img_stage_offset_and_crc_bookkeeping(void)
{
    TEST_SECTION("pico_img_stage -- offset/CRC bookkeeping across chunks");
    pico_img_stage_ctx_t ctx;
    char fail_reason[96];
    pico_img_stage_begin_result_t result = PICO_IMG_STAGE_BEGIN_ERASE_FAILED; // poisoned
    const uint8_t chunk1[4] = { 0x01, 0x02, 0x03, 0x04 };
    const uint8_t chunk2[3] = { 0x05, 0x06, 0x07 };
    size_t total = sizeof(chunk1) + sizeof(chunk2);

    TEST_CHECK(pico_img_stage_begin(&ctx, total, fail_reason, sizeof(fail_reason), &result),
               "begin() succeeds against the fake partition");
    TEST_CHECK(result == PICO_IMG_STAGE_BEGIN_OK, "out-result reports OK on success");
    TEST_CHECK(ctx.written == 0 && ctx.total_len == total, "ctx starts at offset 0 with the given total");

    TEST_CHECK(pico_img_stage_write_chunk(&ctx, chunk1, sizeof(chunk1), fail_reason, sizeof(fail_reason)),
               "first chunk writes clean");
    TEST_CHECK(ctx.written == sizeof(chunk1), "written advances by exactly the first chunk's length");

    TEST_CHECK(pico_img_stage_write_chunk(&ctx, chunk2, sizeof(chunk2), fail_reason, sizeof(fail_reason)),
               "second chunk (landing exactly at total_len) writes clean");
    TEST_CHECK(ctx.written == total, "written now equals the full staged total, exactly, not more");

    uint32_t crc_two_calls = ctx.crc;
    pico_img_stage_ctx_t ctx_one_call;
    result = PICO_IMG_STAGE_BEGIN_ERASE_FAILED;
    TEST_CHECK(pico_img_stage_begin(&ctx_one_call, total, fail_reason, sizeof(fail_reason), &result),
               "begin() again for the single-call comparison");
    uint8_t whole[7];
    memcpy(whole, chunk1, sizeof(chunk1));
    memcpy(whole + sizeof(chunk1), chunk2, sizeof(chunk2));
    TEST_CHECK(pico_img_stage_write_chunk(&ctx_one_call, whole, sizeof(whole), fail_reason, sizeof(fail_reason)),
               "the same bytes written in one call also write clean");
    TEST_CHECK(ctx_one_call.crc == crc_two_calls,
               "CRC is identical whether the bytes arrive in two chunks or one -- pure running fold, "
               "no per-call reset");
}

static void test_pico_img_stage_erase_deferred_to_first_chunk(void)
{
    TEST_SECTION("pico_img_stage -- begin does not erase; first chunk does (audit L26)");
    pico_img_stage_ctx_t ctx;
    char fail_reason[64] = "";
    pico_img_stage_begin_result_t result;
    int before = g_erase_range_calls;
    TEST_CHECK(pico_img_stage_begin(&ctx, 6u, fail_reason, sizeof(fail_reason), &result), "setup: begin");
    TEST_CHECK(g_erase_range_calls == before, "begin alone destroys nothing (no erase)");
    const uint8_t chunk[3] = {1, 2, 3};
    TEST_CHECK(pico_img_stage_write_chunk(&ctx, chunk, sizeof(chunk), fail_reason, sizeof(fail_reason)), "first chunk");
    TEST_CHECK(g_erase_range_calls == before + 1, "first chunk erases once");
    TEST_CHECK(pico_img_stage_write_chunk(&ctx, chunk, sizeof(chunk), fail_reason, sizeof(fail_reason)), "second chunk");
    TEST_CHECK(g_erase_range_calls == before + 1, "second chunk does not erase again");
}

static void test_pico_img_stage_write_chunk_refuses_overrun(void)
{
    TEST_SECTION("pico_img_stage -- write_chunk refuses writing past the staged total (D6)");
    pico_img_stage_ctx_t ctx;
    char fail_reason[96];
    fail_reason[0] = '\0';
    pico_img_stage_begin_result_t result;
    const uint8_t chunk1[4] = { 0xAA, 0xBB, 0xCC, 0xDD };
    const uint8_t overrun_chunk[4] = { 0x11, 0x22, 0x33, 0x44 }; // 4 + 4 = 8 > total_len of 6

    TEST_CHECK(pico_img_stage_begin(&ctx, 6u, fail_reason, sizeof(fail_reason), &result),
               "begin() stages a 6-byte total");
    TEST_CHECK(pico_img_stage_write_chunk(&ctx, chunk1, sizeof(chunk1), fail_reason, sizeof(fail_reason)),
               "first 4 bytes, within budget, write clean");

    size_t written_before = ctx.written;
    uint32_t crc_before = ctx.crc;
    fail_reason[0] = '\0';
    bool ok = pico_img_stage_write_chunk(&ctx, overrun_chunk, sizeof(overrun_chunk), fail_reason,
                                         sizeof(fail_reason));
    TEST_CHECK(!ok, "a chunk that would push written past total_len is refused");
    TEST_CHECK(fail_reason[0] != '\0', "a non-empty failure reason is reported for the overrun");
    TEST_CHECK(ctx.written == written_before, "written is NOT advanced by the refused chunk");
    TEST_CHECK(ctx.crc == crc_before, "the CRC is NOT folded with the refused chunk's bytes");

    // A same-size chunk that lands EXACTLY on total_len must still succeed --
    // this is the boundary the overrun check must not falsely reject.
    const uint8_t exact_chunk[2] = { 0x55, 0x66 }; // 4 + 2 = 6 == total_len
    TEST_CHECK(pico_img_stage_write_chunk(&ctx, exact_chunk, sizeof(exact_chunk), fail_reason,
                                          sizeof(fail_reason)),
               "a chunk landing exactly at total_len (not past it) still succeeds");
    TEST_CHECK(ctx.written == 6u, "written now equals total_len exactly");
}

// ---------------------------------------------------------------------------
// N5 (opus review, 2026-09-20): content_len over the fake pico_img
// partition's 1 MiB size must be refused as TOO_LARGE at the
// pico_img_stage_begin() level AND as HTTP 400 at the full
// ota_pico_do_stage() level -- not just one or the other. s_fake_pico_img_partition
// above is exactly 0x100000 (1 MiB); 0x100001 is one byte past it.

static void test_pico_img_stage_begin_refuses_oversize(void)
{
    TEST_SECTION("pico_img_stage_begin -- content_len past the partition size is TOO_LARGE (N5)");
    pico_img_stage_ctx_t ctx;
    char fail_reason[96];
    fail_reason[0] = '\0';
    pico_img_stage_begin_result_t result = PICO_IMG_STAGE_BEGIN_OK; // poisoned
    bool ok = pico_img_stage_begin(&ctx, 0x100001u, fail_reason, sizeof(fail_reason), &result);
    TEST_CHECK(!ok, "begin() refuses a total_len larger than the staging partition");
    TEST_CHECK(result == PICO_IMG_STAGE_BEGIN_TOO_LARGE, "out-result names TOO_LARGE specifically");
    TEST_CHECK(fail_reason[0] != '\0', "a non-empty failure reason is reported");
}

static bool s_fake_fetch_busy;
static bool fake_fetch_busy_probe(void) { return s_fake_fetch_busy; }

static void test_heat_blocked_while_fetch_or_check_busy(void)
{
    TEST_SECTION("ota_http_heat_blocked_by_update -- a busy GitHub fetch/check blocks heat even with no OTA claim (WP8 re-review 8)");
    char reason[96];
    ota_http_set_fetch_busy_probe(NULL);
    TEST_CHECK(!ota_http_heat_blocked_by_update(reason, sizeof(reason)), "no probe registered -- heat not blocked");
    ota_http_set_fetch_busy_probe(fake_fetch_busy_probe);
    s_fake_fetch_busy = false;
    TEST_CHECK(!ota_http_heat_blocked_by_update(reason, sizeof(reason)), "probe idle -- heat not blocked");
    s_fake_fetch_busy = true;
    TEST_CHECK(ota_http_heat_blocked_by_update(reason, sizeof(reason)), "probe busy -- heat blocked");
    TEST_CHECK(s_last_heat_snap_fetch_busy, "the snapshot carried fetch_busy");
    s_fake_fetch_busy = false;
    ota_http_set_fetch_busy_probe(NULL);
}

// RW-02: an update check holds internal heap without claiming the update lock; the ESP OTA upload gate must
// still refuse. Calls the evaluator the same way the real gate does and compares busy vs idle.
static void test_check_interlocks_refuses_while_fetch_busy(void)
{
    TEST_SECTION("ota_http_check_interlocks -- refuses while an update fetch is busy (RW-02)");
    char reason[OTA_INTERLOCK_REASON_MAX];
    s_test_sweep_active = false;
    ota_http_set_fetch_busy_probe(fake_fetch_busy_probe);
    s_fake_fetch_busy = true;
    reason[0] = '\0';
    ota_interlock_result_t busy = ota_http_check_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(busy != OTA_INTERLOCK_OK, "a busy update fetch refuses the OTA upload");
    TEST_CHECK(strstr(reason, "update") != NULL || strstr(reason, "progress") != NULL,
               "the refusal names the running update");
    s_fake_fetch_busy = false;
    ota_http_set_fetch_busy_probe(NULL);
}

// The Pico boot auto-update re-checks the update gate AFTER taking the PICO claim (UP-01). The plain
// update gate counts that claim as "another update in progress", so the re-check refused every attempt
// (kiln 2026-11-29: "an update attempt stood down before it could start"). The claim-held variant must
// not count the caller's own claim, and must still refuse every other claim state and a busy fetch.
static void test_update_interlocks_claim_held_ignores_own_claim(void)
{
    TEST_SECTION("ota_http_check_update_interlocks_claim_held() -- the caller's own claim is not "
                 "'another update in progress'; any other claim state or a busy fetch still refuses");
    static int dummy_io;
    kiln_io_t *saved_io = s_io;
    s_test_sweep_active = false;
    g_stub_profile_state = PROFILE_EXEC_IDLE;
    s_fake_thermo_count = 1;
    s_io = (kiln_io_t *)&dummy_io;
    s_fake_io_read_result = ESP_OK;
    s_fake_io_relay_shadow = 0;
    ota_http_set_fetch_busy_probe(NULL);

    char reason[OTA_INTERLOCK_REASON_MAX];
    ota_interlock_result_t r;

    s_update_claim = OTA_UPDATE_PICO;
    reason[0] = '\0';
    r = ota_http_check_update_interlocks(true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "control: the plain update gate refuses while the PICO claim is held");
    reason[0] = '\0';
    r = ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO, true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "claim held as PICO, checked as PICO -> allowed");

    s_fake_io_relay_shadow = 0x08;
    r = ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO, true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "claim held as PICO but a relay is energized -> still refused");
    s_fake_io_relay_shadow = 0;

    s_update_claim = OTA_UPDATE_ESP;
    r = ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO, true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "claim held by ESP, checked as PICO -> refused");
    r = ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_ESP, true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_OK, "claim held as ESP, checked as ESP -> allowed");

    s_update_claim = OTA_UPDATE_NONE;
    r = ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO, true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "no claim held at all -> refused (caller claimed to hold one)");

    s_update_claim = OTA_UPDATE_PICO;
    ota_http_set_fetch_busy_probe(fake_fetch_busy_probe);
    s_fake_fetch_busy = true;
    r = ota_http_check_update_interlocks_claim_held(OTA_HTTP_CONTEXT_PICO, true, reason, sizeof(reason));
    TEST_CHECK(r == OTA_INTERLOCK_REFUSED, "claim held as PICO but an update fetch is busy -> refused");
    s_fake_fetch_busy = false;
    ota_http_set_fetch_busy_probe(NULL);

    s_update_claim = OTA_UPDATE_NONE;
    s_fake_thermo_count = 0;
    s_fake_io_read_result = ESP_FAIL;
    s_io = saved_io;
}

static void test_ota_pico_do_stage_refuses_oversize_with_http_400(void)
{
    TEST_SECTION("ota_pico_do_stage -- an oversize Content-Length is refused with HTTP 400, not 500 (N5)");
    memset(&s_rollback_test_safety, 0, sizeof(s_rollback_test_safety));
    ota_http_safety = &s_rollback_test_safety;
    s_last_err_code = 0;
    s_last_err_msg[0] = '\0';

    httpd_req_t req;
    memset(&req, 0, sizeof(req));
    req.content_len = 0x100001u; // one byte past s_fake_pico_img_partition's 1 MiB

    ota_pico_do_stage(&req, "10.0.0.1");

    TEST_CHECK(s_last_err_code == 400,
              "an oversize image is a CLIENT error (400), not a board-side failure (500) -- "
              "review finding D5's TOO_LARGE-vs-everything-else distinction, exercised end to end "
              "through the real handler rather than only at pico_img_stage_begin() in isolation");

    ota_http_safety = NULL; // restore -- every other test in this file expects ota_http_safety == NULL
}

// ---------------------------------------------------------------------------

static void test_upload_deadline_helpers(void)
{
    TEST_SECTION("ota_http_upload_budget_ms / deadline_passed -- overall upload cap");
    TEST_CHECK(ota_http_upload_budget_ms(0) == 60000u, "zero-length budget is the 60 s base");
    TEST_CHECK(ota_http_upload_budget_ms(2048u * 100u) == 60000u + 100000u, "2 KB/s minimum rate adds len/2048 s");
    TEST_CHECK(ota_http_upload_budget_ms((size_t)4u * 1024u * 1024u) == 60000u + 2048000u, "4 MiB does not overflow");
    TEST_CHECK(!ota_http_upload_deadline_passed(1000, 1000 + 60000, 60000), "exactly at budget is not yet past");
    TEST_CHECK(ota_http_upload_deadline_passed(1000, 1000 + 60001, 60000), "one ms past budget is past");
    TEST_CHECK(!ota_http_upload_deadline_passed(5000, 1000, 60000), "clock going backwards never trips");
    TEST_CHECK(OTA_HTTP_UPLOAD_SLOW_CODE == 503, "deadline status must be 503, never 408 (browser auto-resend)");
    TEST_CHECK(strncmp(OTA_HTTP_UPLOAD_SLOW_STATUS_LINE, "503 ", 4) == 0, "deadline status line is 503");
    TEST_CHECK(strcmp(OTA_HTTP_UPLOAD_SLOW_ERROR, "upload_too_slow") == 0, "deadline error name");
}

static void test_rollback_reboot_failure_releases_claim_op02(void)
{
    TEST_SECTION("ota_rollback_reboot_timer_cb -- OP-02: a failed reboot call releases the OTA claim");
    ota_http_update_end();
    TEST_CHECK(ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP), "claim taken (as the rollback handler does)");
    TEST_CHECK(ota_http_update_in_progress(NULL), "claim held before the task runs");
    ota_rollback_reboot_timer_cb(NULL); /* stub esp_ota_mark_app_invalid_rollback_and_reboot returns ESP_FAIL */
    TEST_CHECK(!ota_http_update_in_progress(NULL), "claim released after the reboot call failed");
}

static void test_update_start_refused_during_config_change(void)
{
    TEST_SECTION("CFGOWN: an update does not start during a restore, a kiln swap, a reset or any safety-config writer");
    ota_http_update_end();
    g_stub_restore_in_flight = true;
    TEST_CHECK(!ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP), "restore in flight: ESP update refused");
    TEST_CHECK(!ota_http_update_try_begin(OTA_HTTP_CONTEXT_PICO), "restore in flight: Pico update refused");
    g_stub_restore_in_flight = false;
    for (int w = SAFETY_CFG_WRITER_ASYNC_JOB; w <= SAFETY_CFG_WRITER_CT_GCAL; w++) { /* includes SWAP */
        g_stub_writer_owner = w;
        TEST_CHECK(!ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP), "a safety-config writer holds the claim: update refused");
    }
    g_stub_writer_owner = 0;
    g_reset_in_flight_depth = 1;
    TEST_CHECK(!ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP), "factory reset in flight: update refused");
    g_reset_in_flight_depth = 0;
    TEST_CHECK(!ota_http_update_in_progress(NULL), "a refused start leaves no update claim behind");
    g_stub_writer_after = 2;
    TEST_CHECK(!ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP) && !ota_http_update_in_progress(NULL), "a kiln change that starts between the test and the claim: refused, claim given back");
    TEST_CHECK(strstr(ota_http_update_refusal_text(), "settings are being changed") != NULL, "the refusal names the settings change");
    TEST_CHECK(strcmp(ota_http_update_refusal_name(), "settings_change_in_progress") == 0, "and its JSON name says so");
    g_stub_writer_owner = 0;
    TEST_CHECK(ota_http_update_try_begin(OTA_HTTP_CONTEXT_ESP), "everything idle: the update starts");
    TEST_CHECK(strcmp(ota_http_update_refusal_text(), "an update is already in progress") == 0, "and with an update it names the update");
    TEST_CHECK(strcmp(ota_http_update_refusal_name(), "update_in_progress") == 0, "and with an update the JSON name stays update_in_progress");
    ota_http_update_end();
}

void run_test_ota_http(void)
{
    test_upload_deadline_helpers();
    esp_err_t start_err = ota_http_start(NULL, NULL, NULL);
    // ESP_ERR_INVALID_STATE is expected (wifi_provision_http_get_server()
    // stubbed to NULL) -- s_ota_lock and every lockout/nonce state are
    // already initialized by the time ota_http_start() reaches that check
    // (see its own body), which is all these tests need.
    TEST_CHECK(start_err == ESP_ERR_INVALID_STATE || start_err == ESP_OK,
              "ota_http_start setup must reach the point of initializing s_ota_lock");

    test_authenticated_request_does_reach_interlock();
    test_factory_reset_refused_by_system_mode_gate_during_firing();
    test_recovery_boot_set_failed_restores_boot_target();
    test_factory_reset_execute_refused_by_mode_gate_during_firing();
    test_factory_reset_execute_refused_when_run_starts_during_dispatch();
    test_factory_reset_execute_runs_writer_barrier_after_mark();
    test_factory_reset_profiles_scopes_move_live_profile_epoch();
    test_factory_reset_http_refused_when_run_starts_during_dispatch();
    test_factory_reset_refused_when_another_reset_in_flight();
    test_factory_reset_mark_cleared_on_dispatch_failure_kept_after_erase();
    test_factory_reset_execute_refused_by_sweep_or_restore();
    test_factory_reset_execute_refused_when_sweep_starts_during_dispatch();
    test_factory_reset_http_refused_when_sweep_starts_during_dispatch();
    test_factory_reset_execute_reboot_task_failure_is_distinct();
    test_factory_reset_http_reboot_task_failure_reboots_inline();

    test_check_interlocks_refuses_during_zone_sweep();
    test_check_interlocks_refuses_during_guided_ct_cal();
    test_check_interlocks_ok_when_no_sweep();
    test_update_interlocks_ignore_temperature_refuse_relays();
    test_config_write_interlocks();
    test_live_hottest_for_ceiling();

    test_boot_guard_reset_authenticated_reports_success();
    test_boot_guard_reset_omits_persisted_count_when_unavailable();
    test_boot_guard_reset_authenticated_reports_failure_honestly();
    test_boot_guard_status_reports_count_and_recovery_mode();
    test_boot_guard_status_omits_persisted_count_when_unavailable();

    test_ota_esp_status_web_auth_off_shows_build_identity();
    test_ota_esp_status_unauthenticated_redacts_build_identity();
    test_ota_esp_status_user_session_redacts_build_identity();
    test_ota_esp_status_admin_session_gets_full_payload();
    test_ota_esp_status_admin_session_denied_when_policy_unreadable();
    test_ota_esp_status_admin_session_survives_decoy_cookies();
    test_ota_esp_status_unnamed_cookie_value_is_not_a_session();
    {
        // Leave web auth off for every test after this one -- matches the
        // state every other pre-existing test in this file assumed
        // (unauthenticated handler calls throughout) before these four ran.
        web_auth_policy_t policy = { .web_enabled = false, .lcd_enabled = false,
                                      .web_timeout_s = -1, .lcd_timeout_s = -1 };
        TEST_CHECK(hal_kv_init_partition(NULL) == HAL_OK, "setup: init default nvs partition");
    TEST_CHECK(web_auth_store_set_policy(&policy) == HAL_OK, "setup: policy persisted");
        stub_headers_reset();
    }

    test_pico_rollback_post_returns_pending_without_blocking();
    test_pico_rollback_worker_is_created_once_and_rearmed();
    test_pico_rollback_worker_body_runs_and_releases_claim();
    test_reboot_handlers_reply_only_after_task_created();
    test_rollback_reboot_failure_releases_claim_op02();
    test_update_start_refused_during_config_change();
    test_rollback_timer_create_failure_and_rearm_et03();
    test_esp_timer_stack_margin_registered_at_boot_et02();
    test_pico_rollback_status_reports_idle_before_any_request();
    test_pico_rollback_status_reports_pending_while_in_progress();
    test_pico_rollback_status_reports_all_four_outcomes_honestly();

    /* sw_reset_post_handler() now REFUSES the whole route if it cannot create
     * its reboot task, so the accepted-path tests below need the stub to
     * report success; test_sw_reset_reports_task_creation_failure() flips it
     * back to pdFAIL for its own duration. */
    g_stub_task_create_result = pdPASS;
    test_sw_reset_refuses_during_firing();
    test_sw_reset_refuses_while_pico_s9_latched();
    test_a1_pico_reason_mapping();
    test_sw_reset_refuses_while_paused();
    test_sw_reset_refuses_during_autotune();
    test_sw_reset_ok_when_idle();
    test_restart_opens_k4_held_after_a_firing();
    test_sw_reset_body_does_not_claim_trip_clearing();
    test_sw_reset_reports_task_creation_failure();
    test_sw_reset_does_not_touch_nvs();
    test_sw_reset_pico_outcome_mapping();
    test_sw_reset_pico_sentences_are_honest();
    test_credential_survives_factory_reset_wifi_scope();
    test_credential_survives_factory_reset_kiln_scope();
    test_credential_survives_factory_reset_profiles_scope();
    test_credential_survives_factory_reset_all_scope();
    test_factory_reset_erases_legacy_default_partition_keys();
    test_factory_reset_fails_loudly_when_legacy_erase_fails();
    test_legacy_erase_mid_loop_and_commit_failures_are_reported();
    test_factory_reset_wifi_scope_calls_esp_wifi_restore();
    test_factory_reset_all_scope_calls_esp_wifi_restore();
    test_factory_reset_kiln_scope_never_calls_esp_wifi_restore();
    test_factory_reset_profiles_scope_never_calls_esp_wifi_restore();
    test_extract_session_token_skips_malformed_occurrence();
    test_extract_session_token_large_cookie_header();

    test_client_ip_finalize_writes_real_address_on_success();
    test_client_ip_finalize_defined_on_null_formatted_addr();
    test_client_ip_finalize_terminates_with_undersized_buffer();
    test_esp_target_usable_refuses_running_partition();
    test_boot_partition_set_and_verify();
    test_refusal_drain_verdict();

    test_pico_img_stage_offset_and_crc_bookkeeping();
    test_pico_img_stage_erase_deferred_to_first_chunk();
    test_pico_img_stage_write_chunk_refuses_overrun();
    test_pico_img_stage_begin_refuses_oversize();
    test_ota_pico_do_stage_refuses_oversize_with_http_400();
    test_heat_blocked_while_fetch_or_check_busy();
    test_check_interlocks_refuses_while_fetch_busy();
    test_update_interlocks_claim_held_ignores_own_claim();
}

int main(void)
{
    run_test_ota_http();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
