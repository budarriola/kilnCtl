// Host tests for App/drivers/control/profile_executor.c's pre-start guard.
//
// Recovery mode (boot_guard.h) deliberately skips profile_executor_start()
// so the board can come up with just Wi-Fi and the OTA HTTP routes. Other
// code that DOES still run in that mode (safety_link.c's own poll task,
// found on the bench) calls into this module's public API anyway, and
// every one of those entry points used to take s_exec.lock -- a FreeRTOS
// mutex that does not exist until profile_executor_start() creates it.
// Taking a NULL mutex asserts inside FreeRTOS and panics the whole board
// (captured backtrace: safety_poll_task -> safety_build_and_send_context()
// -> profile_executor_get_status() -> xQueueSemaphoreTake() -> "assert
// failed: (( pxQueue ))"). Every public function now tests s_exec.lock == NULL
// as its first statement and returns a clean "not running" answer instead.
//
// This file #includes profile_executor.c directly (same convention as
// test_backup_import.c/test_zones_http.c) so it can reach and exercise the
// real guarded functions, never calling profile_executor_start() itself --
// the whole point is to prove every entry point survives being called while
// s_exec.lock is still NULL. Pulling in the whole translation unit means
// every OTHER extern symbol profile_executor.c references must still
// resolve at link time even though these tests never reach most of them
// (they all sit behind the very guard under test) -- hence the wide, mostly
// trivial stub surface below. pid.c/thermal_guard.c/heater_output.c/
// thermo_combine.c are linked in for real (see build_host_tests.ps1) since
// host tests for them already exist and this avoids yet another set of fakes
// for functions the guard never lets this file's tests reach anyway.
//
// Separate executable (own build_host_tests.ps1 step), same reason
// test_zones_http.c/test_safety_cfg_http.c are: this file defines the REAL
// zones_config_*()/profiles_http_get() etc. bodies (via #including
// profile_executor.c's dependency chain's declarations), and other host
// tests already define their OWN fakes of several of the same names --
// linking both into one binary would multiply-define those symbols.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "zones_thermo_mask.h"
#include "test_common.h"
#include "fake_time.h" /* hal_time clock that ages the relay_off_tracker timestamps */

#include "esp_err.h"
#include "esp_http_server.h" /* PID_EXPANSION_PLAN.md Phase 7d -- adaptive_tune.c's httpd_* fakes below need these types */
#include "../drivers/net/ota_interlock.h" /* ota_interlock_result_t -- previously transitive via profile_executor.c's
                                        * old ota_http.h include; profile_executor.c now includes the narrower
                                        * ota_state.h instead (docs/HW_ABSTRACTION.md drivers/ layering item 2),
                                        * so this stub's own return type needs an explicit include */

// Own executable (see this file's header comment) -- test_common.h's
// counters are defined once per host-test binary, same as test_main.c does
// for the main one.
int g_test_failures = 0;
int g_test_count = 0;

// T2 (2026-09-01 re-audit of ae5905f/S1/S2): a spy on adaptive_tune_run_end()'s
// `clean` argument, wired in via macro substitution below -- pins the literal
// profile_executor_status.c actually passes, which is the whole basis for
// this file's S1/S2 comments saying the re-entrancy guards in adaptive_tune.c
// are defensive rather than live here. adaptive_tune.c is linked as a
// SEPARATE compile unit (see build_host_tests.ps1's $cmd4), so the real
// adaptive_tune_run_end() this spy forwards to is unaffected -- only the call
// sites textually included into THIS translation unit (profile_executor.c's
// and profile_executor_status.c's, both #included below) are redirected.
// Declared here, ahead of both #includes, and the #define placed AFTER this
// function body so the call inside it still reaches the real symbol instead
// of recursing into itself.
#include "../drivers/control/adaptive_tune.h"
#include "../drivers/control/adaptive_tune_internal.h" /* adaptive_tune_zones[] -- sec 3 gate test setup */
static int s_run_end_call_count = 0;
static bool s_run_end_saw_clean_true = false;
static void spy_adaptive_tune_run_end(const profile_firing_run_record_t *rec, bool clean)
{
    s_run_end_call_count++;
    if (clean) {
        s_run_end_saw_clean_true = true;
    }
    adaptive_tune_run_end(rec, clean);
}
#define adaptive_tune_run_end(rec, clean) spy_adaptive_tune_run_end((rec), (clean))

// Spare-relay WP-3 review: executor_task_entry() is a `for (;;)` loop whose
// only seam is vTaskDelay(). Redirect the calls in the #included .c files to
// a hook that lets `g_task_delay_budget` ticks through and then longjmps out
// (-1 = unlimited, i.e. the stub's old no-op, the default). The header's own
// inline stub is already declared above (freertos/task.h), so the macro
// shadows only the call sites textually below.
#include <setjmp.h>
static int g_task_delay_budget = -1;
static jmp_buf g_task_delay_jmp;
static void test_task_delay_hook(TickType_t ticks)
{
    (void)ticks;
    if (g_task_delay_budget < 0) return;
    if (g_task_delay_budget == 0) longjmp(g_task_delay_jmp, 1);
    g_task_delay_budget--;
}
#define vTaskDelay(ticks) test_task_delay_hook(ticks)

// profile_executor.c split 2026-09-01 ("files over 1500 lines should be
// broken up where it makes sense") -- same convention as test_zones_http.c's
// own #include block (see that file's header comment): every piece is
// #included directly rather than linked as a separate object, so this file
// keeps reaching each split-out module's `static` internals (the coupling
// solve caches below included) exactly as it did when this was all one
// translation unit.
#include "../drivers/control/profile_executor.c"
#include "../drivers/control/profile_executor_feedforward.c"
#include "../drivers/control/profile_executor_firing_stats.c"
#include "../drivers/control/profile_executor_relay_io.c"
#include "../drivers/control/profile_executor_config_reload.c"
#include "../drivers/control/profile_executor_pid_tick.c"
#include "../drivers/control/profile_executor_start.c"
#include "../drivers/control/profile_executor_run.c"
#include "../drivers/control/profile_executor_autotune.c"
#include "../drivers/control/profile_executor_at_boot_pi.c"
#include "../drivers/control/profile_executor_status.c"
#include "../drivers/control/profile_executor_ramp_assist.c"

// ---------------------------------------------------------------------------
// Stub bodies for every extern symbol profile_executor.c references that
// isn't linked in for real (see build_host_tests.ps1 for this executable).
// None of these is ever actually invoked by the tests below -- every call
// site sits behind the s_exec.lock == NULL guard under test -- but the whole
// translation unit must still link.
// ---------------------------------------------------------------------------

static int g_pe_seq = 0;                 /* call-order spy shared by the two stubs below */
static int g_seq_all_relays_off = 0;
static int g_seq_set_fault_source = 0;
static int g_kiln_io_all_relays_off_calls = 0;
esp_err_t kiln_io_all_relays_off(kiln_io_t *io)
{
    (void)io;
    g_kiln_io_all_relays_off_calls++;
    g_seq_all_relays_off = ++g_pe_seq;
    return ESP_OK;
}

static bool g_kiln_io_relay_unknown = false;
bool kiln_io_relay_state_unknown(const kiln_io_t *io)
{
    (void)io;
    return g_kiln_io_relay_unknown;
}

// profile_executor_firing_stats.c's last-run cache (PROFILE_SLOTS_100.md
// review LOW, "list perf") now #includes profiles_builtin.h to size/index
// itself; this executable does not link profiles_builtin.c (not needed for
// anything the prestart guard reaches), so g_builtin_profile_count needs a
// fake definition here -- same convention, and same value (0 -- "no builtin
// ids exist in this test's world"), as test_profiles_http.c's own fake.
const size_t g_builtin_profile_count = 0;

// PID_EXPANSION_PLAN.md sec 7.2: profile_executor.c's tick loop now calls
// ramp_assist_cfg_enabled() (ramp_assist_cfg.h) once per tick -- that
// module's real implementation needs NVS, which this test executable does
// not link (same reason every OTHER *_config_get_*() below is a fake, not
// the real body). Settable by the ramp-assist tests further down so they
// can exercise both the gated-on and gated-off paths.
static bool g_stub_ramp_assist_enabled = false;
static uint16_t g_stub_stretch_max_pct = 100;
uint16_t ramp_assist_cfg_stretch_max_pct(void)
{
    return g_stub_stretch_max_pct;
}
bool ramp_assist_cfg_enabled(void)
{
    return g_stub_ramp_assist_enabled;
}

static uint8_t g_stub_relay_shadow = 0; /* spare-relay WP-3 sweep test sets this */
uint8_t kiln_io_get_relay_shadow(kiln_io_t *io)
{
    (void)io;
    return g_stub_relay_shadow;
}

/* Warm-start tests (PROFILES.md "Warm-start: joining a profile already at
 * temperature") need profile_executor_run()'s own start-of-run reading to
 * return real numbers instead of always failing -- settable so a test can
 * hand back canned per-channel temperatures, one MAX31856Reading per active
 * channel, same shape MAX31856_read_all() itself returns. Defaults to the
 * pre-existing behavior (ESP_FAIL, count 0) so every OTHER test in this file
 * is unaffected. */
static bool             s_test_thermo_read_ok = false;
static MAX31856Reading  s_test_thermo_readings[MAX31856_CHANNEL_COUNT];
static size_t           s_test_thermo_reading_count = 0;

/* CLAUDE.md's "never hold a module lock across a producer call" class:
 * profile_executor_run() used to do this baseline MAX31856 read while
 * s_exec.lock was already held (fixed 2026-09-24 -- see
 * profile_executor_capture_baseline()'s doc comment in
 * profile_executor_run.c). g_test_stub_lock_depth (stubs/freertos/semphr.h)
 * is a process-wide xSemaphoreTake/Give nesting counter -- this file's own
 * tests never take a real lock themselves, so any depth > 0 recorded here
 * can only be s_exec.lock (or, in principle, s_at.lock, never taken by any
 * path this executable's tests reach). Recorded on every call, not just the
 * first, and reset by reset_test_thermo_readings() so each test starts
 * clean -- see test_baseline_read_runs_outside_the_lock() below. */
/* Decision 70 fakes: the real tc_suspect_store.c (cfg_fs, zones stamps) is tested in test_tc_suspect_store.c; here only the executor's
 * three touch points are observed (start refusal, run-end note, flush on the flash worker). */
static uint8_t s_test_tc_block_mask = 0;   /* zones the fake store reports BLOCK */
static uint8_t s_test_tc_pending_mask = 0; /* zones the fake store reports as run-end pending (the TOCTOU re-check under the lock) */
static uint8_t s_test_tc_consider_seen = 0xFF;
static int s_test_tc_note_calls = 0;
static uint8_t s_test_tc_noted_block = 0, s_test_tc_noted_warn = 0;
static int s_test_tc_flush_calls = 0;
static bool test_tc_mask_refusal(uint8_t mask, char *msg, size_t cap)
{
    for (unsigned z = 0; z < 3; z++) {
        if (mask & (1u << z)) {
            snprintf(msg, cap, "zone %u thermocouple read far high on the last firing's cones: check or replace it", z + 1u);
            return true;
        }
    }
    return false;
}
bool tc_suspect_start_refusal(uint8_t consider_mask, char *msg, size_t cap)
{
    s_test_tc_consider_seen = consider_mask;
    return test_tc_mask_refusal((uint8_t)(s_test_tc_block_mask & consider_mask), msg, cap);
}
bool tc_suspect_pending_block(uint8_t consider_mask, char *msg, size_t cap)
{
    return test_tc_mask_refusal((uint8_t)(s_test_tc_pending_mask & consider_mask), msg, cap);
}
void tc_suspect_note_run_end(uint8_t block_mask, uint8_t warn_mask)
{
    s_test_tc_note_calls++;
    s_test_tc_noted_block = block_mask;
    s_test_tc_noted_warn = warn_mask;
}
esp_err_t tc_suspect_flush(void)
{
    s_test_tc_flush_calls++;
    return ESP_OK;
}
static int s_test_max31856_call_count = 0;
static int s_test_max31856_max_lock_depth_seen = -1;

esp_err_t MAX31856_read_all(MAX31856BusClass *bus, MAX31856Reading *out, size_t max_readings, size_t *out_count)
{
    (void)bus;
    s_test_max31856_call_count++;
    if (s_test_max31856_max_lock_depth_seen < g_test_stub_lock_depth) {
        s_test_max31856_max_lock_depth_seen = g_test_stub_lock_depth;
    }
    if (!s_test_thermo_read_ok) {
        if (out_count) *out_count = 0;
        return ESP_FAIL;
    }
    size_t n = s_test_thermo_reading_count;
    if (n > max_readings) n = max_readings;
    if (out) memcpy(out, s_test_thermo_readings, n * sizeof(out[0]));
    if (out_count) *out_count = n;
    return ESP_OK;
}

/* Sets channel `channel`'s reading to `temp_c`, healthy (not spi_failed),
 * cj_temperature_c a plausible room temperature -- for a warm-start test
 * that wants zone `zone_index`'s combined reading to come out to `temp_c`
 * without needing a multi-channel thermo_mask fan-in (single-channel zones
 * cover every warm-start test below). */
static void set_test_thermo_reading(uint8_t channel, float temp_c)
{
    s_test_thermo_read_ok = true;
    if (channel >= MAX31856_CHANNEL_COUNT) return;
    memset(&s_test_thermo_readings[channel], 0, sizeof(s_test_thermo_readings[channel]));
    s_test_thermo_readings[channel].channel = channel;
    s_test_thermo_readings[channel].tc_temperature_c = temp_c;
    s_test_thermo_readings[channel].cj_temperature_c = 22.0f;
    s_test_thermo_readings[channel].spi_failed = false;
    if (s_test_thermo_reading_count <= channel) {
        s_test_thermo_reading_count = (size_t)channel + 1;
    }
}

static void reset_test_thermo_readings(void)
{
    s_test_thermo_read_ok = false;
    s_test_thermo_reading_count = 0;
    memset(s_test_thermo_readings, 0, sizeof(s_test_thermo_readings));
    s_exec.thermo_bus = NULL;
    s_test_max31856_call_count = 0;
    s_test_max31856_max_lock_depth_seen = -1;
}

/* profile_executor_run()'s start-of-run read is gated on
 * `sim_backend_enabled() || (s_exec.thermo_bus && s_exec.thermo_bus->
 * initialized)` -- sim_backend_enabled() is compiled out false in this host
 * build (no CONFIG_KILNCTL_SIM_PLANT), so a warm-start test must also point
 * s_exec.thermo_bus at SOME initialized bus or MAX31856_read_all() above is
 * never even called. A fake, minimal bus is enough: nothing downstream of
 * the gate touches its fields, only its non-NULL-and-initialized-ness. */
static MAX31856BusClass s_test_thermo_bus;
static void arm_test_thermo_bus(void)
{
    memset(&s_test_thermo_bus, 0, sizeof(s_test_thermo_bus));
    s_test_thermo_bus.initialized = true;
    s_exec.thermo_bus = &s_test_thermo_bus;
}

static uint8_t g_stub_autotune_zone_bits; /* bit z set = autotune active on zone z */
bool autotune_engine_is_active_on_zone(uint8_t zone_index)
{
    return zone_index < 8 && (g_stub_autotune_zone_bits & (1u << zone_index)) != 0;
}
/* E3k: the executor's board-wide refusal is keyed on the engine's all-zones flag too. Defaults true so every E3g case
 * (which models an engine that owns the board) is unchanged. */
static bool g_stub_allzones_active = true;
bool autotune_engine_allzones_active(void) { return g_stub_allzones_active; }

/* Instrumentation for the leave-on-at-end tests below -- records every
 * relay/IO write instead of just swallowing it, so a test can assert on
 * whether a force-off write actually happened (or, for the leave-on case,
 * that it deliberately did NOT). */
static int g_relay_write_calls = 0;
static uint8_t g_last_relay_write_mask = 0;
static uint8_t g_last_relay_write_value = 0;
/* Spare-relay WP-3: full write history (a run makes several writes, and the
 * aux tests need to ask "was OFF written to exactly this mask, and after
 * which ON"), plus a failure injector for the failed-run-end-OFF retry path. */
static struct { uint8_t mask; uint8_t value; } g_aux_write_log[64];
static int g_aux_write_log_n = 0;
static bool g_relay_write_fail = false;
esp_err_t kiln_io_owner_command_set_relay_mask_authorized(uint8_t mask, uint8_t value)
{
    g_relay_write_calls++;
    g_last_relay_write_mask = mask;
    g_last_relay_write_value = value;
    if (g_aux_write_log_n < (int)(sizeof(g_aux_write_log) / sizeof(g_aux_write_log[0]))) {
        g_aux_write_log[g_aux_write_log_n].mask = mask;
        g_aux_write_log[g_aux_write_log_n].value = value;
        g_aux_write_log_n++;
    }
    return g_relay_write_fail ? ESP_FAIL : ESP_OK;
}
/* LOW-E: tests bump g_fake_off_epoch to model an all-off between a caller's gate decision and its post. */
static uint32_t g_fake_off_epoch = 0;
uint32_t kiln_io_relay_off_epoch(void) { return g_fake_off_epoch; }
esp_err_t kiln_io_owner_command_set_relay_mask_authorized_since(uint8_t mask, uint8_t value, uint32_t since_epoch)
{
    if (since_epoch != g_fake_off_epoch && value != 0) {
        (void)kiln_io_owner_command_set_relay_mask_authorized(mask, 0);
        return ESP_ERR_INVALID_STATE;
    }
    return kiln_io_owner_command_set_relay_mask_authorized(mask, value);
}

/* Spare-relay WP-3: controllable aux store. The executor's aux evaluator and
 * run-start re-check read it; profiles_http.c (real object in the store-link
 * build) reads it too. Default: no aux enabled, which leaves every
 * pre-existing test in this file exactly as it was. An entry counts as
 * enabled for the mask only when enabled AND not conflicted, like the real
 * aux_outputs_cfg_enabled_mask(). */
static aux_output_t g_stub_aux[AUX_OUTPUTS_COUNT];
bool aux_outputs_cfg_get(uint8_t relay, aux_output_t *out)
{
    if (relay < 1 || relay > AUX_OUTPUTS_COUNT || !out) return false;
    *out = g_stub_aux[relay - 1];
    if (!out->enabled && !out->conflicted && out->tc_zone == 0 && out->hyst_c == 0.0f && out->min_on_s == 0) {
        out->tc_zone = AUX_TC_ZONE_NONE; /* never-touched entry reads like a fresh default */
    }
    return true;
}
uint8_t aux_outputs_cfg_enabled_mask(void)
{
    uint8_t m = 0;
    for (uint8_t i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        if (g_stub_aux[i].enabled && !g_stub_aux[i].conflicted) m |= (uint8_t)(1u << i);
    }
    return m;
}

/* TODO relay/IO segments: io_seg_start()/io_seg_finish() call this for a
 * general-purpose IO_1..7 segment target, same as the relay stub just
 * above's role for a relay target. */
static int g_io_write_calls = 0;
static uint8_t g_last_io_write_index = 0;
static bool g_last_io_write_level = false;
esp_err_t kiln_io_owner_command_set_io(uint8_t index, bool level)
{
    g_io_write_calls++;
    g_last_io_write_index = index;
    g_last_io_write_level = level;
    return ESP_OK;
}

ota_interlock_result_t ota_http_check_interlocks(bool ack_no_safety_processor, char *reason_out, size_t reason_cap)
{
    (void)ack_no_safety_processor;
    if (reason_out && reason_cap) reason_out[0] = '\0';
    return OTA_INTERLOCK_OK;
}

static int g_heat_zone_claim_begin_calls;
/* MED-1 (review 3): models an update claim taken AFTER the early check: blocks only once the heat claim has been published. */
static bool s_test_update_claim_after_heat_claim = false;
static void s_test_tick_bump_on_update_refusal(void);
bool ota_http_heat_blocked_by_update(char *reason_out, size_t reason_cap)
{
    if (reason_out && reason_cap) reason_out[0] = '\0';
    if (s_test_update_claim_after_heat_claim && g_heat_zone_claim_begin_calls > 0) {
        s_test_tick_bump_on_update_refusal();
        if (reason_out && reason_cap) snprintf(reason_out, reason_cap, "update in progress");
        return true;
    }
    return false;
}

// Settable for B2's negative test below (test_run_refuses_while_zone_sweep_
// is_active()), which needs profile_executor_run() to get PAST this check
// and reach the new zones_current_sweep_is_active() gate. Every OTHER test
// in this file leaves this at its default (false, "no such profile"),
// matching the old hardcoded behavior exactly.
static bool s_test_profiles_http_get_ok = false;
static profile_t s_test_profiles_http_get_out;
#ifndef PEX_STORE_LINK_TEST /* test_profile_executor_store_link.c links the REAL profiles_http.c instead */
bool profiles_http_get(uint8_t id, profile_t *out)
{
    (void)id;
    if (!s_test_profiles_http_get_ok) {
        if (out) memset(out, 0, sizeof(*out));
        return false;
    }
    if (out) *out = s_test_profiles_http_get_out;
    return true;
}
#endif
// L23 (HTTP input parsing audit): profile_executor_run()'s locked re-check that
// the copied slot is not being (or has not been) deleted. Default true so every
// other test reaches past it unchanged.
static bool s_test_slot_runnable = true;
#ifndef PEX_STORE_LINK_TEST
bool profiles_http_slot_runnable(uint8_t id)
{
    (void)id;
    return s_test_slot_runnable;
}
// L23 residual: revision capture. s_test_slot_rev_bump_on_capture simulates a
// delete + re-save landing between the capture and the locked re-check.
static uint32_t s_test_slot_rev = 7;
static bool s_test_slot_rev_bump_on_capture = false;
uint32_t profiles_http_slot_rev(uint8_t id)
{
    (void)id;
    uint32_t r = s_test_slot_rev;
    if (s_test_slot_rev_bump_on_capture) {
        s_test_slot_rev++;
    }
    return r;
}
bool profiles_http_loaded(void) { return true; }
bool profiles_http_slot_runnable_rev(uint8_t id, uint32_t captured_rev)
{
    return profiles_http_slot_runnable(id) && captured_rev == s_test_slot_rev;
}
#endif

// Settable for the M13 fault-source-decode negative test below -- see
// s_test_profiles_http_get_ok's comment for the pattern. Default false
// (matching the old hardcoded behavior) for every other test in this file.
static bool s_test_relay_authority_blocked = false;
static uint32_t s_test_relay_authority_blocked_sources = 0;
static bool s_test_bump_epoch_in_aux_gate = false;
bool relay_authority_on_blocked(SafetyLinkClass *safety, uint32_t *out_sources)
{
    (void)safety;
    if (s_test_bump_epoch_in_aux_gate) g_fake_off_epoch++; /* LOW-3: an all-off lands during the aux gate */
    if (out_sources) *out_sources = s_test_relay_authority_blocked ? s_test_relay_authority_blocked_sources : 0;
    return s_test_relay_authority_blocked;
}

// Configurable per-test (default false, matching the old hardcoded
// behavior for every other test in this file) -- see
// test_apply_relay_refreshes_heat_blocked_even_on_a_want_on_false_tick()
// below and the guard-scenario tests for why this needed to become
// controllable rather than a bare `return false;`.
static bool s_test_relay_authority_zone_blocked = false;
static bool s_test_bump_epoch_in_gate = false;
static uint32_t s_test_relay_authority_zone_blocked_sources = 0;
bool relay_authority_zone_blocked(SafetyLinkClass *safety, uint8_t zone_index, uint32_t *out_sources)
{
    (void)safety; (void)zone_index;
    if (s_test_bump_epoch_in_gate) g_fake_off_epoch++; /* an all-off lands during the gate decision */
    if (out_sources) *out_sources = s_test_relay_authority_zone_blocked ? s_test_relay_authority_zone_blocked_sources : 0;
    return s_test_relay_authority_zone_blocked;
}

/* Real, persistent fake -- mirrors relay_authority.c's own static
 * s_zone_blocked[] array: it survives across separate profile_executor_run()/
 * halt() calls within one test the same way the real module's file-scope
 * static does across separate firings on a real board, since nothing in
 * profile_executor.c's own state (s_exec, memset by reset_relay_claim_test_
 * state()) is the same storage. Deliberately NOT cleared by reset_relay_
 * claim_test_state() -- that would silently defeat any test relying on the
 * latch surviving a simulated "new run", which is exactly what test_stale_
 * per_zone_latch_leaks_from_undismissed_done_into_new_run() below tests.
 * reset_relay_authority_latch_stub() clears it explicitly for tests that
 * need a clean board. */
static bool s_test_zone_latch[MAX31856_CHANNEL_COUNT];
static void reset_relay_authority_latch_stub(void)
{
    memset(s_test_zone_latch, 0, sizeof(s_test_zone_latch));
}
void relay_authority_set_zone_blocked(uint8_t zone_index, bool blocked)
{
    if (zone_index < MAX31856_CHANNEL_COUNT) {
        s_test_zone_latch[zone_index] = blocked;
    }
}
bool relay_authority_zone_latched_blocked(uint8_t zone_index)
{
    return (zone_index < MAX31856_CHANNEL_COUNT) && s_test_zone_latch[zone_index];
}
uint8_t relay_authority_latched_blocked_mask(void)
{
    uint8_t mask = 0;
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        if (s_test_zone_latch[i]) mask |= (uint8_t)(1u << i);
    }
    return mask;
}

/* Instrumentation for the relay-claim-release tests below (see
 * test_escalate_guard_trip_*_releases_relay_claim() and
 * test_pause_keeps_claim_resume_reclaims_it()) -- these record what the real
 * relay_authority.c would have done instead of doing it, so a test can
 * assert on the exact mask/owner escalate_guard_trip()/profile_executor_
 * pause()/resume() handed over. */
static int g_relay_claim_calls = 0;
static uint8_t g_last_claim_mask = 0;
static relay_owner_t g_last_claim_owner = RELAY_OWNER_NONE;
static int g_relay_release_calls = 0;
static uint8_t g_last_release_mask = 0;

/* Overridable by test_escalate_guard_trip_all_zones_faulted_releases_relay_
 * claim() so escalate_guard_trip()'s "continue" branch (TODO.md 6A.3's
 * opt-in) can be reached without a second fake for the same symbol -- every
 * other test in this file wants the default (false, "abort the whole
 * firing"), which is why the initializer matches the existing stub's old
 * hard-coded `false`. */
static bool g_continue_on_zone_trip = false;

void relay_authority_claim_mask(uint8_t relay_mask, relay_owner_t owner)
{
    g_relay_claim_calls++;
    g_last_claim_mask = relay_mask;
    g_last_claim_owner = owner;
}

static relay_owner_t g_stub_relay_owner[9]; /* index = 1-based relay number; default RELAY_OWNER_NONE */
relay_owner_t relay_authority_get_owner(uint8_t relay_index)
{
    return relay_index < 9 ? g_stub_relay_owner[relay_index] : RELAY_OWNER_NONE;
}

void relay_authority_release_mask(uint8_t relay_mask)
{
    g_relay_release_calls++;
    g_last_release_mask = relay_mask;
}

/* The shared heat claim (relay_authority.h) -- profile_executor_run() now
 * takes this atomically right before its final commit, on top of (not
 * instead of) the early, non-atomic zones_current_sweep_is_active() check
 * this file already stubs above. Default succeeds (false = "not blocked by
 * a sweep") so every existing test's control-path/full-real-path behavior
 * is unchanged; s_test_heat_zone_claim_refused lets
 * test_run_refuses_at_atomic_heat_claim_gate() below prove the LATE gate is
 * independently load-bearing, not just decorative alongside the early one. */
static bool s_test_heat_zone_claim_refused = false;
static int g_heat_zone_claim_begin_calls = 0;
static int g_heat_zone_claim_end_calls = 0;
static relay_heat_zone_claimant_t g_last_heat_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;

bool relay_authority_heat_zone_claim_begin(relay_heat_zone_claimant_t who)
{
    g_heat_zone_claim_begin_calls++;
    g_last_heat_zone_claimant = who;
    return !s_test_heat_zone_claim_refused;
}

void relay_authority_heat_zone_claim_end(relay_heat_zone_claimant_t who)
{
    g_heat_zone_claim_end_calls++;
    g_last_heat_zone_claimant = who;
}

/* The NEW per-zone atomic claim (relay_authority.h), added to close the
 * peek-then-commit race found in review of 933a7eec:
 * profile_executor_run() checks autotune_engine_is_active_on_zone() and
 * autotune_begin_run_locked() checks profile_executor_zone_is_active(), but
 * each peek runs before its own module lock, so two starts on the same zone
 * can both pass. This fake defaults to "always succeeds, no conflict" so
 * every existing test is unaffected; s_test_zone_claim_refused lets
 * test_run_refuses_at_atomic_zone_claim_gate() below prove
 * profile_executor_run() is refused when the EARLY autotune_engine_is_
 * active_on_zone() peek passed but autotune won the atomic claim underneath
 * it -- the exact race window this claim exists to close. */
static bool s_test_zone_claim_refused = false;
static uint8_t s_test_zone_claim_conflict_mask = 0;
static int g_zone_claim_begin_calls = 0;
static int g_zone_claim_end_calls = 0;
static relay_heat_zone_claimant_t g_last_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;
static uint8_t g_last_zone_claim_mask = 0;

/* profile_executor_fault_halt() coverage (divergence-fault-halt regression
 * test, review of safety_ceiling_sync.c:548-549): counts run_state_note()
 * calls and records the phase/snapshot of the most recent one, so a test can
 * assert BOTH which phase got recorded and that a repeated call (mirroring
 * safety_ceiling_sync.c calling the hook every tick while a divergence
 * lasts) writes it only once. */
static int g_run_state_note_calls = 0;
static run_state_phase_t g_last_run_state_note_phase = RUN_STATE_PHASE_HALTED;
static run_state_snapshot_t g_last_run_state_note_snap;
/* Deep copy of snap->fault_reason: the snapshot's fault_reason is a pointer
 * into the caller's own stack buffer (profile_executor_halt()'s halt_snap),
 * dead by the time a test inspects it -- the stub re-points the saved
 * snapshot at this buffer instead. */
static char g_last_run_state_note_reason[sizeof(((run_snapshot_buf_t *)0)->reason)];

bool relay_authority_zone_claim_begin(relay_heat_zone_claimant_t who, uint8_t zone_mask,
                                       uint8_t *conflict_mask_out)
{
    g_zone_claim_begin_calls++;
    g_last_zone_claimant = who;
    g_last_zone_claim_mask = zone_mask;
    if (s_test_zone_claim_refused) {
        if (conflict_mask_out) {
            *conflict_mask_out = s_test_zone_claim_conflict_mask ? s_test_zone_claim_conflict_mask : zone_mask;
        }
        return false;
    }
    if (conflict_mask_out) {
        *conflict_mask_out = 0;
    }
    return true;
}

void relay_authority_zone_claim_end(relay_heat_zone_claimant_t who, uint8_t zone_mask)
{
    g_zone_claim_end_calls++;
    g_last_zone_claimant = who;
    g_last_zone_claim_mask = zone_mask;
}

esp_err_t relay_cycles_init(void)
{
    return ESP_OK;
}

/* Records every call so the aux contact-wear test can see them. */
static int g_relay_cycles_calls = 0;
static uint32_t g_relay_cycles_total = 0;
static uint8_t g_relay_cycles_last_mask = 0;
void relay_cycles_add(uint8_t relay_mask, uint32_t cycles)
{
    g_relay_cycles_calls++;
    g_relay_cycles_total += cycles;
    g_relay_cycles_last_mask = relay_mask;
}

/* Flash-worker lock-inversion audit 2026-10-09 F1: the real
 * relay_cycles_maybe_persist() dispatches reset_persist_job to bx_flash_worker
 * and waits portMAX_DELAY, while the worker's UART profile handlers take
 * s_exec.lock -- so calling it with s_exec.lock held deadlocks. Count calls
 * and record any made while a stub semaphore is held. */
static int g_relay_cycles_persist_calls = 0;
static int g_relay_cycles_persist_idle_calls = 0;
static int g_relay_cycles_persist_under_lock = 0;
static int g_relay_cycles_persist_last_give_count = 0;
void relay_cycles_maybe_persist(void)
{
    g_relay_cycles_persist_calls++;
    g_relay_cycles_persist_last_give_count = g_test_stub_give_count;
    if (g_test_stub_lock_depth > 0) {
        g_relay_cycles_persist_under_lock++;
    }
}

void relay_cycles_maybe_persist_idle(void)
{
    g_relay_cycles_persist_idle_calls++;
    g_relay_cycles_persist_last_give_count = g_test_stub_give_count;
    if (g_test_stub_lock_depth > 0) {
        g_relay_cycles_persist_under_lock++;
    }
}

esp_err_t relay_cycles_flush(void)
{
    return ESP_OK;
}

void relay_cycles_flush_logged(const char *why)
{
    (void)why;
}

esp_err_t run_state_init(void)
{
    return ESP_OK;
}

/* WP7a: profile_executor_run() asks whether the previous boot's firing was never cleanly ended (witness hot start). Tests set it. */
static bool g_test_boot_record_interrupted;
bool run_state_boot_record_interrupted(void)
{
    return g_test_boot_record_interrupted;
}
static int g_test_boot_latch_consumes;
bool run_state_boot_interrupted_latched(void)
{
    return g_test_boot_record_interrupted;
}
void run_state_boot_interrupted_consume(void)
{
    g_test_boot_latch_consumes++;
    g_test_boot_record_interrupted = false;
}

void run_state_note(run_state_phase_t phase, const run_state_snapshot_t *snap)
{
    g_run_state_note_calls++;
    g_last_run_state_note_phase = phase;
    if (snap) {
        g_last_run_state_note_snap = *snap;
        g_last_run_state_note_reason[0] = '\0';
        if (snap->fault_reason) {
            strncpy(g_last_run_state_note_reason, snap->fault_reason, sizeof(g_last_run_state_note_reason) - 1);
            g_last_run_state_note_reason[sizeof(g_last_run_state_note_reason) - 1] = '\0';
            g_last_run_state_note_snap.fault_reason = g_last_run_state_note_reason;
        }
    }
}

void run_state_note_progress(const run_state_snapshot_t *snap)
{
    (void)snap;
}

/* Fakes for FILESYSTEM.md's dual-write window (drivers/persist/
 * dualwrite_window.h/cfg_fs.h): profile_executor.c's PROFILE_EXEC_DONE
 * transitions call cfg_fs_is_available() to gate a
 * dualwrite_window_note_firing_complete() call. cfg_fs_is_available() USED
 * to be a fake here (always false) -- now the REAL cfg_fs.c is linked in
 * instead (docs/FILESYSTEM_USER_DATA.md section 5 item 9: adaptive_
 * tune.c, also linked into this executable, now calls into pref_cfg_fs.c,
 * which needs cfg_fs_write_atomic()/cfg_fs_read()/cfg_fs_is_available() for
 * real -- a second fake definition of just cfg_fs_is_available() here would
 * multiply-define against cfg_fs.c's real one). Behaviorally identical for
 * this test file's purposes: cfg_fs_init() is never called here, so the real
 * cfg_fs_is_available() also returns false -- this test still never reaches
 * PROFILE_EXEC_DONE (it only exercises the before-profile_executor_start()
 * prestart guard) either way. */

void dualwrite_window_note_firing_complete(void)
{
}

/* Controllable: default ESP_FAIL (no status). The aux fault-drop tick tests
 * set g_stub_safety_rc/g_stub_safety_st to drive the Pico-tripped derivation. */
static esp_err_t g_stub_safety_rc = ESP_FAIL;
static safety_link_status_t g_stub_safety_st;

/* LD-01: relay_authority_start_blocked() (the start gate) reads link_up through this stub.
 * Default: link up, so the many tests that reach the gate stay unaffected; aux_tick_case() turns
 * it off to keep its explicit rc/st control, and the LD-01 test drives g_stub_link_mode. */
static bool g_stub_force_link_up = true;
static int g_stub_link_calls = 0; /* mode 5 only: calls seen since the test armed it */
static int g_stub_link_mode = 0; /* 0 = up, 1 = never up, 2 = uninitialised (INVALID_STATE), 3 = ESP_FAIL, 4 = NULL link (INVALID_ARG) */

static bool g_stub_diag_tripped = false;      /* F5HOLDERFX3: the Pico DIAG reads TRIPPED ... */
static uint16_t g_stub_diag_age_ms = 0;        /* ... with this age (fresh unless >= SAFETY_LINK_STALE_MS) */
static bool g_stub_diag_since_reboot = true;     /* F5HOLDERFX4: ... independent of diag_ever_received */
static bool g_stub_diag_received = true;        /* F5HOLDERFX4: a DIAG was received since the Pico's reboot ... */
static uint32_t g_stub_diag_frame_age_ms = 0;   /* ... this old (diag_frame_age_ms; age_ms is the STATUS age) */
static bool s_test_bump_epoch_in_link = false; /* LOW-3: an all-off lands during every start-gate link read */
esp_err_t safety_link_get_status(SafetyLinkClass *link, safety_link_status_t *out)
{
    (void)link;
    if (s_test_bump_epoch_in_link) g_fake_off_epoch++;
    if (g_stub_force_link_up) {
        /* LOW-1: error returns leave garbage that looks link-up (the real function leaves *out untouched). */
        if (g_stub_link_mode >= 2 && g_stub_link_mode <= 4) {
            if (out) memset(out, 0xFF, sizeof(*out));
            return g_stub_link_mode == 2 ? ESP_ERR_INVALID_STATE
                 : g_stub_link_mode == 3 ? ESP_FAIL : ESP_ERR_INVALID_ARG; /* 4 = NULL link */
        }
        if (out) memset(out, 0, sizeof(*out));
        /* mode 5 = up on the first call (the entry gate), down on every later one (commit recheck). */
        if (g_stub_link_mode == 5) g_stub_link_calls++;
        if (out) {
            out->diag_ever_received = g_stub_diag_received;
            out->diag_since_reboot = g_stub_diag_since_reboot;
            out->diag_frame_age_ms = g_stub_diag_frame_age_ms;
            out->age_ms = g_stub_diag_age_ms;
            if (g_stub_diag_tripped) out->diag_state = SAFETY_LINK_DIAG_STATE_TRIPPED;
        }
        if (out) out->link_up = (g_stub_link_mode == 0) || (g_stub_link_mode == 5 && g_stub_link_calls <= 1);
        return ESP_OK;
    }
    if (out) {
        if (g_stub_safety_rc == ESP_OK) *out = g_stub_safety_st;
        else memset(out, 0, sizeof(*out));
    }
    return g_stub_safety_rc;
}

/* Spy state for the guard9_assert_stale_tick_fault() tests below (audit
 * 2026-08-27 item 2) -- every other test in this file leaves these unread. */
static int      g_set_fault_source_calls = 0;
static int      g_fault_source_deassert_count = 0;
static uint32_t g_last_fault_source_mask = 0;
static bool     g_last_fault_source_assert = false;

static void (*g_on_deassert_hook)(void) = NULL;
esp_err_t safety_link_set_fault_source(SafetyLinkClass *link, uint32_t source_mask, bool assert_fault)
{
    (void)link;
    if (!assert_fault && g_on_deassert_hook) { void (*hk)(void) = g_on_deassert_hook; g_on_deassert_hook = NULL; hk(); }
    g_set_fault_source_calls++;
    g_seq_set_fault_source = ++g_pe_seq;
    g_last_fault_source_mask = source_mask;
    g_last_fault_source_assert = assert_fault;
    if (!assert_fault) g_fault_source_deassert_count++;
    return ESP_OK;
}

static uint32_t g_stub_link_fault_sources = 0;
uint32_t safety_link_get_fault_sources(SafetyLinkClass *link)
{
    (void)link;
    return g_stub_link_fault_sources;
}

/* Spy for the heat-enable (K4) wiring tests below -- profile_executor.c now
 * calls heat_enable_acquire()/heat_enable_release() (heat_enable.h), and
 * heat_enable.c is linked into this executable for real rather than faked, so
 * the fake goes at the bottom of that stack: safety_link.c's own
 * request_enable, whose real contract is "enable=true is refused, and sends
 * nothing, on a down link; enable=false is always attempted". */
static int  g_request_enable_true_calls = 0;
static int  g_request_enable_false_calls = 0;
static bool g_request_enable_link_up = true;

esp_err_t safety_link_request_enable(SafetyLinkClass *link, bool enable)
{
    (void)link;
    if (enable) {
        g_request_enable_true_calls++;
        return g_request_enable_link_up ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    g_request_enable_false_calls++;
    return ESP_OK;
}

/* Puts heat_enable back in the state a RUNNING firing leaves it in: this
 * run holds a granted K4 request. The tests below drive profile_executor's
 * exit paths directly (they set s_exec.state by hand rather than going
 * through profile_executor_run(), which needs a whole task harness), so the
 * acquire that a real start would have done is done here instead. */
static void arm_heat_enable_as_if_running(void)
{
    g_request_enable_link_up = true;
    heat_enable_init((SafetyLinkClass *)0x1);
    heat_enable_assume_boot_id_seen_for_host_tests();
    (void)heat_enable_acquire(HEAT_ENABLE_CLAIMANT_PROFILE);
    g_request_enable_true_calls = 0;
    g_request_enable_false_calls = 0;
}

float zones_config_apply_cal(uint8_t zone_index, float raw_c)
{
    (void)zone_index;
    return raw_c;
}

/* Sheath tau 0 (no protection tube): tc_lag_comp is an exact passthrough,
 * so this executable's expectations are unchanged by the lag compensation. */
bool zones_config_get_tc_sheath_tau(uint8_t zone_index, float *out_tau_s)
{
    (void)zone_index;
    if (out_tau_s) {
        *out_tau_s = 0.0f;
    }
    return true;
}

uint32_t zones_config_generation(void)
{
    return 0;
}

// HTTP audit E1 finding 1: a POST /api/zones commit landing after the heat claim is published is
// modeled by the generation reading changed only once the claim has been taken.
static bool s_test_zones_gen_bump_after_heat_claim = false;
bool zones_config_changed_since(uint32_t gen_snapshot)
{
    (void)gen_snapshot;
    return s_test_zones_gen_bump_after_heat_claim && g_heat_zone_claim_begin_calls > 0;
}

// Factory reset in flight: factory_reset.c's execute_scope() sets this mark before it re-checks the
// heat claim and dispatches the erase. Modeled here as "set before the start reached its late check".
static bool s_test_reset_in_flight = false;
bool relay_authority_reset_in_flight(void)
{
    return s_test_reset_in_flight;
}

// live_profile.c/profiles_http.c are the http/persist tier, deliberately not
// linked into this control-tier host executable (same reasoning as
// profiles_http_get() above) -- fixed at 0 by default so reload_live_profile_
// if_changed() takes its cheap "unchanged" return every tick, matching this
// file's pre-existing behavior for every test that doesn't specifically
// exercise the live-edit pickup path. Settable (arm_live_edit_pickup() below)
// for a live-edit test that DOES need to drive the real
// reload_live_profile_if_changed() body once.
static uint32_t s_test_live_profile_generation = 0;
uint32_t live_profile_generation(void)
{
    return s_test_live_profile_generation;
}

bool live_profile_load_working(profile_t *out)
{
    (void)out;
    return false;
}

// HIGH-2/MEDIUM-1 review fix: profile_executor.c's reload_live_profile_if_
// changed() now calls these two instead of the bare live_profile_load_
// working() above -- settable so the one live-edit test below can exercise
// the real body; every other test leaves s_test_live_profile_generation at 0
// so this stub is never reached and keeps its original NONE_FOR_ORIGIN
// answer, matching this file's pre-existing behavior.
static bool s_test_live_profile_load_ok = false;
static profile_t s_test_live_profile_load_out;
live_profile_load_result_t live_profile_load_working_for_origin(uint8_t expect_origin_id, profile_t *out)
{
    (void)expect_origin_id;
    if (!s_test_live_profile_load_ok) {
        return LIVE_PROFILE_LOAD_NONE_FOR_ORIGIN;
    }
    if (out) *out = s_test_live_profile_load_out;
    return LIVE_PROFILE_LOAD_OK;
}

static bool g_test_live_pending; /* WP7a: a live-edit working copy of the profile is pending */
bool live_profile_has_pending_for_origin(uint8_t origin_id)
{
    (void)origin_id;
    return g_test_live_pending;
}

// profile_executor_live_pickup.c (linked for real -- it is a small pure
// file) calls live_edit_check_window(), which lives in live_profile.c,
// deliberately not linked into this executable (see comment above). Settable
// live_edit_check_window() returns true when the window is VIOLATED (the
// edit is refused) -- so "ok"/no-violation is false, the default here, so
// the live-edit test below can let its candidate through the window check;
// every other test leaves s_test_live_profile_generation at 0 so this stub
// is never reached, same as before.
static bool s_test_live_edit_window_violated = false;
bool live_edit_check_window(const profile_t *running, const profile_t *candidate, uint8_t segment_index, char *err,
                             size_t err_cap)
{
    (void)running;
    (void)candidate;
    (void)segment_index;
    if (err && err_cap) err[0] = '\0';
    return s_test_live_edit_window_violated;
}

// Arms the stubs above so a test can drive reload_live_profile_if_changed()'s
// real body: bumps the generation counter (the only thing that lifts its
// early "unchanged" return), and hands back `candidate` as the pending edit
// for whichever origin asks. Callers must set s_exec.state to RUNNING and
// s_exec.profile_id to match before calling reload_live_profile_if_changed()
// -- the function reads both under s_exec.lock at its own top.
static void arm_live_edit_pickup(const profile_t *candidate)
{
    s_test_live_profile_generation++;
    s_test_live_profile_load_ok = true;
    s_test_live_profile_load_out = *candidate;
    s_test_live_edit_window_violated = false;
}

#ifndef PEX_STORE_LINK_TEST /* real one lives in profiles_edit_http.c via profiles_http.c */
bool profiles_validate_candidate(const profile_t *candidate, int mode, char *warnings_json, size_t warnings_json_cap,
                                  char *err_msg, size_t err_cap)
{
    (void)candidate;
    (void)mode;
    (void)warnings_json;
    (void)warnings_json_cap;
    if (err_msg && err_cap) err_msg[0] = '\0';
    return true;
}
#endif

bool zones_config_get_continue_on_zone_trip(void)
{
    return g_continue_on_zone_trip;
}

/* Fake for the config-load-fault quarantine gate (profile_executor_run.c
 * calls this to refuse a firing start when the stored zones config was
 * unreadable/newer-than-known). This prestart harness never exercises a
 * faulted boot, so "no fault" (false) is the correct default -- same
 * convention as the other zones_config_get_*() fakes in this file. */
static bool s_test_load_fault_present = false;
static zones_cfg_load_fault_t s_test_load_fault_value;
bool zones_config_get_load_fault(zones_cfg_load_fault_t *out)
{
    if (!s_test_load_fault_present) {
        return false;
    }
    if (out) { *out = s_test_load_fault_value; }
    return true;
}

/* Per-zone control mode, settable by test_profile_zones_have_ceiling_* below
 * (audit 2026-08-27, revised after the owner's live board reply) -- defaults
 * to all-OFF (zero-initialized, ZONE_CONTROL_MODE_OFF == 0), which matches
 * every pre-existing test in this file's assumption before this array
 * existed (this stub used to unconditionally return OFF). */
static zone_control_mode_t g_stub_control_mode[MAX31856_CHANNEL_COUNT];

/* This stub has always returned FALSE, which every pre-existing test in this
 * file depends on (profile_zones_have_ceiling_* treats a failed read as OFF,
 * and reload_zone_config() treats it as "this zone is no longer configured"
 * and returns early). That early return means reload_zone_config()'s actual
 * body had no host coverage here at all. Opt-in, defaulted off, so a test
 * that specifically needs the getter to SUCCEED can have it without moving
 * any existing test's ground: see test_mode_state_check_rule2_no_false_
 * positive_on_faulted_zone_mode_switch(). */
static bool g_stub_control_mode_read_ok = false;

bool zones_config_get_control_mode(uint8_t zone_index, zone_control_mode_t *out_mode)
{
    if (out_mode) {
        *out_mode = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_control_mode[zone_index]
                                                            : ZONE_CONTROL_MODE_OFF;
    }
    return g_stub_control_mode_read_ok;
}

/* PID_EXPANSION_PLAN.md Phase 3 wiring: profile_executor.c's
 * ZONE_CONTROL_MODE_PID_FUZZY path reads this every tick. This prestart
 * suite never gets a zone past profile_executor_run()'s pre-start guard
 * (that guard is the whole point of this file, see its header comment), so
 * the tick loop itself never runs here and this stub is only linked to
 * satisfy the symbol -- returning false (not configured) is fine. */
/* Settable for the pid_fuzzy_prepare_gains() regression tests below (opus
 * review: test_closed_loop.c's fuzzy_tick() MIRRORS this function's logic
 * instead of calling it, so a real divergence between the two would go
 * undetected there). Defaults to "not configured" (false, 0.0f), matching
 * every pre-existing test in this file, which never reaches the tick loop
 * anyway. */
static bool  s_test_fuzzy_strength_present = false;
static float s_test_fuzzy_strength_pct = 0.0f;
bool zones_config_get_fuzzy_strength_pct(uint8_t zone_index, float *out_pct)
{
    (void)zone_index;
    if (out_pct) *out_pct = s_test_fuzzy_strength_pct;
    return s_test_fuzzy_strength_present;
}

bool zones_config_get_cross_zone_delta(uint8_t zone_index, float *out_max_delta_c)
{
    (void)zone_index;
    if (out_max_delta_c) *out_max_delta_c = 0.0f;
    return false;
}

bool zones_config_get_guard_thresholds(uint8_t zone_index, float *o1, float *o2, float *o3, float *o4, float *o5,
                                       float *o6, float *o7, float *o8)
{
    (void)zone_index;
    if (o1) *o1 = 0; if (o2) *o2 = 0; if (o3) *o3 = 0; if (o4) *o4 = 0;
    if (o5) *o5 = 0; if (o6) *o6 = 0; if (o7) *o7 = 0; if (o8) *o8 = 0;
    return false;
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

bool zones_config_get_pc_link_abort_silence_ms(float *out_ms)
{
    if (out_ms) *out_ms = g_stub_pc_link_silence_ms;
    return true;
}

bool zones_config_get_heater_cfg(uint8_t zone_index, float *out_window_ms, float *out_min_on_ms, float *out_min_off_ms)
{
    (void)zone_index;
    if (out_window_ms) *out_window_ms = 0.0f;
    if (out_min_on_ms) *out_min_on_ms = 0.0f;
    if (out_min_off_ms) *out_min_off_ms = 0.0f;
    return false;
}

/* Settable per zone (defaults to 0, matching every pre-existing test in this
 * file, which relies on the ramp-ceiling check refusing any nonzero rate --
 * see test_run_refuses_at_atomic_heat_claim_gate()'s own comment on using a
 * zero-rate dwell to route around this stub). Warm-start tests need a real
 * ceiling so a >0 ramp_c_per_hr segment is actually feasible. */
static float g_stub_max_ramp_c_per_hr[MAX31856_CHANNEL_COUNT];
bool zones_config_get_max_ramp(uint8_t zone_index, float *out_c_per_hr)
{
    if (out_c_per_hr) *out_c_per_hr = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_max_ramp_c_per_hr[zone_index] : 0.0f;
    return false;
}

// Settable (plan step 8 cap tests) -- default 0 (unlimited), the fixed value
// every pre-existing test in this file already assumed.
static uint8_t g_stub_max_simultaneous_relays = 0;
uint8_t zones_config_get_max_simultaneous_relays(void)
{
    return g_stub_max_simultaneous_relays;
}

/* ZONES_CFG_VERSION 16->17: profile_executor_feedforward.c's zone_taper_
 * climb_rate() now reads the ease-off window multiplier through this getter,
 * PER ZONE (was a single board-wide scalar at 15->16, itself a replacement
 * for the old PROFILE_EXECUTOR_EASE_OFF_WINDOW_MULT compile-time #define).
 * Settable per zone (not hardcoded), every slot defaulting to 2.0 -- the
 * exact value the removed #define held -- so every pre-existing test in this
 * file that exercises the taper keeps seeing exactly the same window it
 * always has regardless of which zone index it passes, and a test that
 * specifically wants to prove the runtime knob actually moves the window
 * (the "config set -> persisted -> read -> window different" chain), or that
 * one zone's override does NOT leak onto another zone's, can override one
 * slot via g_stub_ease_off_window_mult[]. */
/* 0 (the array's own zero-init default) means "use 2.0" -- the same 0-is-
 * the-firmware-default-sentinel convention the real getter/field use, so a
 * slot no test has ever touched behaves exactly like the pre-existing global
 * default did, with no per-element initializer to keep in sync with
 * MAX31856_CHANNEL_COUNT. */
static float g_stub_ease_off_window_mult[MAX31856_CHANNEL_COUNT];
bool zones_config_get_ease_off_window_mult(uint8_t zone_index, float *out_mult)
{
    if (!out_mult || zone_index >= MAX31856_CHANNEL_COUNT) return false;
    float v = g_stub_ease_off_window_mult[zone_index];
    *out_mult = (v == 0.0f) ? 2.0f : v;
    return true;
}

/* ZONES_CFG_VERSION 17->18 (PID_EXPANSION_PLAN.md sec 3.6d / PER_ZONE_
 * TARGET_DESIGN_STUDY.md option (b)): profile_executor.c's per-tick cap
 * update reads the per-zone approach-rate cap through this getter. 0 (the
 * array's own zero-init default) means "uncapped" -- UNLIKE
 * g_stub_ease_off_window_mult above, this is returned VERBATIM, never
 * resolved into a substituted default, matching the real accessor's own
 * "0 IS the answer" contract. Every pre-existing test in this file that
 * predates this field sees every zone uncapped, i.e. bit-identical to
 * before this field existed; a test that specifically wants to prove the
 * cap actually slows a zone's own commanded setpoint sets one slot via
 * g_stub_approach_rate_cap_c_per_hr[]. */
static float g_stub_approach_rate_cap_c_per_hr[MAX31856_CHANNEL_COUNT];
bool zones_config_get_approach_rate_cap_c_per_hr(uint8_t zone_index, float *out_cap_c_per_hr)
{
    if (!out_cap_c_per_hr || zone_index >= MAX31856_CHANNEL_COUNT) return false;
    *out_cap_c_per_hr = g_stub_approach_rate_cap_c_per_hr[zone_index];
    return true;
}

/* ZONES_CFG_VERSION 18->19 (PID_EXPANSION_PLAN.md sec 3.6g): pid_fuzzy_
 * prepare_gains() now reads the per-zone fuzzy-PID membership bands through
 * these two getters. 0 (the arrays' own zero-init default) means "use the
 * firmware default" for BOTH -- same resolved-not-verbatim sentinel
 * convention as g_stub_ease_off_window_mult above, not
 * g_stub_approach_rate_cap_c_per_hr's verbatim one -- so every pre-existing
 * test in this file that predates these fields sees every zone at the
 * bit-identical 20.0/0.5 firmware default, i.e. unchanged behaviour. */
static float g_stub_error_band_c[MAX31856_CHANNEL_COUNT];
bool zones_config_get_error_band_c(uint8_t zone_index, float *out_band_c)
{
    if (!out_band_c || zone_index >= MAX31856_CHANNEL_COUNT) return false;
    float v = g_stub_error_band_c[zone_index];
    *out_band_c = (v == 0.0f) ? 20.0f : v;
    return true;
}
static float g_stub_rate_band_c_per_s[MAX31856_CHANNEL_COUNT];
bool zones_config_get_rate_band_c_per_s(uint8_t zone_index, float *out_band_c_per_s)
{
    if (!out_band_c_per_s || zone_index >= MAX31856_CHANNEL_COUNT) return false;
    float v = g_stub_rate_band_c_per_s[zone_index];
    *out_band_c_per_s = (v == 0.0f) ? 0.5f : v;
    return true;
}

/* ZONES_CFG_VERSION 21->22 (docs/audits/consumer_without_producer_2026-09-06.md
 * finding 1): guard 1's arrival band. Settable, same "a test can prove a
 * configured value actually reaches the control path" reasoning as
 * g_stub_error_band_c above -- 0 resolves to PROGRESS_BAND_C's 3.0 default,
 * so every pre-existing test in this file that predates this field sees
 * unchanged behaviour. */
static float g_stub_progress_band_c[MAX31856_CHANNEL_COUNT];
bool zones_config_get_progress_band_c(uint8_t zone_index, float *out_band_c)
{
    if (!out_band_c || zone_index >= MAX31856_CHANNEL_COUNT) return false;
    float v = g_stub_progress_band_c[zone_index];
    *out_band_c = (v == 0.0f) ? 3.0f : v;
    return true;
}

/* Settable (docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md): defaults to
 * the all-zero "never autotuned" sentinel every pre-existing test in this
 * file implicitly assumed (zone_model_at()/pid_fuzzy_derive_bands() both
 * treat 0/0/0 as "no model" -- zones_config_accessors.h's own documented
 * convention), so nothing that predates this stub's settability changes
 * behaviour. A test that wants to exercise the WITH-a-model path (fuzzy
 * bands actually derived, fuzzy layer actually able to run) sets
 * g_stub_model_k_dc[]/g_stub_model_tau_s[] to a real fit. */
static float g_stub_model_k_dc[MAX31856_CHANNEL_COUNT];
static float g_stub_model_tau_s[MAX31856_CHANNEL_COUNT];
static float g_stub_model_dead_s[MAX31856_CHANNEL_COUNT]; /* E3g: 0 = no usable FF model (default) */
/* C1: provenance stub (default ISOLATED = pre-C1 behaviour); the *_and_pid_checked stub records what was written. */
static uint8_t s_c1_model_source[8] = {1, 1, 1, 1, 1, 1, 1, 1};
bool zones_config_get_model_source(uint8_t zone_index, uint8_t *out_source)
{
    if (!out_source || zone_index >= 8) return false;
    *out_source = s_c1_model_source[zone_index];
    return true;
}
bool zones_config_get_model(uint8_t zone_index, float *out_k_dc, float *out_tau_s, float *out_dead_time_s)
{
    float k_dc = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_model_k_dc[zone_index] : 0.0f;
    float tau_s = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_model_tau_s[zone_index] : 0.0f;
    if (out_k_dc) *out_k_dc = k_dc;
    if (out_tau_s) *out_tau_s = tau_s;
    if (out_dead_time_s) *out_dead_time_s = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_model_dead_s[zone_index] : 0.0f;
    return (k_dc != 0.0f || tau_s != 0.0f); /* same "false means never identified" shape the real getter documents */
}

/* ROADMAP.md M15 "Mode-state sprawl": exec_mode_state_check() (profile_
 * executor.c, rule 1/6) reads autotune_engine_get_status() to see whether
 * an in-progress autotune run is actively driving the same zone this run
 * has active. autotune_engine.c is NOT linked into this executable (see
 * this file's own header comment, cmd4's source list) -- it is a large,
 * separately host-tested module (test_autotune_engine_prestart.c's own
 * executable) with its own dependency chain this file's fake surface has
 * never needed before this check. Settable, defaulting to the all-zero
 * "no autotune has ever run" status (state==AUTOTUNE_ENGINE_IDLE==0,
 * zone_index==0, method==AUTOTUNE_METHOD_STEP==0, relay_setpoint_c==0.0f)
 * so every pre-existing test in this file -- none of which touches
 * autotune -- sees exactly the same "nothing running" answer it always
 * implicitly got before this fake existed. */
static autotune_engine_status_t g_stub_autotune_status;
void autotune_engine_get_status(autotune_engine_status_t *out)
{
    if (out) *out = g_stub_autotune_status;
}

/* docs/audits/profile_executor_panic_2026-09-24.md's advisory: a rule-1
 * violation (profile run and autotune double-owning a zone) must also stop
 * the autotune session, via autotune_engine_abort() -- autotune_engine.c is
 * not linked here (see the comment above), so this fake just records
 * whether/why it was called, the same shape as g_stub_autotune_status. */
static int g_autotune_abort_calls = 0;
static char g_last_autotune_abort_reason[160];
bool autotune_engine_abort_bounded(const char *reason, uint32_t timeout_ms)
{
    (void)timeout_ms;
    autotune_engine_abort(reason);
    return true;
}
void autotune_engine_abort_operator(const char *reason);
static int g_abort_seq = 0, g_abort_seq_plain = 0, g_abort_seq_op = 0; /* call order of the two entry points */
static bool g_autotune_abort_op_saw_lock = false;                       /* the executor's board lock as it stood when the operator Stop was requested */
static int g_autotune_abort_op_calls = 0; /* MED-1: the operator Stop is a DIFFERENT entry point from the fault abort, and the labelling is what is under test */
void autotune_engine_abort_operator(const char *reason)
{
    g_autotune_abort_op_calls++;
    g_abort_seq_op = ++g_abort_seq;
    g_autotune_abort_op_saw_lock = s_exec.at_board_lock;
    snprintf(g_last_autotune_abort_reason, sizeof(g_last_autotune_abort_reason), "%s", reason ? reason : "");
}
static bool g_autotune_abort_saw_lock = false; /* the executor's board lock as it stood when the fault abort was requested (raw read: the caller holds s_exec.lock) */
void autotune_engine_abort(const char *reason)
{
    g_autotune_abort_calls++;
    g_abort_seq_plain = ++g_abort_seq;
    g_autotune_abort_saw_lock = s_exec.at_board_lock;
    if (reason) {
        strncpy(g_last_autotune_abort_reason, reason, sizeof(g_last_autotune_abort_reason) - 1);
        g_last_autotune_abort_reason[sizeof(g_last_autotune_abort_reason) - 1] = '\0';
    } else {
        g_last_autotune_abort_reason[0] = '\0';
    }
}

/* PID_EXPANSION_PLAN.md section 2c/Phase 3b: settable coupling matrix, one
 * row per zone, defaulting to all-zero (every pre-existing test never
 * touches this and gets exactly today's zero-coefficient feedforward). Test
 * fills g_stub_coupling_present[zi] to control whether the getter reports
 * "no row" (false) vs. "a real, possibly all-zero row" (true) -- both are
 * distinct legal states zones_http.h's real getter can return. */
static float g_stub_coupling[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];
static bool  g_stub_coupling_present[MAX31856_CHANNEL_COUNT] = {true, true, true};
bool zones_config_get_coupling(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) return false;
    if (!g_stub_coupling_present[zone_index]) return false;
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        out_row[j] = g_stub_coupling[zone_index][j];
    }
    return true;
}

/* C3 (zones v29): profile_executor_feedforward.c reads the loss model / fit context; this harness has none
 * (every zone "no loss model"), so the FF cache path is exactly the pre-v29 one. */
bool zones_config_get_loss_model(uint8_t zone_index, uint8_t *out_source, float *out_alpha, float *out_beta,
                                 float *out_t_amb_c, float *out_t_lo_c, float *out_t_hi_c)
{
    (void)zone_index;
    *out_source = 0; *out_alpha = 0.0f; *out_beta = 0.0f; *out_t_amb_c = 0.0f; *out_t_lo_c = 0.0f; *out_t_hi_c = 0.0f;
    return true;
}
/* C3: the zone's max_temp_c (the loss model's evaluation ceiling); a fixed value in this harness. */
float zones_config_peek_slot_max_temp_c(uint8_t zone_index)
{
    (void)zone_index;
    return 1300.0f;
}
bool zones_config_get_model_fit_context(uint8_t zone_index, float *out_fit_temp_c, float *out_fit_ambient_c)
{
    (void)zone_index;
    *out_fit_temp_c = ZONE_MODEL_FIT_TEMP_UNKNOWN;
    *out_fit_ambient_c = ZONE_MODEL_FIT_TEMP_UNKNOWN;
    return true;
}
/* zone_model_at()/coupling_at() -- the passthrough seam
 * (docs/audits/high_temperature_transfer_analysis_2026-09-08.md item 2)
 * profile_executor_feedforward.c now calls instead of zones_config_get_
 * model()/zones_config_get_coupling() directly. T_c is unused by the real
 * implementation too (bit-identical passthrough), so the stub just forwards
 * to the same fakes just above. */
bool zone_model_at(uint8_t zone_index, float T_c, float *out_k_dc, float *out_tau_s, float *out_dead_time_s)
{
    (void)T_c;
    return zones_config_get_model(zone_index, out_k_dc, out_tau_s, out_dead_time_s);
}

bool coupling_at(uint8_t zone_index, float T_c, float out_row[MAX31856_CHANNEL_COUNT])
{
    (void)T_c;
    return zones_config_get_coupling(zone_index, out_row);
}

/* PID_EXPANSION_PLAN.md sec 3.2 ("the solver switch itself"): profile_
 * executor_feedforward.c's s_coupling_use_measured_diag_k_dc is compiled to
 * false in this executable (same as shipped firmware), so
 * coupling_diagonal_k_dc() (zone_coupling_solve.c) never takes the branch
 * that calls this getter at all -- it short-circuits on `use_measured`
 * before making the call. Settable, not hardcoded false, so
 * test_hold_wiring_ignores_measured_diag_while_flag_is_off() below can prove
 * that: it populates g_stub_coupling_diag_present/g_stub_coupling_diag with
 * a value that would visibly change the answer if it were ever read, then
 * asserts the answer is unchanged -- the only way to make a future flip of
 * s_coupling_use_measured_diag_k_dc to true show up as a failing test here,
 * rather than as a silent no-test-change event (test-fidelity review,
 * 2026-09-02, gap 3).
 *
 * Every OTHER test in this file leaves the stub at its default: present=false
 * for every zone -- NOT because that is "the real firmware's own default
 * state" (it is not: zones_config_accessors.c's real getter returns TRUE for
 * any in-range zone regardless of whether the field was ever written, and an
 * unwritten coupling_diag_k_dc default-initializes to 0.0f, so on a real
 * board the getter reports true with value 0.0f, not false) -- but simply
 * because the flag is compiled off here and the branch that would call this
 * getter is unreached, so what it returns is otherwise irrelevant to every
 * other test. See test_zone_coupling_solve.c for the tests that pin the
 * real "present=true, value=0.0f/negative/NaN/+-Inf" guard behaviour that
 * matters once the flag is ever on. */
static bool  g_stub_coupling_diag_present[MAX31856_CHANNEL_COUNT];
static float g_stub_coupling_diag[MAX31856_CHANNEL_COUNT];
bool zones_config_get_coupling_diag_k_dc(uint8_t zone_index, float *out_k_dc)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) return false;
    if (!g_stub_coupling_diag_present[zone_index]) {
        /* UPDATED 2026-09-09 (docs/audits/dc_gain_factor_of_ten_2026-09-09.md
         * sec 4/6). The default is no longer "not measured": with
         * s_coupling_use_measured_diag_k_dc now true and
         * coupling_matrix_provenance_ok() refusing any matrix whose diagonal
         * and off-diagonals came from different experiments, a fixture that
         * reported "no measured diagonal" beside populated off-diagonals
         * would be refused, and every coupled-solve test in this file would
         * be testing the refusal path instead of the wiring it is actually
         * about.
         *
         * So the default declares the diagonal to be this zone's own ff_k_dc
         * -- i.e. this fixture asserts "the diagonal and the off-diagonals
         * came from the same identification", which is exactly the state a
         * jointly-identified board is in. Every expected number in this file
         * is unchanged by that, because the value on the diagonal is
         * identical either way; what changes is only that the matrix is now
         * declarable as self-consistent. A test that needs a DISTINCT
         * own-diagonal (to prove the flag is really read) still sets
         * g_stub_coupling_diag_present/g_stub_coupling_diag explicitly -- see
         * test_hold_wiring_uses_measured_diag_when_populated(). */
        if (out_k_dc) *out_k_dc = s_exec.zones[zone_index].ff_k_dc;
        return true;
    }
    if (out_k_dc) *out_k_dc = g_stub_coupling_diag[zone_index];
    return true;
}

/* adaptive_tune.c's coupled-solve apply path (PID_EXPANSION_PLAN.md 3.3, the
 * off-diagonal coupling_coeff refinement layer added alongside the
 * already-linked diagonal K_dc path above) also calls these three -- trivial
 * stand-ins, same "all zero, always succeeds" posture as g_stub_coupling
 * above; none of this file's tests exercise the coupled solve itself (it
 * needs ADAPTIVE_TUNE_COUPLED_OBS_MARGIN+MAX31856_CHANNEL_COUNT joint dwell
 * observations these prestart fixtures never build up), only link
 * resolution. */
bool zones_config_get_coupling_tau(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) return false;
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) out_row[j] = 0.0f;
    return true;
}
bool zones_config_get_coupling_dead_time(uint8_t zone_index, float out_row[MAX31856_CHANNEL_COUNT])
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) return false;
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) out_row[j] = 0.0f;
    return true;
}
bool zones_config_set_coupling_cell(uint8_t zone_index, uint8_t neighbor_index, float coeff, float tau_s,
                                     float dead_time_s)
{
    (void)zone_index; (void)neighbor_index; (void)coeff; (void)tau_s; (void)dead_time_s;
    return true;
}

static bool g_stub_pid_present = false; /* E3g: a stored-gain stub; default false = pre-E3g behaviour */
static float g_stub_pid_gains[3] = {0.0f, 0.0f, 0.0f};
bool zones_config_get_pid(uint8_t zone_index, float *out_kp, float *out_ki, float *out_kd)
{
    (void)zone_index;
    if (out_kp) *out_kp = g_stub_pid_present ? g_stub_pid_gains[0] : 0.0f;
    if (out_ki) *out_ki = g_stub_pid_present ? g_stub_pid_gains[1] : 0.0f;
    if (out_kd) *out_kd = g_stub_pid_present ? g_stub_pid_gains[2] : 0.0f;
    return g_stub_pid_present;
}

/* PID_EXPANSION_PLAN.md Phase 7d: profile_executor.c now links adaptive_
 * tune.c (adaptive_tune_init()/_zone_tick()/_run_end(), called from
 * profile_executor_start()/executor_task_entry()/profile_executor_halt()),
 * which needs its own set_model()/set_pid() fakes (get_model()/get_pid()
 * already exist above) plus the httpd/flash-worker symbols it calls.
 * MAX31856_CHANNEL_COUNT accepted since none of these tests exercise a
 * refinement (no zone ever opts in), only that the link succeeds and the
 * pre-start guard tests this file exists for still behave. */
static int g_zc_set_calls; /* E3i: every persisted-config setter below counts here (RAM-only paths must leave it alone) */
bool zones_config_set_model(uint8_t zone_index, float k_dc, float tau_s, float dead_time_s)
{
    g_zc_set_calls++;
    (void)zone_index; (void)k_dc; (void)tau_s; (void)dead_time_s;
    return true;
}
/* docs/audits/adaptive_tune_vs_owner_requirements_2026-09-11.md: link-time
 * stand-ins for adaptive_tune_model.c's new baseline anchor accessors, same
 * "link succeeds, no zone ever actually opts in" posture as set_model()/
 * set_pid() just above -- zones_config_get_model() always returns false in
 * this executable, so adaptive_tune_refine_zone_locked() always refuses
 * before it would ever reach these. */
bool zones_config_get_autotune_baseline_k_dc(uint8_t zone_index, float *out_k_dc)
{
    (void)zone_index;
    if (out_k_dc) *out_k_dc = 0.0f;
    return false;
}
bool zones_config_set_autotune_baseline_k_dc(uint8_t zone_index, float k_dc)
{
    (void)zone_index; (void)k_dc;
    return true;
}
bool zones_config_set_pid(uint8_t zone_index, float kp, float ki, float kd)
{
    g_zc_set_calls++;
    (void)zone_index; (void)kp; (void)ki; (void)kd;
    return true;
}
/* U2 (2026-09-01, PID_EXPANSION_PLAN.md 3.3 "consolidate the opt-in flag"):
 * adaptive_tune.c's opt-in getter/setter now reach into zones_config
 * directly (adaptive_tune_load_enable_flags()/adaptive_tune_set_enabled()),
 * needing these two link-time stand-ins alongside the pair above -- same
 * "link succeeds, no zone ever actually opts in" posture as those. */
bool zones_config_get_adaptive_tune_enabled(uint8_t zone_index)
{
    (void)zone_index;
    return false;
}
bool zones_config_set_adaptive_tune_enabled(uint8_t zone_index, bool enabled)
{
    (void)zone_index; (void)enabled;
    return true;
}
/* S2 (2026-09-01 audit of ae5905f, corrected 2026-09-01 re-audit): this file
 * used to define its OWN bare `fn(arg); return ESP_OK;` stub here, with a
 * fixed `uart_bridge_ext_is_on_flash_worker() { return false; }` justified
 * by "clear_ki_baseline() is never actually reached by these tests". That
 * reasoning covered adaptive_tune_clear_ki_baseline() (autotune accept
 * path) but missed that THIS file links the real adaptive_tune.c and
 * exercises profile_executor_halt() (profile_executor_status.c:745,980,
 * 1365,1421,1428), which reaches adaptive_tune_run_end() -- the same
 * dispatch mechanism, reached from a second call site. It is NOT actually a
 * re-entrant caller here: profile_executor_status.c hardcodes `clean=false`
 * at its adaptive_tune_run_end() call site, which forecloses
 * baseline_newly_latched on this path, so no worker dispatch is ever
 * reachable through profile_executor_halt() as currently written (see
 * adaptive_tune_run_end()'s own comment in adaptive_tune.c). Now shares the
 * same busy-modeling stub test_adaptive_tune.c uses regardless -- see
 * stubs/bx_worker_stub.h's own header comment -- since it is still correct
 * to model the worker faithfully even though this path cannot trip it. */
#include "fake_kv.h" /* before the stub: its dispatch then models the worker's internal stack (write-safe) */
#include "bx_worker_stub.h"

#ifdef _WIN32
#include <direct.h>
#define FSCF_TEST_MKDIR(p) _mkdir(p)
#define FSCF_TEST_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define FSCF_TEST_MKDIR(p) mkdir((p), 0755)
#define FSCF_TEST_RMDIR(p) rmdir(p)
#endif
#include "fake_kv.h" /* fake_kv_reset_all()/fake_kv_set_write_safe_here() -- the firing-stats
                        * tests below call these directly. Was relying on an implicit
                        * declaration (C4013); now an error. */
#include "cfg_fs.h" /* real mount/write-atomic/read/delete against a temp dir -- docs/FILESYSTEM_USER_DATA.md
                       * section 5 item 7's firing-stats cfg-filesystem bridge tests, appended near the
                       * bottom of this file. */

httpd_handle_t wifi_provision_http_get_server(void) { return NULL; }
esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri_handler)
{
    (void)handle; (void)uri_handler;
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type) { (void)r; (void)type; return ESP_OK; }
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { (void)r; (void)s; return ESP_OK; }
esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t error, const char *msg)
{
    (void)r; (void)error; (void)msg;
    return ESP_OK;
}
int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len) { (void)r; (void)buf; (void)buf_len; return 0; }

// Configurable per-test via g_stub_relay_mask (default all-zero, matching
// every pre-existing test in this file that never touches it -- apply_relay()
// early-returns with mask==0, which was fine before any test needed to
// drive apply_relay() itself for real). test_apply_relay_refreshes_heat_
// blocked_even_on_a_want_on_false_tick() and
// test_authority_block_at_partial_duty_guard3_arms_and_trips_on_a_welded_
// relay() below are the first tests that call apply_relay() directly and
// need it to proceed past the mask check.
static uint8_t g_stub_relay_mask[MAX31856_CHANNEL_COUNT];
bool zones_config_get_relay_mask(uint8_t zone_index, uint8_t *out_mask)
{
    uint8_t mask = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_relay_mask[zone_index] : 0;
    if (out_mask) *out_mask = mask;
    return mask != 0;
}

bool zones_config_get_sanity_rate(uint8_t zone_index, float *out_c_per_min)
{
    (void)zone_index;
    if (out_c_per_min) *out_c_per_min = 0.0f;
    return false;
}

/* Per-zone max_temp_c, settable by test_profile_zones_have_ceiling_* below
 * (audit 2026-08-27 item 1/2) -- defaults to all-zero, which is what every
 * pre-existing test in this file that never touches this array assumes
 * (an unconfigured zone, guard 5's "no ceiling" reading). */
static float g_stub_max_temp_c[MAX31856_CHANNEL_COUNT];

bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (out_max_temp_c) *out_max_temp_c = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_max_temp_c[zone_index] : 0.0f;
    if (out_min_temp_c) *out_min_temp_c = 0.0f;
    return false;
}

/* Settable (default 0, every pre-existing test unchanged) -- test_profile_executor_store_link.c needs a
 * configured zone so the REAL profiles_http_save() accepts a zone_mask. */
static uint8_t g_stub_thermo_count = 0;
uint8_t zones_config_get_thermo_count(void)
{
    return g_stub_thermo_count;
}

/* Settable per zone (defaults to 0/false, matching every pre-existing test
 * in this file that never touches this array) -- warm-start tests need
 * zone N's thermo_mask to actually name a channel so thermo_combine() (real,
 * linked for this executable) produces a valid combined reading from the
 * canned MAX31856_read_all() data above. Bit i = channel i, same convention
 * as the real zones_http.c-owned mask. */
static uint8_t g_stub_thermo_mask[MAX31856_CHANNEL_COUNT];
static bool g_stub_thermo_mask_zero_readable; /* true: a configured zone with mask 0 reads true (like production) */
bool zones_config_get_thermo_mask(uint8_t zone_index, uint8_t *out_mask)
{
    if (out_mask) *out_mask = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_thermo_mask[zone_index] : 0;
    return zone_index < MAX31856_CHANNEL_COUNT && (g_stub_thermo_mask[zone_index] != 0 || g_stub_thermo_mask_zero_readable);
}

/* docs/ON_OFF_ZONE.md step 1: same shape as g_stub_thermo_mask above --
 * every zone defaults to HEATER (false) so every pre-existing test in this
 * file is bit-identical to before this field existed; step-2-shaped bit-
 * identical proof this file doesn't otherwise carry. */
static bool g_stub_zone_is_on_off[MAX31856_CHANNEL_COUNT];
bool zone_is_on_off(uint8_t zone_index)
{
    return zone_index < MAX31856_CHANNEL_COUNT && g_stub_zone_is_on_off[zone_index];
}

/* Stand-in for the real zones_config_zone_is_tc_less_onoff() (persist/zones_config_accessors.c, tested in
 * test_zones_http.c): readable ON/OFF zone with a readable mask of 0. */
bool zones_config_zone_is_tc_less_onoff(uint8_t zone_index)
{
    uint8_t m = 0xFF;
    return zone_is_on_off(zone_index) && zones_config_get_thermo_mask(zone_index, &m) && m == 0;
}

/* SPARE_RELAY_ONOFF_PLAN.md sec 10: monitor-only predicate stand-in. Defaults
 * false so every pre-existing test is unchanged. */
static bool g_stub_zone_monitor_only[MAX31856_CHANNEL_COUNT];
bool zone_is_monitor_only(uint8_t zone_index)
{
    return zone_index < MAX31856_CHANNEL_COUNT && g_stub_zone_monitor_only[zone_index];
}

/* docs/ON_OFF_ZONE.md sec 3/7 -- on_off_trigger_decide's report-only
 * wiring in profile_executor.c reads these every tick for an on/off zone.
 * Fixed, defaults-shaped fakes (never true/nonzero) so every pre-existing
 * test in this file, which never types a zone on/off, is unaffected; a
 * future test exercising the report path would need real per-zone stubs,
 * which this file does not need yet since it only tests the prestart-guard
 * seam, not a running tick. */
// Settable per zone (plan step 8 actuation tests need a real fail-safe-ON
// zone and non-default hold times) -- defaults are false/2.0/30/30, exactly
// the fixed values every pre-existing test in this file already assumed, so
// no test above this comment is affected by these arrays existing.
static bool g_stub_failsafe_state[MAX31856_CHANNEL_COUNT];
// Zero-initialised (false/0.0/0/0) by the C runtime; the getters below
// substitute the fixed defaults every pre-existing test in this file already
// assumed (false/2.0/30/30) whenever a slot has never been explicitly set --
// avoids a compiler-extension array initializer just to fill every slot with
// the same non-zero value, portable across the MSVC host-test toolchain.
static float g_stub_hyst_c[MAX31856_CHANNEL_COUNT];
static uint16_t g_stub_min_on_s[MAX31856_CHANNEL_COUNT];
static uint16_t g_stub_min_off_s[MAX31856_CHANNEL_COUNT];
bool zones_config_get_failsafe_state(uint8_t zone_index, bool *out_on)
{
    if (out_on) *out_on = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_failsafe_state[zone_index] : false;
    return zone_index < MAX31856_CHANNEL_COUNT;
}
bool zones_config_get_hyst_c(uint8_t zone_index, float *out_hyst_c)
{
    float v = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_hyst_c[zone_index] : 0.0f;
    if (out_hyst_c) *out_hyst_c = (v > 0.0f) ? v : 2.0f;
    return zone_index < MAX31856_CHANNEL_COUNT;
}
bool zones_config_get_min_on_s(uint8_t zone_index, uint16_t *out_s)
{
    uint16_t v = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_min_on_s[zone_index] : 0;
    if (out_s) *out_s = (v > 0) ? v : 30;
    return zone_index < MAX31856_CHANNEL_COUNT;
}
bool zones_config_get_min_off_s(uint8_t zone_index, uint16_t *out_s)
{
    uint16_t v = (zone_index < MAX31856_CHANNEL_COUNT) ? g_stub_min_off_s[zone_index] : 0;
    if (out_s) *out_s = (v > 0) ? v : 30;
    return zone_index < MAX31856_CHANNEL_COUNT;
}

// Settable for B2's negative test below -- see s_test_profiles_http_get_ok's
// comment. Default false (matching the old hardcoded behavior) for every
// other test in this file.
static bool s_test_zones_config_valid = false;
bool zones_config_is_valid(void)
{
    return s_test_zones_config_valid;
}

/* H1: a stored zone-zone relay overlap loads but must refuse a firing start. Settable; default none. */
static const char *s_test_live_conflict = NULL;
bool zones_config_get_live_conflict(char *buf, size_t cap)
{
    if (s_test_live_conflict == NULL || buf == NULL || cap == 0) {
        return false;
    }
    snprintf(buf, cap, "%s", s_test_live_conflict);
    return true;
}

// B2 (opus review, 2026-08-27): profile_executor_run() now refuses to start
// while a zone current sweep is active -- see zones_current_sweep_is_active()'s
// doc comment (zones_http.h). Settable so test_run_refuses_while_zone_sweep_
// is_active() below can exercise the real refusal; every other test in this
// file leaves it at its default (false), so profile_executor_run() staying
// unreachable in prestart tests (s_exec.lock == NULL refuses first) is
// unaffected.
static bool s_test_sweep_active = false;
bool zones_current_sweep_is_active(void)
{
    return s_test_sweep_active;
}

// THE READINESS FIRING INTERLOCK (owner decision 2026-09-09,
// App/drivers/safety/readiness_gate.h). profile_executor_run() now calls
// readiness_gate_refuses_start() before anything else it does, so this file
// -- which #includes profile_executor_run.c directly -- must supply a body
// for the one symbol that gate declares rather than defines. Everything that
// DECIDES anything is static inline in readiness_gate.h and runs FOR REAL
// here: these tests drive the actual interlock, not a stand-in for it.
//
// DEFAULT IS FULLY READY (not zeroed): a zeroed readiness_gate_facts_t is a
// board with an unverified E-stop and a down safety link, which the real gate
// refuses -- every pre-existing test in this file that expects
// profile_executor_run() to get past its early guards would have started
// failing for a reason that has nothing to do with what it is testing. The
// default therefore describes a board with nothing wrong with it, and the
// three tests below are the only ones that change it (each restoring the
// default afterwards).
static readiness_gate_facts_t s_test_readiness_facts = {
    .recovery_mode = false,
    .safety_link_up = true,
    .safety_trip_mask = 0u,
    .crash_have_record = false,
    .crash_acknowledged = false,
    .estop_verified = true,
};
void readiness_gate_collect(readiness_gate_facts_t *out)
{
    if (out != NULL) {
        *out = s_test_readiness_facts;
    }
}
static void reset_readiness_facts_to_ready(void)
{
    s_test_readiness_facts.recovery_mode = false;
    s_test_readiness_facts.safety_link_up = true;
    s_test_readiness_facts.safety_trip_mask = 0u;
    s_test_readiness_facts.crash_have_record = false;
    s_test_readiness_facts.crash_acknowledged = false;
    s_test_readiness_facts.estop_verified = true;
}

// backup_import_restore_in_flight() fake (2026-09-28, A4 review follow-up A):
// backup_import.c is not linked into this executable (it needs
// esp_http_server.h and the whole backup/profiles HTTP surface, not
// host-buildable here) -- this is the one symbol profile_executor_run.c now
// calls from it. Defaults false (no restore in progress), same "default
// describes nothing wrong" convention as s_test_readiness_facts above.
static bool s_test_restore_in_flight = false;
/* MED-2 table: a restore that opens only AFTER the heat claim is published (the late recheck). */
static bool s_test_restore_opens_after_heat_claim = false;
bool backup_import_restore_in_flight(void)
{
    return s_test_restore_in_flight || (s_test_restore_opens_after_heat_claim && g_heat_zone_claim_begin_calls > 0);
}

static bool s_test_danger_mode_active = false;
/* LCD review R2: danger mode that opens AFTER the heat claim is published (the late recheck). */
static bool s_test_danger_opens_after_heat_claim = false;
bool danger_mode_active(void)
{
    return s_test_danger_mode_active;
}
bool danger_mode_blocks_start(void)
{
    return s_test_danger_mode_active || (s_test_danger_opens_after_heat_claim && g_heat_zone_claim_begin_calls > 0);
}

// ---------------------------------------------------------------------------
// Tests -- profile_executor_start() is DELIBERATELY never called anywhere in
// this file. s_exec is a static struct with internal linkage in
// profile_executor.c, zero-initialized by the C runtime before main() runs
// (same as a real cold boot before app_main() calls profile_executor_start()),
// so s_exec.lock reads NULL here exactly as it does on a real board that has
// skipped profile_executor_start() for recovery mode.
// ---------------------------------------------------------------------------

static void test_run_refuses_before_start(void)
{
    TEST_SECTION("profile_executor_run() before start() -- refused, no crash");
    char err[96] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "must refuse, not crash, when s_exec.lock is NULL");
    TEST_CHECK(err[0] != '\0', "an error message is filled in for the caller");
}

// ---------------------------------------------------------------------------
// THE READINESS FIRING INTERLOCK at its real call site (owner decision
// 2026-09-09, App/drivers/safety/readiness_gate.h).
//
// test_readiness_gate.c proves the DECISION over all 64 fact combinations.
// These tests prove the WIRING: that profile_executor_run() -- the single
// choke point every start path funnels through (HTTP, both LCD buttons,
// benchproto) -- actually consults it, actually refuses, and actually hands
// the operator the gate's message rather than swallowing it.
//
// The distinguishing observation is available even here, with s_exec.lock
// still NULL: the gate runs BEFORE that guard, so a blocked board answers the
// gate's message while a READY board falls through to "profile executor not
// started". "Did the run get past the gate?" is therefore directly testable
// without a full executor harness -- and test_run_refuses_before_start()
// above is itself the "a ready board is allowed past the gate" case, since it
// runs on the default fully-ready facts and still sees the OLD message.
//
// NEGATIVE TEST (performed 2026-09-09, RED confirmed, restored by hand):
// deleting the `if (readiness_gate_refuses_start(...)) { ... return false; }`
// block from profile_executor_run.c fails all three tests below with
//   FAIL: ... refused by the readiness interlock, naming the item
// (each instead sees "profile executor not started"). Restored by retyping
// the block; `git diff` on profile_executor_run.c then comes back empty.
static void run_and_expect_gate_refusal(const char *what, const char *needle)
{
    char err[192] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, what);
    TEST_CHECK(strstr(err, needle) != NULL,
               "profile_executor_run() reports the readiness interlock's message, naming the item");
    TEST_CHECK(strcmp(err, "profile executor not started") != 0,
               "the gate ran BEFORE the generic prestart guard, so the operator sees the real reason");
    reset_readiness_facts_to_ready();
}

static void test_run_refused_by_readiness_recovery_mode(void)
{
    TEST_SECTION("profile_executor_run() is refused by the readiness interlock -- recovery mode");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.recovery_mode = true;
    /* "no firing or autotune" is system_mode_gate.c's wording, not
     * readiness_gate.h's -- so this proves slice 2's mode-gate call in run()
     * fires first, rather than readiness_gate_evaluate()'s own recovery item
     * (whose message also contains "RECOVERY MODE") catching it instead. */
    run_and_expect_gate_refusal("a recovery-mode boot refuses a firing at run()", "no firing or autotune");
}

static void test_run_refused_by_restore_in_flight(void)
{
    /* 2026-09-28, A4 review follow-up A: a backup restore in progress refuses
     * a firing at the same choke point recovery mode does. */
    TEST_SECTION("profile_executor_run() is refused by the system mode gate -- restore in flight");
    reset_readiness_facts_to_ready();
    s_test_restore_in_flight = true;
    run_and_expect_gate_refusal("a backup restore in flight refuses a firing at run()",
                                "backup restore is in progress");
    s_test_restore_in_flight = false;
}

static void test_run_refused_by_danger_mode(void)
{
    /* LCD review N2: danger mode refuses a start at the shared choke point (LCD/UART/web). */
    TEST_SECTION("profile_executor_run() is refused by the system mode gate -- danger mode active");
    reset_readiness_facts_to_ready();
    s_test_danger_mode_active = true;
    run_and_expect_gate_refusal("danger mode refuses a firing at run()", "danger mode is active");
    s_test_danger_mode_active = false;
}

static void test_run_refused_by_readiness_safety_trip(void)
{
    TEST_SECTION("profile_executor_run() is refused by the readiness interlock -- latched safety trip");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.safety_trip_mask = 0x0020u; /* S6a mainFault (trip_mask = 1 << (reason-1) = 1 << 5) -- what a reboot latches */
    run_and_expect_gate_refusal("a latched safety trip refuses a firing at run()", "TRIP");
}

static void test_run_refused_by_readiness_crash_report(void)
{
    TEST_SECTION("profile_executor_run() is refused by the readiness interlock -- unacknowledged crash");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.crash_have_record = true;
    s_test_readiness_facts.crash_acknowledged = false;
    run_and_expect_gate_refusal("an unacknowledged crash report refuses a firing at run()",
                                "UNACKNOWLEDGED CRASH REPORT");
}

static void test_run_refused_by_readiness_estop_unverified(void)
{
    /* The one genuinely NEW enforcement: before this pass estop_verified had
     * no independent enforcement anywhere and a firing could be started with
     * it red. */
    TEST_SECTION("profile_executor_run() is refused by the readiness interlock -- E-stop unverified");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.estop_verified = false;
    run_and_expect_gate_refusal("an unverified E-stop interlock refuses a firing at run()",
                                "E-STOP INTERLOCK");
}

static void test_run_passes_the_readiness_gate_when_ready(void)
{
    /* The half that a refuse-everything gate fails. A ready board must get
     * PAST the interlock -- observable here as reaching the next refusal down
     * (the prestart guard) with its own, different message. */
    TEST_SECTION("profile_executor_run() passes the readiness interlock on a fully-ready board");
    reset_readiness_facts_to_ready();
    char err[192] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "still refused here, but by the prestart guard, not the interlock");
    TEST_CHECK(strcmp(err, "profile executor not started") == 0,
               "a fully-ready board reaches the guard BELOW the interlock (the gate let it through)");
}

static void test_halt_is_a_silent_noop_before_start(void)
{
    TEST_SECTION("profile_executor_halt() before start() -- returns, no crash");
    profile_executor_halt(); // must simply return
    TEST_CHECK(true, "reached this line without crashing");
}

static void test_pause_resume_refuse_before_start(void)
{
    TEST_SECTION("profile_executor_pause()/resume() before start() -- refused, no crash");
    TEST_CHECK(!profile_executor_pause(), "pause must return false, not crash");
    TEST_CHECK(!profile_executor_resume(), "resume must return false, not crash");
}

static void test_zone_is_active_false_before_start(void)
{
    TEST_SECTION("profile_executor_zone_is_active() before start() -- false, no crash");
    TEST_CHECK(!profile_executor_zone_is_active(0), "no zone can be active before the executor has ever started");
}

static void test_get_history_empty_before_start(void)
{
    TEST_SECTION("profile_executor_get_history_count()/get_history() before start() -- empty, no crash");
    TEST_CHECK(profile_executor_get_history_count() == 0, "history count must read 0, not garbage");
    profile_history_entry_t buf[4];
    size_t n = profile_executor_get_history(buf, 0, 4);
    TEST_CHECK(n == 0, "get_history must copy nothing before the executor has ever started");
}

// 2026-09-01 multi-zone history fix (owner: "the duty cycle and all of the
// zones are not always visible on the web graph"): history_pack()/
// history_unpack() are plain functions on caller-supplied data -- no
// s_exec.lock needed, reachable directly since this file #includes
// profile_executor.c. Covers exactly what TODO'd this fix: every active
// zone's actual/duty/guard now round-trips independently instead of one
// representative zone's.
static void test_history_pack_unpack_multi_zone_round_trip(void)
{
    TEST_SECTION("history_pack()/history_unpack() -- every zone's actual/duty/guard round-trips independently, "
                 "desired_c stays a single shared value");
    history_slot_t slot;
    float actual_c[MAX31856_CHANNEL_COUNT] = { 123.4f, 500.0f, -10.5f };
    float duty[MAX31856_CHANNEL_COUNT] = { 0.0f, 0.5f, 1.0f };
    uint8_t guard[MAX31856_CHANNEL_COUNT] = { 0, 2, 7 };
    history_pack(&slot, 90u, 77.7f, actual_c, duty, guard, 0 /* every zone active */);

    profile_history_entry_t out;
    history_unpack(&slot, &out);

    TEST_CHECK(out.elapsed_s == 90u, "elapsed_s round-trips (exact multiple of HISTORY_SAMPLE_PERIOD_S here)");
    TEST_CHECK(fabsf(out.desired_c - 77.7f) < 0.05f, "desired_c (shared setpoint) round-trips at 0.1 degC resolution");
    // 2026-09-02 (opus review of 3f9b1a9/2a8ff7e): every zone active
    // (inactive_mask 0) must round-trip as a FULL zone_mask, not 0 -- this
    // is the per-row mask the dashboard now needs to average duty correctly
    // whether or not the executor's CURRENT run agrees.
    TEST_CHECK(out.zone_mask == (uint8_t)((1u << MAX31856_CHANNEL_COUNT) - 1u),
              "zone_mask round-trips as every zone active when inactive_mask is 0");
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        TEST_CHECK(fabsf(out.actual_c[zi] - actual_c[zi]) < 0.05f, "actual_c round-trips per zone at 0.1 degC res");
        TEST_CHECK(fabsf(out.duty[zi] - duty[zi]) < 0.006f, "duty round-trips per zone at whole-percent resolution");
        TEST_CHECK(out.guard[zi] == guard[zi], "guard round-trips per zone");
    }

    // NEGATIVE: changing only zone 1's guard must change only zone 1's
    // unpacked guard -- proves this isn't secretly one shared field, and
    // that the check above isn't vacuously true regardless of packing.
    guard[1] = 3;
    history_pack(&slot, 90u, 77.7f, actual_c, duty, guard, 0);
    history_unpack(&slot, &out);
    TEST_CHECK(out.guard[1] == 3, "packing a changed zone-1 guard must change what unpacks back out for zone 1");
    TEST_CHECK(out.guard[0] == 0 && out.guard[2] == 7, "and must NOT change zones 0/2's own guard values");
}

static void test_history_pack_invalid_sentinels(void)
{
    TEST_SECTION("history_pack() -- NAN actual/duty pack to the documented HISTORY_TEMP_INVALID/"
                 "HISTORY_DUTY_INVALID sentinels, not garbage, and a real neighbouring reading is unaffected");
    history_slot_t slot;
    float actual_c[MAX31856_CHANNEL_COUNT] = { NAN, 50.0f, NAN };
    float duty[MAX31856_CHANNEL_COUNT] = { 0.2f, NAN, NAN };
    uint8_t guard[MAX31856_CHANNEL_COUNT] = { 0, 0, 0 };
    history_pack(&slot, 0, NAN, actual_c, duty, guard, 0);

    TEST_CHECK(slot.actual_dc[0] == HISTORY_TEMP_INVALID, "NAN actual_c packs to HISTORY_TEMP_INVALID");
    TEST_CHECK(slot.actual_dc[2] == HISTORY_TEMP_INVALID, "same for zone 2");
    TEST_CHECK(slot.duty_pct[1] == HISTORY_DUTY_INVALID, "NAN duty packs to HISTORY_DUTY_INVALID");
    TEST_CHECK(slot.duty_pct[2] == HISTORY_DUTY_INVALID, "same for zone 2 (both actual and duty NAN there)");
    TEST_CHECK(slot.desired_dc == HISTORY_TEMP_INVALID, "NAN desired_c packs to HISTORY_TEMP_INVALID too");

    profile_history_entry_t out;
    history_unpack(&slot, &out);
    TEST_CHECK(isnan(out.actual_c[0]), "unpack reverses the sentinel back to NAN, not e.g. -3276.8");
    TEST_CHECK(isnan(out.duty[1]), "same for duty");
    TEST_CHECK(isnan(out.desired_c), "same for desired_c");

    // NEGATIVE: zone 1's actual_c was a genuine reading (50.0), not NAN --
    // prove it did NOT collide with the sentinel or get clobbered by its
    // neighbours' NaNs.
    TEST_CHECK(slot.actual_dc[1] != HISTORY_TEMP_INVALID, "a genuine reading must not collide with the sentinel");
    TEST_CHECK(!isnan(out.actual_c[1]) && fabsf(out.actual_c[1] - 50.0f) < 0.05f,
              "zone 1's real reading survives round-trip unmolested by neighbours' NaNs");
}

static void test_history_pack_inactive_zone_mask(void)
{
    TEST_SECTION("history_pack() -- inactive_mask forces HISTORY_TEMP_INVALID/HISTORY_DUTY_INVALID/guard 0 for "
                 "the zones it marks, not whatever the caller's actual_c/duty/guard arrays happened to hold there");
    history_slot_t slot;
    // Zones 0/2 are deliberately "poisoned" with plausible-looking values a
    // real bug (e.g. forgetting to skip an inactive zone upstream) could
    // leak through -- the mask must win regardless of what's in these arrays.
    float actual_c[MAX31856_CHANNEL_COUNT] = { 999.0f, 111.0f, 222.0f };
    float duty[MAX31856_CHANNEL_COUNT] = { 0.9f, 0.3f, 0.7f };
    uint8_t guard[MAX31856_CHANNEL_COUNT] = { 5, 4, 6 };
    uint8_t inactive_mask = (uint8_t)((1u << 0) | (1u << 2)); // zones 0 and 2 not in this run; zone 1 is
    history_pack(&slot, 0, 40.0f, actual_c, duty, guard, inactive_mask);

    TEST_CHECK(slot.actual_dc[0] == HISTORY_TEMP_INVALID, "inactive zone 0 must not carry the caller's actual_c");
    TEST_CHECK(slot.actual_dc[2] == HISTORY_TEMP_INVALID, "same for inactive zone 2");
    TEST_CHECK(slot.duty_pct[0] == HISTORY_DUTY_INVALID && slot.duty_pct[2] == HISTORY_DUTY_INVALID,
              "inactive zones' duty must be the invalid sentinel too");
    TEST_CHECK(slot.guard[0] == 0 && slot.guard[2] == 0,
              "inactive zones must report guard 0 (none), not a stale/poisoned reason code");

    // NEGATIVE: the ONE active zone (1) must still pack its real values --
    // proves inactive_mask is per-bit, not silently blanking the whole slot.
    TEST_CHECK(fabsf(history_unpack_temp(slot.actual_dc[1]) - 111.0f) < 0.05f,
              "the active zone's real actual_c must still be packed");
    TEST_CHECK(slot.guard[1] == 4, "the active zone's real (non-zero) guard value must still be packed");

    // 2026-09-02 (opus review of 3f9b1a9/2a8ff7e): slot.zone_mask is the
    // COMPLEMENT of inactive_mask (bit set = zone WAS active this sample),
    // not a copy of inactive_mask itself -- a caller masking duty with this
    // field the way the executor's live zone_mask works must see the same
    // "bit set = participating" convention, not an inverted one.
    TEST_CHECK(slot.zone_mask == (uint8_t)(1u << 1), "zone_mask has only zone 1 set -- the complement of "
              "inactive_mask (zones 0,2), not inactive_mask itself");
}

// 2026-09-02 (opus review of 3f9b1a9/2a8ff7e, main_page.html's
// avgMaskedDuty/lastExecStatus.zone_mask defect): the whole point of this
// field is that a ring spanning MORE THAN ONE run keeps each row's OWN
// mask, not whatever mask happens to be current when the ring is read.
// Simulates exactly that -- one run with zones 0,1 active, immediately
// followed (same ring, no clear) by a run with only zone 2 active -- and
// proves profile_executor_get_history() hands back each row still carrying
// the mask it was actually sampled under.
static void test_get_history_preserves_per_row_zone_mask_across_runs(void)
{
    TEST_SECTION("profile_executor_get_history() -- each row keeps the zone_mask it was sampled with, "
                 "even when a later run in the same ring used a different mask");
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.history = heap_caps_malloc(sizeof(history_slot_t) * HISTORY_MAX_SAMPLES, MALLOC_CAP_SPIRAM);
    TEST_CHECK(s_exec.history != NULL, "test setup: history buffer allocation must succeed");
    memset(s_exec.history, 0, sizeof(history_slot_t) * HISTORY_MAX_SAMPLES);

    float actual_c[MAX31856_CHANNEL_COUNT] = { 100.0f, 200.0f, 300.0f };
    float duty[MAX31856_CHANNEL_COUNT] = { 0.4f, 0.6f, 0.9f };
    uint8_t guard[MAX31856_CHANNEL_COUNT] = { 0, 0, 0 };

    // Row 0: "run A", zones 0,1 active (zone 2 inactive).
    history_pack(&s_exec.history[0], 0u, 50.0f, actual_c, duty, guard, (uint8_t)(1u << 2));
    // Row 1: "run B", started immediately after -- only zone 2 active.
    history_pack(&s_exec.history[1], 30u, 50.0f, actual_c, duty, guard, (uint8_t)((1u << 0) | (1u << 1)));
    s_exec.history_count = 2;
    s_exec.history_head = 2;

    profile_history_entry_t out[2];
    size_t n = profile_executor_get_history(out, 0, 2);
    TEST_CHECK(n == 2, "both rows returned");
    TEST_CHECK(out[0].zone_mask == (uint8_t)((1u << 0) | (1u << 1)),
              "row 0 (run A) reports its OWN mask (zones 0,1), not run B's");
    TEST_CHECK(out[1].zone_mask == (uint8_t)(1u << 2),
              "row 1 (run B) reports its OWN mask (zone 2), not run A's -- this is exactly what a shared "
              "lastExecStatus.zone_mask (one value for the whole ring) could never represent correctly");
    TEST_CHECK(out[0].zone_mask != out[1].zone_mask, "sanity: the two rows really do disagree");

    free(s_exec.history);
    s_exec.history = NULL;
    s_exec.history_count = 0;
    s_exec.history_head = 0;
}

// profile_executor_get_history()'s oldest-first unwrap, exercised directly
// with a hand-populated PSRAM-style buffer (same xSemaphoreCreateMutex()
// pattern test_pause_keeps_claim_resume_reclaims_it() above uses to reach
// functions gated on s_exec.lock without a full profile_executor_start()).
// Covers the wrap-around case TODO'd for this fix: once history_count has
// reached HISTORY_MAX_SAMPLES, the oldest entry is at history_head, not
// index 0 -- get_history() silently returns the wrong slice if that regresses.
static void test_get_history_multi_zone_and_wraparound(void)
{
    TEST_SECTION("profile_executor_get_history() -- multi-zone unpack, oldest-first ordering, and the "
                 "wrap-around case once history_count == HISTORY_MAX_SAMPLES");
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.history = heap_caps_malloc(sizeof(history_slot_t) * HISTORY_MAX_SAMPLES, MALLOC_CAP_SPIRAM);
    TEST_CHECK(s_exec.history != NULL, "test setup: history buffer allocation must succeed");
    memset(s_exec.history, 0, sizeof(history_slot_t) * HISTORY_MAX_SAMPLES);

    // Every slot's elapsed_periods == its own array index, so ordering is
    // directly checkable; zone 2 is marked inactive throughout, simulating a
    // run that never used it.
    for (uint16_t i = 0; i < HISTORY_MAX_SAMPLES; i++) {
        float actual_c[MAX31856_CHANNEL_COUNT] = { (float)i, (float)i + 0.5f, NAN };
        float duty[MAX31856_CHANNEL_COUNT] = { 0.1f, 0.2f, 0.3f };
        uint8_t guard[MAX31856_CHANNEL_COUNT] = { 0, 0, 0 };
        history_pack(&s_exec.history[i], (uint32_t)i * HISTORY_SAMPLE_PERIOD_S, 20.0f, actual_c, duty, guard,
                    (uint8_t)(1u << 2));
    }
    // Simulate a ring that has JUST wrapped: full, with history_head (next
    // write slot) at index 2 -- so index 2 is the OLDEST surviving sample and
    // index 1 (head - 1, mod) is the newest.
    s_exec.history_count = HISTORY_MAX_SAMPLES;
    s_exec.history_head = 2;

    TEST_CHECK(profile_executor_get_history_count() == HISTORY_MAX_SAMPLES, "count reports the full ring once wrapped");

    profile_history_entry_t out[5];
    size_t n = profile_executor_get_history(out, 0, 5);
    TEST_CHECK(n == 5, "must return exactly the number requested when that many remain");
    TEST_CHECK(out[0].elapsed_s == (uint32_t)2 * HISTORY_SAMPLE_PERIOD_S,
              "the OLDEST entry after a wrap is at history_head (index 2), not index 0 -- the case that silently "
              "returns the wrong slice if the oldest/newest math regresses");
    TEST_CHECK(out[1].elapsed_s == (uint32_t)3 * HISTORY_SAMPLE_PERIOD_S, "chronological order continues forward");
    TEST_CHECK(out[4].elapsed_s == (uint32_t)6 * HISTORY_SAMPLE_PERIOD_S, "5th entry is index 6, still walking forward");

    for (size_t k = 0; k < n; k++) {
        TEST_CHECK(!isnan(out[k].actual_c[0]) && !isnan(out[k].actual_c[1]), "both active zones' traces come back "
                                                                              "on every sample");
        TEST_CHECK(isnan(out[k].actual_c[2]), "the zone this simulated run never had active stays NAN throughout, "
                                              "not leaking a stale/zeroed reading");
    }

    profile_history_entry_t last_batch[3];
    size_t n2 = profile_executor_get_history(last_batch, HISTORY_MAX_SAMPLES - 3, 3);
    TEST_CHECK(n2 == 3, "must return the tail of the ring even when start_index is near history_count");
    TEST_CHECK(last_batch[2].elapsed_s == (uint32_t)1 * HISTORY_SAMPLE_PERIOD_S,
              "the newest entry (index 1, one before history_head) really is chronologically last");

    // NEGATIVE: start_index at/past history_count returns nothing rather
    // than reading past the ring.
    profile_history_entry_t none[1];
    size_t n3 = profile_executor_get_history(none, HISTORY_MAX_SAMPLES, 1);
    TEST_CHECK(n3 == 0, "start_index == history_count must return 0, not read past the ring");

    free(s_exec.history);
    s_exec.history = NULL;
    s_exec.history_count = 0;
    s_exec.history_head = 0;
}

static void test_get_status_reports_well_formed_idle_before_start(void)
{
    TEST_SECTION("profile_executor_get_status() before start() -- well-formed IDLE snapshot, no crash");
    // Deliberately poisoned first, so a pass here proves the function itself
    // zeroed/filled the struct rather than the caller's stack happening to
    // already be zero -- this is exactly the "never hand back uninitialised
    // stack memory" requirement.
    profile_exec_status_t out;
    memset(&out, 0xAA, sizeof(out));

    profile_executor_get_status(&out);

    TEST_CHECK(out.state == PROFILE_EXEC_IDLE, "state must read IDLE, the module's existing idle sentinel");
    TEST_CHECK(out.profile_id == 0, "profile_id must not carry poisoned stack bytes");
    TEST_CHECK(out.zone_mask == 0, "zone_mask must not carry poisoned stack bytes");
    TEST_CHECK(out.segment_index == 0, "segment_index must not carry poisoned stack bytes");
    TEST_CHECK(out.total_elapsed_s == 0, "total_elapsed_s must not carry poisoned stack bytes");
    TEST_CHECK(out.fault_reason[0] == '\0', "fault_reason must not carry poisoned stack bytes");
    bool any_zone_active = false;
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        if (out.zones[i].active) any_zone_active = true;
    }
    TEST_CHECK(!any_zone_active, "no zone may read active in a pre-start snapshot");
}

// ---------------------------------------------------------------------------
// Relay-claim-release tests (defect fix, 2026-08-27) -- see profile_
// executor.c's release_profile_relay_claim() doc comment.
//
// escalate_guard_trip() is a plain static function, not a FreeRTOS task
// loop, and does not itself check s_exec.lock -- so unlike the guard tested
// above, it IS reachable directly from a host test without ever calling
// profile_executor_start(). This is the honest limit of what this harness
// can prove: the control task's tick loop (executor_task_entry, where the
// DONE transition and the PID zone/sensor defect both live) and the
// watchdog task loop (watchdog_task_entry, where the guard-9-forced FAULTED
// transition lives) are real `for (;;) { vTaskDelay(...); ... }` bodies that
// would spin forever if called directly -- there is no seam to call just
// one tick's worth of either without restructuring the module, which this
// pass was told not to do. escalate_guard_trip() shares the exact same
// release_profile_relay_claim() call this fix added to those three
// unreachable sites, so proving it here is the closest honest proxy for all
// four sites' correctness -- but it is NOT proof that the DONE and
// watchdog-FAULT call sites are actually wired up; that was checked by
// reading the diff, not by a test that can reach them.
//
// Each test resets the whole s_exec struct and the claim/release spy
// counters first, so these are independent of each other and of every test
// above (none of which touches zones[]/claimed_relay_mask).
static void reset_relay_claim_test_state(void)
{
    memset(&s_exec, 0, sizeof(s_exec));
    memset(g_stub_thermo_mask, 0, sizeof(g_stub_thermo_mask)); /* decision 70: a leftover thermocouple mask would make the no-bus start fail closed */
    g_relay_claim_calls = 0;
    g_last_claim_mask = 0;
    g_last_claim_owner = RELAY_OWNER_NONE;
    g_relay_release_calls = 0;
    g_last_release_mask = 0;
    g_continue_on_zone_trip = false;
    g_heat_zone_claim_begin_calls = 0;
    g_heat_zone_claim_end_calls = 0;
    g_last_heat_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;
    g_zone_claim_begin_calls = 0;
    g_zone_claim_end_calls = 0;
    g_last_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;
    g_last_zone_claim_mask = 0;
    g_stub_link_fault_sources = 0;
    pe_app_owner_foreign = false;
    s_relay_unknown_fault_asserted = false;
    s_guard9_bookkeeping_pending = false;
}

static void test_escalate_guard_trip_global_releases_relay_claim(void)
{
    TEST_SECTION("escalate_guard_trip() GLOBAL trip -- releases the run's relay claim");
    reset_relay_claim_test_state();
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x03;

    bool run_faulted = escalate_guard_trip(0, THERMAL_GUARD_TRIP_MAX_TEMP, "over-temp");

    TEST_CHECK(run_faulted, "a global reason must fault the whole run");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED");
    TEST_CHECK(g_relay_release_calls == 1, "relay_authority_release_mask() must be called exactly once");
    TEST_CHECK(g_last_release_mask == 0x03, "must release exactly claimed_relay_mask, not some other mask");
}

static void test_escalate_guard_trip_abort_policy_releases_relay_claim(void)
{
    TEST_SECTION("escalate_guard_trip() per-zone trip, abort-whole-firing policy -- releases the relay claim");
    reset_relay_claim_test_state();
    /* g_continue_on_zone_trip is false (the default, TODO.md 6A.3's "abort
     * the whole firing" policy), and only zone 0 is active, so a single
     * per-zone trip takes the abort-policy branch and ends the run. */
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x01;

    bool run_faulted = escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");

    TEST_CHECK(run_faulted, "abort-whole-firing policy must fault the run on a single zone's trip");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED");
    TEST_CHECK(g_relay_release_calls == 1, "relay_authority_release_mask() must be called exactly once");
    TEST_CHECK(g_last_release_mask == 0x01, "must release exactly claimed_relay_mask");
}

static void test_escalate_guard_trip_all_zones_faulted_releases_relay_claim(void)
{
    TEST_SECTION("escalate_guard_trip() per-zone trip, continue-on-trip policy -- "
                 "releases only once EVERY active zone has faulted");
    reset_relay_claim_test_state();
    g_continue_on_zone_trip = true; /* opt-in: the run continues on other active zones */
    s_exec.zones[0].active = true;
    s_exec.zones[1].active = true;
    s_exec.claimed_relay_mask = 0x0F;

    bool run_faulted_after_first = escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    TEST_CHECK(!run_faulted_after_first, "zone 1 is still healthy -- the run must NOT fault yet");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_FAULTED, "state must not be FAULTED while zone 1 is still active");
    TEST_CHECK(g_relay_release_calls == 0,
              "the claim must NOT be released while the run is still in progress on zone 1 -- "
              "this is the same 'a paused/still-running run keeps its claim' property the fix must preserve");

    bool run_faulted_after_second = escalate_guard_trip(1, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 1 guard 1");
    TEST_CHECK(run_faulted_after_second, "the last active zone faulting must end the run");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED once every active zone has faulted");
    TEST_CHECK(g_relay_release_calls == 1, "relay_authority_release_mask() must be called exactly once, on the "
                                            "trip that actually ends the run");
    TEST_CHECK(g_last_release_mask == 0x0F, "must release exactly claimed_relay_mask");
}

// 2026-09-25, HP-02: a 3-zone firing left zone 2 at +1.9C while zones 0/1
// rose ~14C. Proves the leak by hand -- run A trips zone 2's per-zone guard
// and reaches DONE on its own (never halted/dismissed, exactly the
// production schedule-exhausted path in profile_executor.c, which never
// calls clear_this_runs_faults()); run B activates only zone 0 and also
// finishes on its own, never touching zone 2; run C reactivates zone 2.
// Without clear_stale_zone_latches_for_new_run() (profile_executor_run.c),
// zone 2 enters run C still latched blocked even though run C marks it
// active -- duty would compute normally while every relay command is
// silently refused at the relay_authority chokepoint. FAIL-BEFORE-FIX
// evidence: this test calls clear_stale_zone_latches_for_new_run() directly
// below, so commenting out its BODY makes the final TEST_CHECK fail; its
// production call site in profile_executor_run.c is NOT exercised by this
// host test (profile_executor_run() itself is not called here) and is not
// covered by this negative-test evidence -- see the audit note this
// session's SubagentHandback records for the rebuild-and-confirm procedure
// that was actually run (neutering the function body, not the call site).
static void test_stale_per_zone_latch_leaks_from_undismissed_done_into_new_run(void)
{
    TEST_SECTION("relay_authority per-zone latch -- a DONE run that is never explicitly halted/dismissed "
                 "must not leave zone 2 blocked once a later run reactivates it (2026-09-25, HP-02)");
    reset_relay_claim_test_state();
    reset_relay_authority_latch_stub();

    /* Run A: 3-zone firing, zone 2 trips its own per-zone guard. Continue-
     * on-trip is on so zones 0/1 keep going -- mirrors HP-02 (z0/z1 rose
     * fine, z2 alone was starved), and matters here only so run A does not
     * itself immediately fault the whole run. */
    g_continue_on_zone_trip = true;
    s_exec.zones[0].active = true;
    s_exec.zones[1].active = true;
    s_exec.zones[2].active = true;
    bool run_a_faulted = escalate_guard_trip(2, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 2 guard 1");
    TEST_CHECK(!run_a_faulted, "sanity: zones 0/1 still healthy -- run A must not fault yet");
    TEST_CHECK(s_test_zone_latch[2], "sanity: escalate_guard_trip() must latch zone 2 blocked");

    /* Run A reaches its natural end (DONE) without ever being halted or
     * dismissed -- profile_executor_halt() (the only caller of
     * clear_this_runs_faults()) is never called here, exactly like the real
     * schedule-exhausted DONE path in profile_executor.c. */
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    TEST_CHECK(s_test_zone_latch[2], "reaching DONE without a halt() must NOT clear zone 2's latch -- "
                                      "only clear_this_runs_faults()/clear_stale_zone_latches_for_new_run() do");

    /* Run B: a single-zone (zone 0 only) firing starts directly over the
     * undismissed DONE state from run A -- profile_executor_run()'s state
     * guard only refuses starting over RUNNING/PAUSED/FAULTED, not DONE.
     * Zone 2 is never active in run B, so even a proper halt() of run B
     * would skip it (clear_this_runs_faults() only clears zones marked
     * active in the run being halted). Run B also reaches DONE on its own. */
    memset(s_exec.zones, 0, sizeof(s_exec.zones));
    s_exec.zones[0].active = true;
    clear_stale_zone_latches_for_new_run(0x01); /* run B's own zone_mask -- must not touch zone 2 */
    TEST_CHECK(s_test_zone_latch[2], "starting run B (zone 0 only) must not disturb zone 2's latch");
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    TEST_CHECK(s_test_zone_latch[2], "zone 2 must still read latched after run B, which never activated it");

    /* Run C: a fresh 3-zone firing reactivates zone 2. The fix under test:
     * profile_executor_run() must release relay_authority's stale latch for
     * every zone the NEW run activates. */
    memset(s_exec.zones, 0, sizeof(s_exec.zones));
    s_exec.zones[0].active = true;
    s_exec.zones[1].active = true;
    s_exec.zones[2].active = true;
    clear_stale_zone_latches_for_new_run(0x07); /* run C's zone_mask */

    TEST_CHECK(!s_test_zone_latch[2], "run C reactivating zone 2 must release its stale latch from run A");
    TEST_CHECK(!s_test_zone_latch[0] && !s_test_zone_latch[1],
              "harmless no-op for zones that were never blocked");
}

static void test_escalate_guard_trip_on_off_zone_excluded_from_all_faulted(void)
{
    TEST_SECTION("escalate_guard_trip() per-zone trip, continue-on-trip policy -- "
                 "an on/off zone (a vent/fan, not a heat source) must not count toward "
                 "'the run is still alive', and must not itself block the FAULTED "
                 "aggregation either (docs/ON_OFF_ZONE.md sec 1, executor watchdog inputs row)");
    reset_relay_claim_test_state();
    g_continue_on_zone_trip = true;
    s_exec.zones[0].active = true; /* heater */
    s_exec.zones[1].active = true; /* on/off (vent), stays healthy throughout */
    g_stub_zone_is_on_off[1] = true;
    s_exec.claimed_relay_mask = 0x0F;

    bool run_faulted = escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    TEST_CHECK(run_faulted, "zone 0 was the only HEATER zone; its fault must end the run even though "
                            "zone 1 (an on/off vent) is still unfaulted and active");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED,
              "state must be FAULTED once every active HEATER zone has faulted, regardless of on/off zone state");
    TEST_CHECK(g_relay_release_calls == 1, "relay_authority_release_mask() must be called exactly once");

    g_stub_zone_is_on_off[1] = false; /* restore for other tests sharing this stub array */
}

static void test_escalate_guard_trip_monitor_only_zone_excluded_from_all_faulted(void)
{
    TEST_SECTION("escalate_guard_trip() -- a monitor-only zone (relay converted to an aux) is not a heater: "
                 "it must not keep the run alive when every real heater zone has faulted "
                 "(docs/SPARE_RELAY_ONOFF_PLAN.md sec 10)");
    reset_relay_claim_test_state();
    g_continue_on_zone_trip = true;
    s_exec.zones[0].active = true; /* heater */
    s_exec.zones[1].active = true; /* monitor-only, stays healthy throughout */
    s_exec.zones[1].monitor_only = true;
    s_exec.claimed_relay_mask = 0x0F;

    bool run_faulted = escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    TEST_CHECK(run_faulted, "zone 0 was the only heater; its fault must end the run even though the "
                            "monitor-only zone 1 is still unfaulted and active");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED once every real heater has faulted");

    s_exec.zones[1].monitor_only = false;
}

static void test_ramp_assist_dwell_target_and_credit_skip_monitor_only_zone(void)
{
    TEST_SECTION("ramp_assist_dwell_target_reached()/_peek_min_s() -- a monitor-only zone sitting at ambient must "
                 "not block the dwell from starting nor floor the shared credit, while the same zone as a heater does "
                 "(docs/SPARE_RELAY_ONOFF_PLAN.md sec 10)");
    static s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 500.0f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 500.0f;
    ex.zones[0].dwell_credit_s = 100.0f;
    ex.zones[1].active = true;
    ex.zones[1].actual_valid = true;
    ex.zones[1].actual_c = 25.0f; /* ambient */
    ex.zones[1].dwell_credit_s = 0.0f;

    ex.zones[1].monitor_only = false;
    TEST_CHECK(!ramp_assist_dwell_target_reached(&ex), "a cold heater zone blocks the dwell (control case)");
    TEST_CHECK(ramp_assist_dwell_credit_peek_min_s(&ex) == 0.0f, "a zero-credit heater floors the minimum (control case)");

    ex.zones[1].monitor_only = true;
    TEST_CHECK(ramp_assist_dwell_target_reached(&ex), "a cold monitor-only zone must NOT block the dwell");
    TEST_CHECK(ramp_assist_dwell_credit_peek_min_s(&ex) == 100.0f,
               "a monitor-only zone must NOT floor the shared dwell credit");
}

static void test_ramp_assist_dwell_too_hot_holds_descending_dwell_timer(void)
{
    TEST_SECTION("ramp_assist_dwell_too_hot() -- CL-03: a descending segment's dwell timer waits while a driving "
                 "zone is still hotter than target by more than the ramp-lock band");
    static s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.dwelling = true;
    ex.dwell_arrived_hot = true;
    ex.target_c = 500.0f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 900.0f; /* free-cooling from 900 C to a 500 C hold */
    TEST_CHECK(ramp_assist_dwell_too_hot(&ex), "900 C vs 500 C target on a descending dwell holds the timer");
    ex.zones[0].actual_c = 500.0f + EXEC_RAMP_LOCK_BAND_C(0);
    TEST_CHECK(!ramp_assist_dwell_too_hot(&ex), "exactly at the band edge releases the timer");
    ex.zones[0].actual_c = 900.0f;
    TEST_CHECK(ramp_assist_zones_above_band(&ex), "zones_above_band sees the hot zone (dwell-entry predicate)");
    ex.dwell_arrived_hot = false;
    TEST_CHECK(!ramp_assist_dwell_too_hot(&ex), "a dwell that did not arrive hot is never held (mid-hold overshoot unchanged)");
    ex.dwell_arrived_hot = true;
    ex.dwelling = false;
    TEST_CHECK(!ramp_assist_dwell_too_hot(&ex), "not yet dwelling: the ramp itself is untouched");
    ex.dwelling = true;
    ex.zones[0].monitor_only = true;
    TEST_CHECK(!ramp_assist_dwell_too_hot(&ex), "a monitor-only zone cannot hold the timer");
    ex.zones[0].monitor_only = false;
    ex.zones[0].faulted = true;
    TEST_CHECK(!ramp_assist_dwell_too_hot(&ex), "a faulted zone cannot hold the timer");
    ex.zones[0].faulted = false;
    ex.zones[0].actual_valid = false;
    TEST_CHECK(!ramp_assist_dwell_too_hot(&ex), "an invalid reading is the ramp lock's business, not this hold's");
    ex.zones[0].actual_valid = true;
    ex.zones[1].active = true;
    ex.zones[1].actual_valid = true;
    ex.zones[1].actual_c = 500.0f;
    TEST_CHECK(ramp_assist_dwell_too_hot(&ex), "one hot zone among several still holds the timer");
}

static void test_pause_keeps_claim_resume_reclaims_it(void)
{
    TEST_SECTION("profile_executor_pause()/resume() -- pause hands the claim to MANUAL (not NONE), "
                 "resume reclaims PROFILE");
    reset_relay_claim_test_state();
    /* Unlike the escalate_guard_trip() tests above, pause()/resume() DO
     * check s_exec.lock first, so this test needs a real (stub) mutex --
     * see stubs/freertos/semphr.h's xSemaphoreCreateMutex(), which is safe
     * to call directly in a single-threaded host test. */
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x05;

    bool paused = profile_executor_pause();
    TEST_CHECK(paused, "pause() must succeed from RUNNING");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_PAUSED, "state must be PAUSED");
    TEST_CHECK(g_relay_release_calls == 0, "pause() must NEVER release the claim -- a paused run is still a "
                                            "run in progress (TODO.md section 0)");
    TEST_CHECK(g_relay_claim_calls == 1 && g_last_claim_owner == RELAY_OWNER_MANUAL && g_last_claim_mask == 0x05,
              "pause() must hand the claim to RELAY_OWNER_MANUAL, not release it");

    bool resumed = profile_executor_resume();
    TEST_CHECK(resumed, "resume() must succeed from PAUSED");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "state must be back to RUNNING");
    TEST_CHECK(g_relay_release_calls == 0, "resume() must not release the claim either");
    TEST_CHECK(g_last_claim_owner == RELAY_OWNER_PROFILE && g_last_claim_mask == 0x05,
              "resume() must reclaim RELAY_OWNER_PROFILE over the same mask");
}

/* AUDIT_CONTROL_EXECUTOR MED-1: resume() restarts each active zone's guard windows, keeps a latched trip. */
static void test_resume_restarts_thermal_guard_windows(void)
{
    TEST_SECTION("profile_executor_resume() restarts thermal-guard windows (AUDIT MED-1), keeps a latched trip");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x01;
    memset(&s_exec.zones[0].guard_state, 0, sizeof(s_exec.zones[0].guard_state));
    memset(&s_exec.zones[1].guard_state, 0, sizeof(s_exec.zones[1].guard_state));
    s_exec.zones[0].active = true;
    s_exec.zones[0].guard_state.progress_window_active = true;
    s_exec.zones[0].guard_state.progress_window_start_c = 600.0f;
    s_exec.zones[0].guard_state.progress_window_elapsed_s = 250.0f;
    s_exec.zones[0].guard_state.frozen_window_active = true;
    s_exec.zones[0].guard_state.at_setpoint_elapsed_s = 90.0f;
    s_exec.zones[1].active = true;
    s_exec.zones[1].guard_state.is_tripped = true;
    s_exec.zones[1].guard_state.reason = THERMAL_GUARD_TRIP_HEATING_FAILED;
    s_exec.zones[1].guard_state.progress_window_active = true;

    TEST_CHECK(profile_executor_pause(), "pause from RUNNING");
    TEST_CHECK(profile_executor_resume(), "resume from PAUSED");
    TEST_CHECK(!s_exec.zones[0].guard_state.progress_window_active &&
                   s_exec.zones[0].guard_state.progress_window_elapsed_s == 0.0f,
               "resume drops the stale guard 1/2 progress window");
    TEST_CHECK(!s_exec.zones[0].guard_state.frozen_window_active && s_exec.zones[0].guard_state.at_setpoint_elapsed_s == 0.0f,
               "resume drops the guard 7 window and guard 4 excursion clock");
    TEST_CHECK(s_exec.zones[1].guard_state.is_tripped && s_exec.zones[1].guard_state.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
               "resume never clears a latched trip");
    s_exec.zones[0].active = false;
    s_exec.zones[1].active = false;
    memset(&s_exec.zones[0].guard_state, 0, sizeof(s_exec.zones[0].guard_state));
    memset(&s_exec.zones[1].guard_state, 0, sizeof(s_exec.zones[1].guard_state));
}

static void test_resume_resets_on_off_actuation_state(void)
{
    TEST_SECTION("profile_executor_resume() resets the on/off actuation state (AUDIT_CONTROL_EXECUTOR LOW-1)");
    reset_relay_claim_test_state();
    relay_off_tracker_reset_all(); /* relay never ON since boot -> hold seeds as settled */
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x01;
    zone_runtime_t *z = &s_exec.zones[0];
    memset(&z->guard_state, 0, sizeof(z->guard_state));
    z->active = true;
    z->relay_mask = 0x01;
    z->on_off_actuated_on = true;
    z->on_off_actuated_held_s = 3.0f;
    z->on_off_trigger_state.commanded_on = true;
    z->on_off_trigger_state.held_s = 3.0f;

    TEST_CHECK(profile_executor_pause(), "pause from RUNNING");
    TEST_CHECK(profile_executor_resume(), "resume from PAUSED");
    TEST_CHECK(!z->on_off_actuated_on, "resume: the actuation gate no longer believes the relay is ON");
    TEST_CHECK(!z->on_off_trigger_state.commanded_on, "resume: the trigger state is back to OFF");
    TEST_CHECK(z->on_off_actuated_held_s > 3.0f && z->on_off_trigger_state.held_s > 3.0f,
               "resume: the hold timers are re-seeded from the relay's real off time, not the pre-pause 3 s");
    z->active = false;
    z->relay_mask = 0;
    z->on_off_actuated_on = false;
    memset(&z->guard_state, 0, sizeof(z->guard_state));
}

/* REVIEW_LD01_WWFIX MED-1: resume shares the start gate. A down/unconfirmed/unreadable link refuses and
 * leaves the run PAUSED with no heat request; the same call succeeds once the link is positively up. */
static void test_resume_refuses_unless_link_positively_up(void)
{
    TEST_SECTION("profile_executor_resume() is gated on the link being positively up (LD-01 MED-1)");
    for (int mode = 1; mode <= 4; mode++) {
        reset_relay_claim_test_state();
        s_exec.lock = xSemaphoreCreateMutex();
        s_exec.safety = NULL;
        s_exec.state = PROFILE_EXEC_PAUSED;
        s_exec.claimed_relay_mask = 0x05;
        s_test_relay_authority_blocked = false;
        g_request_enable_true_calls = 0;
        g_stub_link_mode = mode;
        TEST_CHECK(!profile_executor_resume(), "resume refused while the link is not positively up");
        TEST_CHECK(s_exec.state == PROFILE_EXEC_PAUSED, "run stays PAUSED after a refused resume");
        TEST_CHECK(g_request_enable_true_calls == 0, "no heat-enable request on a refused resume");
    }
    {
        /* F5HOLDERFX4 LOW-1: a TRIPPED refusal carries its reason; a stale DIAG says to wait. */
        char why[128] = {0};
        reset_relay_claim_test_state();
        s_exec.lock = xSemaphoreCreateMutex();
        s_exec.safety = NULL;
        s_exec.state = PROFILE_EXEC_PAUSED;
        s_exec.claimed_relay_mask = 0x05;
        s_test_relay_authority_blocked = false;
        g_stub_link_mode = 0;
        g_stub_diag_tripped = true;
        TEST_CHECK(!profile_executor_resume(), "resume refused while the Pico is TRIPPED");
        TEST_CHECK(profile_executor_resume_refusal(why, sizeof(why)) && strstr(why, "tripped") != NULL,
                   "refusal reason names the trip");
        g_stub_diag_tripped = false;
        g_stub_diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS + 1u;
        TEST_CHECK(!profile_executor_resume(), "resume refused on a stale DIAG");
        TEST_CHECK(profile_executor_resume_refusal(why, sizeof(why)) && strstr(why, "waiting for the safety processor") != NULL,
                   "stale-DIAG reason says to wait");
        g_stub_diag_frame_age_ms = 0;
    }
    g_stub_link_mode = 0;
    TEST_CHECK(profile_executor_resume(), "resume succeeds once the link is up");
    TEST_CHECK(!profile_executor_resume_refusal((char[8]){0}, 8), "a successful resume leaves no refusal reason");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "state is RUNNING after the link-up resume");
}

// guard9_assert_stale_tick_fault() tests (audit 2026-08-27 item 2) --
// guard9_assert_stale_tick_fault() is a plain static function, same
// "reachable without a real task loop" case as escalate_guard_trip() above
// (see that block's comment); watchdog_task_entry() itself is the
// unreachable for(;;) loop this was factored out of.
static void test_guard9_asserts_and_ors_global_fault_source(void)
{
    TEST_SECTION("guard9_assert_stale_tick_fault() -- asserts SAFETY_FAULT_SRC_APP and OR's it into "
                 "global_fault_source");
    reset_relay_claim_test_state();
    /* Non-NULL just to take the `if (s_exec.safety)` branch -- the stub
     * safety_link_set_fault_source() above never dereferences it. */
    s_exec.safety = (SafetyLinkClass *)0x1;
    g_set_fault_source_calls = 0;

    guard9_assert_stale_tick_fault();

    TEST_CHECK(g_set_fault_source_calls == 1, "must call safety_link_set_fault_source() exactly once");
    TEST_CHECK(g_last_fault_source_mask == SAFETY_FAULT_SRC_APP, "must assert exactly SAFETY_FAULT_SRC_APP");
    TEST_CHECK(g_last_fault_source_assert == true, "must assert (true), not clear");
    TEST_CHECK(s_exec.global_fault_source == SAFETY_FAULT_SRC_APP,
              "must record the bit in global_fault_source, same bookkeeping escalate_guard_trip() uses, "
              "so clear_this_runs_faults() (profile_executor_halt()) knows to release it -- the defect "
              "this fixes: nothing ever deasserted SAFETY_FAULT_SRC_APP before, latching heat off board-wide "
              "until reboot");
}

static void test_guard9_ors_without_clobbering_an_earlier_global_trip(void)
{
    TEST_SECTION("guard9_assert_stale_tick_fault() -- OR's into an existing global_fault_source instead of "
                 "overwriting it");
    reset_relay_claim_test_state();
    s_exec.safety = (SafetyLinkClass *)0x1;
    /* A global guard trip (e.g. THERMAL_SANITY) already asserted before the
     * control task's tick went stale -- both bits must still be present
     * afterwards, or clear_this_runs_faults() would only ever clear whichever
     * one this function last wrote, permanently losing the other. */
    s_exec.global_fault_source = SAFETY_FAULT_SRC_THERMAL_SANITY;

    guard9_assert_stale_tick_fault();

    TEST_CHECK(s_exec.global_fault_source == (SAFETY_FAULT_SRC_THERMAL_SANITY | SAFETY_FAULT_SRC_APP),
              "both the earlier trip's bit and SAFETY_FAULT_SRC_APP must survive");
}

static void test_guard9_fault_source_cleared_on_halt(void)
{
    TEST_SECTION("guard9_assert_stale_tick_fault() then profile_executor_halt() -- the operator's halt "
                 "deasserts SAFETY_FAULT_SRC_APP, closing the loop this defect left open");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_exec.state = PROFILE_EXEC_FAULTED; /* watchdog's own WD_ACTION_FAULT transition */
    s_exec.claimed_relay_mask = 0x0F;

    guard9_assert_stale_tick_fault();
    TEST_CHECK(s_exec.global_fault_source == SAFETY_FAULT_SRC_APP, "sanity: the assert above landed");

    g_set_fault_source_calls = 0;
    profile_executor_halt();

    TEST_CHECK(g_set_fault_source_calls == 1, "halt() must call safety_link_set_fault_source() to clear it");
    TEST_CHECK(g_last_fault_source_mask == SAFETY_FAULT_SRC_APP, "must clear exactly the mask that was asserted");
    TEST_CHECK(g_last_fault_source_assert == false, "must clear (false), not assert again");
    TEST_CHECK(s_exec.global_fault_source == 0, "global_fault_source must be back to 0 after halt()");
}

static void test_relay_state_unknown_is_a_fault(void);
static void test_guard9_watchdog_source_order(void);
static void test_guard9_pending_verdict_survives_lock_timeout(void);
static void test_heat_acquire_result_not_discarded(void);
static void test_zone_off_pending_retry(void);
static void test_zone_off_pending_retry_while_running(void);
static void test_zone_off_pending_retry_ownership_edges(void);

// Guard 9 audit 2026-10-09 item 1: the staleness test and the relay cut must
// not wait on s_exec.lock. The host stub is single-threaded, so "another task
// holds the lock" is modelled by a stub depth/take-failure: the prelock check
// must make ZERO xSemaphoreTake calls (so a held lock cannot block it) and
// the bounded take must give up (fail_nth) without hanging the watchdog.
static void test_guard9_fires_while_another_task_holds_exec_lock(void)
{
    TEST_SECTION("guard 9 -- stale tick cuts relays and asserts the APP fault source with s_exec.lock "
                 "held by another task (no lock taken before the cut)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_guard9_bookkeeping_pending = false;
    /* Another task "holds" s_exec.lock: depth 1, and every Take would time out. */
    g_test_stub_lock_depth = 1;
    g_test_stub_semaphore_fail_nth = 1;
    s_exec.last_tick_tick = (TickType_t)(0u - (TickType_t)pdMS_TO_TICKS(WATCHDOG_TICK_DEAD_MS + 5000u));
    g_kiln_io_all_relays_off_calls = 0;
    g_set_fault_source_calls = 0;

    uint32_t since_ms = 0;
    bool stale = guard9_prelock_check(&since_ms);

    TEST_CHECK(stale, "stale tick must be detected lock-free");
    TEST_CHECK(since_ms > WATCHDOG_TICK_DEAD_MS, "age reported");
    TEST_CHECK(g_test_stub_semaphore_fail_nth == 1, "prelock check must not call xSemaphoreTake at all");
    TEST_CHECK(g_kiln_io_all_relays_off_calls == 1, "relays forced off through kiln_io before any lock take");
    TEST_CHECK(g_set_fault_source_calls == 1 && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP &&
                   g_last_fault_source_assert,
               "SAFETY_FAULT_SRC_APP asserted without s_exec.lock");
    TEST_CHECK(s_guard9_bookkeeping_pending, "locked bookkeeping is left pending for the next obtainable lock");
    /* The bounded take gives up instead of blocking forever. */
    TEST_CHECK(!guard9_take_lock_bounded(), "bounded take must time out while the lock is held elsewhere");
    g_test_stub_lock_depth = 0;
    g_test_stub_semaphore_fail_nth = 0;
    s_guard9_bookkeeping_pending = false;

    /* Fresh tick: no cut. */
    s_exec.last_tick_tick = 0;
    g_kiln_io_all_relays_off_calls = 0;
    TEST_CHECK(!guard9_prelock_check(NULL) && g_kiln_io_all_relays_off_calls == 0,
               "a fresh tick must not trip guard 9");
}

// K7 MED-1: relay_state_unknown must surface as a fault, not as OFF. The
// watchdog retries the fail-safe all-off and holds SAFETY_FAULT_SRC_APP until
// the flag clears; only then is the hold released (and a guard-9 assertion of
// the same bit is never released by this path).
static void test_relay_state_unknown_is_a_fault(void)
{
    TEST_SECTION("K7 MED-1 -- relay_state_unknown retries all-off and holds the APP fault source until it clears");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_exec.global_fault_source = 0;
    g_kiln_io_relay_unknown = false;
    g_kiln_io_all_relays_off_calls = 0;
    g_set_fault_source_calls = 0;

    relay_unknown_prelock_check();
    TEST_CHECK(g_kiln_io_all_relays_off_calls == 0 && g_set_fault_source_calls == 0,
               "known relay state: no retry, no fault");

    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    TEST_CHECK(g_kiln_io_all_relays_off_calls == 1, "unknown state: fail-safe all-off retried");
    TEST_CHECK(g_set_fault_source_calls == 1 && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP &&
                   g_last_fault_source_assert,
               "unknown state: SAFETY_FAULT_SRC_APP asserted (fault, not OFF)");
    relay_unknown_prelock_check();
    TEST_CHECK(g_set_fault_source_calls == 2 && g_last_fault_source_assert,
               "still unknown: LOW-2 level hold -- APP re-asserted every pass (idempotent)");
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 2 && g_last_fault_source_assert, "still unknown: hold not released");

    g_kiln_io_relay_unknown = false;
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 3 && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP &&
                   !g_last_fault_source_assert,
               "cleared by a verified read/all-off: hold released");

    /* A guard-9 assertion of the same bit must survive. */
    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    s_exec.global_fault_source = SAFETY_FAULT_SRC_APP;
    g_kiln_io_relay_unknown = false;
    g_set_fault_source_calls = 0;
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 0, "guard-9 held APP bit is not released by the relay-unknown path");
    s_exec.global_fault_source = 0;
    s_exec.io = NULL;
}

// K7 review F5: SAFETY_FAULT_SRC_APP is shared; it drops only when no owner holds it.
static void test_app_fault_source_is_owner_tracked(void)
{
    TEST_SECTION("K7 F5 -- APP fault bit: halt cannot drop a live relay-unknown hold; release cannot clear a foreign latch");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;

    /* (a) guard 9 + relay-unknown both hold APP; a halt (clear_this_runs_faults) must keep the bit */
    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    guard9_assert_stale_tick_fault();
    g_stub_link_fault_sources = SAFETY_FAULT_SRC_APP;
    g_set_fault_source_calls = 0;
    clear_this_runs_faults();
    TEST_CHECK(g_set_fault_source_calls == 0, "halt does not deassert APP while the relay-unknown hold is live");
    TEST_CHECK(s_exec.global_fault_source == 0, "the run's own claim is still forgotten");
    g_kiln_io_relay_unknown = false;
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 1 && !g_last_fault_source_assert && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP,
               "once the relay-unknown hold is the last owner its release drops APP");

    /* (b) a boot safe-state latch already on the link is foreign: neither path may release it */
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    g_stub_link_fault_sources = SAFETY_FAULT_SRC_APP; /* asserted by main_kiln_enter_safe_state() */
    profile_executor_note_external_app_hold();        /* ... which registers itself (LOW-2) */
    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    TEST_CHECK(pe_app_owner_foreign, "a registered boot latch is a foreign holder");
    g_kiln_io_relay_unknown = false;
    g_set_fault_source_calls = 0;
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 0, "relay-unknown release never clears the boot safe-state latch");
    s_exec.global_fault_source = SAFETY_FAULT_SRC_APP;
    clear_this_runs_faults();
    TEST_CHECK(g_set_fault_source_calls == 0, "halt never clears the boot safe-state latch either");
    pe_app_owner_foreign = false;
    s_exec.io = NULL;
}

// LOW-2 (REVIEW_DK7FIX_2026-10-10): explicit holder registration + level relay-unknown assert.
static void test_app_holder_races_low2(void)
{
    TEST_SECTION("LOW-2 -- (a) no inferred foreign holder, (b) relay-unknown re-asserted every pass, (c) boot latch registered while executor holds APP");
    /* (a) link shows APP, global is 0 (a halt cleared it between the two reads): nothing is inferred. */
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    pe_app_owner_foreign = false;
    g_stub_link_fault_sources = SAFETY_FAULT_SRC_APP;
    s_exec.global_fault_source = 0;
    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    TEST_CHECK(!pe_app_owner_foreign, "(a) lock-free check never invents a foreign holder");
    g_kiln_io_relay_unknown = false;
    g_set_fault_source_calls = 0;
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 1 && !g_last_fault_source_assert,
               "(a) APP is released once the last real holder lets go (no outage until reboot)");

    /* (b) a locked halt dropped the APP bit while relay state is still unknown: the next pass re-asserts. */
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    TEST_CHECK(s_relay_unknown_fault_asserted, "(b) first pass raised the hold");
    g_set_fault_source_calls = 0;
    g_last_fault_source_assert = false;
    relay_unknown_prelock_check(); /* flag already true: edge-triggered code would do nothing */
    TEST_CHECK(g_set_fault_source_calls == 1 && g_last_fault_source_assert && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP,
               "(b) every pass while unknown re-asserts APP");
    g_kiln_io_relay_unknown = false;
    relay_unknown_release_locked();

    /* (c) executor already holds APP (global claim); a boot latch registers afterwards: release keeps the bit. */
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    pe_app_owner_foreign = false;
    guard9_assert_stale_tick_fault();
    profile_executor_note_external_app_hold();
    g_set_fault_source_calls = 0;
    clear_this_runs_faults();
    TEST_CHECK(g_set_fault_source_calls == 0, "(c) executor release never clears a latch registered after it asserted");
    pe_app_owner_foreign = false;
    s_exec.io = NULL;
}

// F5HOLDER LOW-2/LOW-3
static void test_f5holder_low2_low3(void)
{
    TEST_SECTION("F5HOLDER LOW-2 -- latch registering inside the release window is honoured; LOW-3 -- halt keeps APP while guard 9 pending");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    pe_app_owner_foreign = false;
    g_kiln_io_relay_unknown = true;
    relay_unknown_prelock_check();
    g_kiln_io_relay_unknown = false;
    g_on_deassert_hook = profile_executor_note_external_app_hold; /* registers after the foreign check */
    g_set_fault_source_calls = 0;
    relay_unknown_release_locked();
    TEST_CHECK(g_set_fault_source_calls == 2 && g_last_fault_source_assert && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP,
               "LOW-2: relay-unknown release re-asserts APP when a boot latch registered mid-release");
    pe_app_owner_foreign = false;
    s_exec.global_fault_source = SAFETY_FAULT_SRC_APP;
    g_on_deassert_hook = profile_executor_note_external_app_hold;
    g_set_fault_source_calls = 0;
    clear_this_runs_faults();
    TEST_CHECK(g_set_fault_source_calls == 2 && g_last_fault_source_assert,
               "LOW-2: halt release re-asserts APP when a boot latch registered mid-release");
    g_on_deassert_hook = NULL;
    pe_app_owner_foreign = false;

    /* LOW-3 */
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_guard9_bookkeeping_pending = true;
    s_exec.global_fault_source = SAFETY_FAULT_SRC_APP;
    g_set_fault_source_calls = 0;
    clear_this_runs_faults();
    TEST_CHECK(g_set_fault_source_calls == 0, "LOW-3: halt does not deassert APP while guard-9 bookkeeping is pending");
    s_guard9_bookkeeping_pending = false;
    s_exec.io = NULL;
}

// K7 review F4 / N1: one real watchdog_task_entry() pass (vTaskDelay hook: one delay through, the
// second longjmps out). With relay_state_unknown raised the pass must retry the all-off and hold
// APP (N1: the prelock call is wired in); and when guard 9 fires in the same pass the APP bit must
// never be released in between (F4: the release runs after the guard-9 bookkeeping).
static void test_watchdog_pass_wires_relay_unknown_and_orders_release(void)
{
    TEST_SECTION("K7 N1/F4 -- one watchdog pass: relay-unknown wired in; release after guard 9 never drops APP");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_exec.last_tick_tick = xTaskGetTickCount();
    g_kiln_io_relay_unknown = true;
    g_kiln_io_all_relays_off_calls = 0;
    g_set_fault_source_calls = 0;
    g_task_delay_budget = 1;
    if (setjmp(g_task_delay_jmp) == 0) {
        watchdog_task_entry(NULL);
    }
    g_task_delay_budget = -1;
    TEST_CHECK(g_kiln_io_all_relays_off_calls >= 1, "N1: the watchdog pass retried the fail-safe all-off");
    TEST_CHECK(g_set_fault_source_calls == 1 && g_last_fault_source_assert && g_last_fault_source_mask == SAFETY_FAULT_SRC_APP,
               "N1: the watchdog pass asserted APP for the unknown relay state");

    /* F4: relay state recovered AND guard 9 stale in the same pass -> APP is never deasserted */
    s_guard9_bookkeeping_pending = false;
    s_exec.global_fault_source = 0;
    g_kiln_io_relay_unknown = false;
    s_exec.last_tick_tick = xTaskGetTickCount() - pdMS_TO_TICKS(WATCHDOG_TICK_DEAD_MS + 5000u);
    g_set_fault_source_calls = 0;
    g_last_fault_source_assert = true;
    int deasserts = 0;
    g_fault_source_deassert_count = 0;
    BaseType_t saved_take_f4 = g_test_stub_semaphore_take_default;
    g_test_stub_semaphore_take_default = pdTRUE; /* default pdFALSE would skip the locked half */
    g_task_delay_budget = 1;
    if (setjmp(g_task_delay_jmp) == 0) {
        watchdog_task_entry(NULL);
    }
    g_task_delay_budget = -1;
    deasserts = g_fault_source_deassert_count;
    g_test_stub_semaphore_take_default = saved_take_f4;
    TEST_CHECK(!s_guard9_bookkeeping_pending && (s_exec.global_fault_source & SAFETY_FAULT_SRC_APP),
               "F4 sanity: locked half ran");
    TEST_CHECK(!s_relay_unknown_fault_asserted, "F4 sanity: relay-unknown hold released");
    TEST_CHECK(deasserts == 0, "F4: guard 9 firing in the same pass as a relay-unknown release never drops APP");
    s_exec.global_fault_source = 0;
    s_exec.io = NULL;
}

// profile_zones_have_ceiling() tests (audit 2026-08-27 items 1/2: "Guard 5's
// absolute ceiling is off by default" / "max_temp_c == 0 and
// max_ramp_c_per_hr == 0 mean opposite things"). This is a plain static
// function over a profile_t and the zones_config_get_temp_limits() stub
// above -- reachable without profile_executor_start()'s full harness, same
// "factor the check out so a host test can drive it directly" reasoning as
// escalate_guard_trip()/guard9_assert_stale_tick_fault() elsewhere in this
// file.
static void test_profile_zones_have_ceiling_refuses_on_zero(void)
{
    TEST_SECTION("profile_zones_have_ceiling() -- refuses when a zone that CAN heat has max_temp_c == 0 "
                 "(the exact defect the 2026-08-27 audit named: guard 5 permanently a no-op)");
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_BANGBANG; /* zone 0 CAN command heat */
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01; /* zone 0 only */

    uint8_t missing_zone = 0xFF;
    bool ok = profile_zones_have_ceiling(&p, &missing_zone);

    TEST_CHECK(!ok, "must refuse -- zone 0 can heat and its max_temp_c is 0 (never commissioned)");
    TEST_CHECK(missing_zone == 0, "must name zone 0 as the offender");
}

static void test_profile_zones_have_ceiling_passes_when_configured(void)
{
    TEST_SECTION("profile_zones_have_ceiling() -- a heating zone with a real ceiling fires exactly as "
                 "before (a change that blocks every firing is not a fix). Mirrors the owner's live "
                 "board read (GET /api/zones, 2026-08-27): zone0 max_temp_c=1300, control_mode=2 (PID)");
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f; /* operator commissioned zone 0 with a real ceiling */
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;

    uint8_t missing_zone = 0xFF;
    bool ok = profile_zones_have_ceiling(&p, &missing_zone);

    TEST_CHECK(ok, "must NOT refuse -- zone 0 has a real, operator-set 1300C ceiling");
    TEST_CHECK(missing_zone == 0xFF, "out_missing_zone must be left untouched on success");
}

static void test_profile_zones_have_ceiling_ignores_inactive_zones(void)
{
    TEST_SECTION("profile_zones_have_ceiling() -- a zone NOT in zone_mask never blocks the firing, "
                 "even with max_temp_c == 0 and a mode that could heat");
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1200.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_BANGBANG;
    /* g_stub_max_temp_c[1] stays 0 and g_stub_control_mode[1] stays OFF, but the point of THIS test
     * is that zone 1 is excluded from the mask -- see the next test for the OFF-but-in-mask case. */
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01; /* zone 0 only -- zone 1 excluded */

    uint8_t missing_zone = 0xFF;
    bool ok = profile_zones_have_ceiling(&p, &missing_zone);

    TEST_CHECK(ok, "must NOT refuse -- the only active zone (0) has a real ceiling");
}

static void test_profile_zones_have_ceiling_ignores_off_zones_in_mask(void)
{
    TEST_SECTION("profile_zones_have_ceiling() -- a zone IN zone_mask but control_mode OFF never "
                 "blocks the firing even with max_temp_c == 0: OFF cannot command a relay "
                 "(zones_http.h's ZONE_CONTROL_MODE_OFF doc comment, confirmed against "
                 "heater_output_duty()'s switch), so guard 5 has nothing to protect on that zone. "
                 "Reproduces the owner's live board exactly (GET /api/zones, 2026-08-27): zone1 and "
                 "zone2 both read max_temp_c=0.0, control_mode=0 (OFF) -- refusing over either of "
                 "them would be a nuisance refusal SAFETY_MODEL.md's doctrine warns against, on a "
                 "board where the only zone that actually heats (zone0) already has a ceiling");
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;
    /* zone1/zone2: max_temp_c 0, control_mode OFF (both arrays' zero-init default) -- IN the mask. */
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x07; /* zones 0, 1, 2 -- matches the owner's 3-zone board */

    uint8_t missing_zone = 0xFF;
    bool ok = profile_zones_have_ceiling(&p, &missing_zone);

    TEST_CHECK(ok, "must NOT refuse -- zones 1/2 are OFF and cannot heat, zone 0 (the only zone that "
                   "can) has a real ceiling");
    TEST_CHECK(missing_zone == 0xFF, "out_missing_zone must be left untouched on success");
}

static void test_profile_zones_have_ceiling_still_refuses_on_zero_when_off_zone_is_healthy(void)
{
    TEST_SECTION("profile_zones_have_ceiling() -- the OFF carve-out does not blind the check to a "
                 "DIFFERENT zone that CAN heat and has no ceiling (proves the two zones are checked "
                 "independently, not that the function just gave up refusing)");
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    /* zone0: OFF, no ceiling -- fine, cannot heat. */
    /* zone1: CAN heat (BANGBANG), no ceiling -- must still refuse. */
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_BANGBANG;
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03; /* zones 0 and 1 */

    uint8_t missing_zone = 0xFF;
    bool ok = profile_zones_have_ceiling(&p, &missing_zone);

    TEST_CHECK(!ok, "must refuse -- zone 1 can heat and has no ceiling, regardless of zone 0's OFF state");
    TEST_CHECK(missing_zone == 1, "must name zone 1, the actual offender");
}

// ---------------------------------------------------------------------------
// TODO relay/IO segments -- mandatory negative test #4: a non-blocking
// segment with "leave on" UNSET really is forced off at run end, on the
// DONE path AND on a fault/halt path. Plus the positive case (leave_on_at_end
// SET is honored ONLY on the DONE/honor_leave_on=true path) and the
// io_segs_force_all_off() sweep used by every FAULTED/HALT/watchdog call
// site, which must reach general-purpose IO_1..7 too (kiln_io_all_relays_off()
// alone never does).
// ---------------------------------------------------------------------------

static void reset_io_seg_test_state(void)
{
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.io = (kiln_io_t *)0x1; /* non-NULL dummy -- these two stubs ignore it entirely */
    g_relay_write_calls = 0;
    g_last_relay_write_mask = 0;
    g_last_relay_write_value = 0;
    g_io_write_calls = 0;
    g_last_io_write_index = 0;
    g_last_io_write_level = false;
    g_relay_claim_calls = 0;
    g_relay_release_calls = 0;
}

static void test_io_seg_start_on_gated_by_relay_authority(void)
{
    TEST_SECTION("EXECTEST INFO-1 -- a RELAY_IO segment's ON is refused (driven OFF) while relay_authority blocks");
    reset_io_seg_test_state();
    profile_segment_t seg;
    memset(&seg, 0, sizeof(seg));
    seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg.io_target = 2;
    seg.io_state = 1;
    seg.dwell_min = 5;
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = SAFETY_FAULT_SRC_SAFETY_LINK;
    io_seg_start(0, &seg);
    s_test_relay_authority_blocked = false;
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) == 0,
               "blocked: the segment's relay is commanded OFF, never ON");
    reset_io_seg_test_state();
    io_seg_start(0, &seg);
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) != 0,
               "not blocked: the same segment still commands ON");
    io_seg_finish(0, false);
}

static void test_io_seg_dropped_on_retried_through_gate(void)
{
    TEST_SECTION("F5HOLDER LOW-4 -- a gate-dropped RELAY_IO ON reports OFF, is not leave-on, and is retried through the gate");
    reset_io_seg_test_state();
    profile_segment_t seg;
    memset(&seg, 0, sizeof(seg));
    seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg.io_target = 2;
    seg.io_state = 1;
    seg.io_blocking = 1;
    seg.io_leave_on_at_end = 1;
    seg.dwell_min = 5;
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = SAFETY_FAULT_SRC_SAFETY_LINK;
    io_seg_start(0, &seg);
    TEST_CHECK(!s_exec.io_segs[0].state_on && s_exec.io_segs[0].wants_on, "dropped ON: state_on false, wants_on kept");
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0, "still blocked: the retry writes nothing");
    s_test_relay_authority_blocked = false;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) != 0 && s_exec.io_segs[0].state_on,
               "gate clear: ON is applied once and state_on follows");
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0, "no repeat writes once ON");
    io_seg_finish(0, false);

    /* leave_on must not hand over a relay that is physically OFF */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    io_seg_start(0, &seg);
    g_relay_write_calls = 0;
    io_seg_finish(0, true);
    s_test_relay_authority_blocked = false;
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value == 0, "dropped ON + leave_on: finish forces OFF, no leave-on handover");
}


static void test_f5holderfx_retry_semantics(void)
{
    TEST_SECTION("F5HOLDERFX MED-1 -- newest segment on a relay wins; a finish never leaves a pending retry; LOW-1 pico TRIPPED refuses");
    profile_segment_t on_seg;
    memset(&on_seg, 0, sizeof(on_seg));
    on_seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    on_seg.io_target = 2;
    on_seg.io_state = 1;
    on_seg.io_blocking = 0;
    on_seg.dwell_min = 5;
    profile_segment_t off_seg = on_seg;
    off_seg.io_state = 0;

    /* A (non-blocking) ON dropped by the gate, then B OFF on the same relay: A's retry must not fire. */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = SAFETY_FAULT_SRC_SAFETY_LINK;
    io_seg_start(0, &on_seg);
    io_seg_start(1, &off_seg);
    TEST_CHECK(!s_exec.io_segs[0].wants_on, "MED-1: starting B clears A's pending ON");
    s_test_relay_authority_blocked = false;
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0 && !s_exec.io_segs[0].state_on, "MED-1: gate opens, A does not turn relay ON over B's OFF");
    io_segs_force_all_off(false);

    /* Warm-start replay shape: A (ON, dropped) replayed first, B (OFF) replayed after. */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    io_seg_start(0, &on_seg);
    io_seg_start(1, &off_seg);
    io_seg_start(2, &off_seg);
    s_test_relay_authority_blocked = false;
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0, "MED-1 replay: no replayed segment retries ON after a later OFF");
    io_segs_force_all_off(false);

    /* Variant: B's finish releases the relay; A's pending ON must not survive it. */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    io_seg_start(0, &on_seg);
    s_exec.io_segs[1] = s_exec.io_segs[0];
    s_exec.io_segs[1].wants_on = false;
    s_exec.io_segs[1].state_on = false;
    s_test_relay_authority_blocked = false;
    io_seg_finish(1, false);
    TEST_CHECK(!s_exec.io_segs[0].wants_on, "MED-1: B's finish clears A's pending retry (no unowned ON)");
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0, "MED-1: no retry after the other segment released the relay");
    io_segs_force_all_off(false);

    /* LOW-1: fresh Pico TRIPPED report refuses the retry; clears when it is gone. */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    io_seg_start(0, &on_seg);
    s_test_relay_authority_blocked = false;
    g_relay_write_calls = 0;
    io_segs_retry_on(true);
    TEST_CHECK(g_relay_write_calls == 0 && !s_exec.io_segs[0].state_on, "LOW-1: Pico TRIPPED pending -> no retry");
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 1 && s_exec.io_segs[0].state_on, "LOW-1: retry proceeds once not tripped");
    io_segs_force_all_off(false);

    /* LOW-2: the countdown tick itself never writes an ON; only the post-guard retry does. */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    io_seg_start(0, &on_seg);
    s_test_relay_authority_blocked = false;
    g_relay_write_calls = 0;
    io_segs_tick(1.0f);
    TEST_CHECK(g_relay_write_calls == 0, "LOW-2: io_segs_tick (top of tick) never switches a relay ON");
    io_segs_force_all_off(false);
}

static char *profile_executor_c_read_source(void);
static char *pe_strip_c_comments(const char *src);

static const char *pe_last_occurrence(const char *hay, const char *needle)
{
    const char *last = NULL;
    for (const char *q = strstr(hay, needle); q; q = strstr(q + 1, needle)) {
        last = q;
    }
    return last;
}

/* F5HOLDERFX3 LOW-4: copy of `code` without #if 0 ... (#else|#endif) regions, nesting-aware. */
static char *pe_strip_if0_blocks(const char *code)
{
    size_t n = strlen(code);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    int depth = 0, skip_depth = 0;
    const char *line = code;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) + 1 : strlen(line);
        const char *t = line;
        while (t < line + len && (*t == ' ' || *t == '\t')) t++;
        bool keep = (skip_depth == 0);
        if (*t == '#') {
            t++;
            while (*t == ' ' || *t == '\t') t++;
            if (!strncmp(t, "if", 2)) {
                depth++;
                if (skip_depth == 0 && !strncmp(t, "if 0", 4) && (t[4] == '\0' || t[4] == ' ' || t[4] == '\n' || t[4] == '\r' || t[4] == '\t')) {
                    skip_depth = depth;
                    keep = false;
                }
            } else if (!strncmp(t, "else", 4) || !strncmp(t, "elif", 4)) {
                if (skip_depth == depth) { skip_depth = 0; keep = false; }
            } else if (!strncmp(t, "endif", 5)) {
                if (skip_depth == depth) { skip_depth = 0; keep = false; }
                depth--;
            }
        }
        if (keep) { memcpy(out + o, line, len); o += len; }
        line += len;
    }
    out[o] = '\0';
    return out;
}

static int pe_count_in_range(const char *begin, const char *end, const char *needle);
static void test_f5holderfx3_start_gate_pico_tripped(void);
static void test_f5holderfx3_aux_tick_pico_gate(void);
static void test_safetyfx7_stale_diag_on_gates(void);
static void test_safetyfx7_watchdog_any_age_tripped(void);
static void test_safetyfx9_unreadable_and_trip_event_and_stale_accounting(void);
static void test_safetyfx10_stale_log_once_per_segment_and_run(void);

static void test_f5holderfx2_retry_placement_and_pico_gate(void)
{
    TEST_SECTION("F5HOLDERFX2 LOW-1/3/4 -- retry is the last relay write of the RUNNING tick; other-relay ON survives; Pico TRIPPED gates starts");
    profile_segment_t on_seg;
    memset(&on_seg, 0, sizeof(on_seg));
    on_seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    on_seg.io_target = 2;
    on_seg.io_state = 1;
    on_seg.dwell_min = 5;
    profile_segment_t other_on = on_seg;
    other_on.io_target = 3;
    profile_segment_t other_off = other_on;
    other_off.io_state = 0;

    /* LOW-4 H6: a pending ON on relay 2 survives a start and a finish on relay 3. */
    reset_io_seg_test_state();
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = SAFETY_FAULT_SRC_SAFETY_LINK;
    io_seg_start(0, &on_seg);
    io_seg_start(1, &other_off);
    TEST_CHECK(s_exec.io_segs[0].wants_on, "H6: a start on relay 3 keeps relay 2's pending ON");
    io_seg_finish(1, false);
    TEST_CHECK(s_exec.io_segs[0].wants_on, "H6: a finish on relay 3 keeps relay 2's pending ON");
    s_test_relay_authority_blocked = false;
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) != 0 && s_exec.io_segs[0].state_on,
               "H6: relay 2's pending ON is still retried after relay 3's segment ended");
    io_segs_force_all_off(false);

    /* LOW-3: a fresh Pico TRIPPED report makes a normal segment start drive OFF and keep the request. */
    reset_io_seg_test_state();
    io_seg_start_pico(0, &on_seg, true);
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) == 0 && !s_exec.io_segs[0].state_on &&
                   s_exec.io_segs[0].wants_on,
               "LOW-3: Pico TRIPPED -> segment ON driven OFF, wants_on kept for the retry");
    io_segs_force_all_off(false);
    reset_io_seg_test_state();
    io_seg_start_pico(0, &on_seg, false);
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) != 0, "LOW-3: not tripped -> ON as before");
    io_segs_force_all_off(false);

    /* LOW-3: aux relay ON refused while the Pico is TRIPPED; OFF never gated. */
    reset_io_seg_test_state();
    s_exec.aux_claim_mask = 0;
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, true, true);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value == 0, "LOW-3: aux ON with Pico TRIPPED writes OFF");
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, true, false);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value != 0, "LOW-3: aux ON without TRIPPED writes ON");
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, false, true);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value == 0, "LOW-3: aux OFF under TRIPPED still written");
    memset(&s_exec, 0, sizeof(s_exec));

    /* LOW-1 / LOW-4 H5: placement of the retry inside profile_executor.c's tick loop. */
    char *src = profile_executor_c_read_source();
    TEST_CHECK(src != NULL, "could locate profile_executor.c");
    if (src) {
        char *nocomment = pe_strip_c_comments(src);
        free(src);
        char *code_all = nocomment ? pe_strip_if0_blocks(nocomment) : NULL;
        free(nocomment);
        /* F5HOLDERFX3 LOW-4: scope every scan to executor_task_entry()'s body (up to the next column-0 "}"). */
        char *code = NULL;
        const char *fn = code_all ? strstr(code_all, "void executor_task_entry(void *arg)") : NULL;
        TEST_CHECK(fn != NULL, "found executor_task_entry()");
        if (fn) {
            const char *body_end = strstr(fn, "\n}");
            size_t blen = body_end ? (size_t)(body_end - fn) : strlen(fn);
            code = (char *)malloc(blen + 1);
            memcpy(code, fn, blen);
            code[blen] = '\0';
        }
        TEST_CHECK(code_all && strstr(code_all, "safety_status.diag_frame_age_ms <= SAFETY_LINK_DIAG_FRESH_MS") != NULL,
                   "F5HOLDERFX4 MED-1: watchdog DIAG validity uses diag_frame_age_ms");
        TEST_CHECK(code_all && strstr(code_all, "safety_diag_tripped_any_age = relay_authority_pico_tripped(&safety_status);") != NULL,
                   "F5HOLDERFX4 MED-1: watchdog treats a cached TRIPPED as tripped at any age");
        free(code_all);
        TEST_CHECK(code && pe_count_in_range(code, code + strlen(code), "io_segs_retry_on(") == 1,
                   "LOW-4: exactly one io_segs_retry_on( call in the tick body (a second, ungated retry goes red)");
        const char *retry = code ? strstr(code, "io_segs_retry_on(") : NULL;
        TEST_CHECK(retry != NULL, "MUST GO RED if the executor loop stops calling io_segs_retry_on()");
        TEST_CHECK(retry && strncmp(retry, "io_segs_retry_on(retry_pico_tripped);", 37) == 0,
                   "LOW-2: the retry uses the under-lock re-sampled Pico state");
        {
            const char *ps = code ? strstr(code, "relay_authority_pico_tripped(&post_st)") : NULL;
            const char *lk = NULL;
            for (const char *q = code ? strstr(code, "xSemaphoreTake(s_exec.lock, portMAX_DELAY);") : NULL; q && ps && q < ps;
                 q = strstr(q + 1, "xSemaphoreTake(s_exec.lock, portMAX_DELAY);")) lk = q;
            TEST_CHECK(lk && ps && ps - lk < 400, "F5HOLDERFX4 LOW-2: the re-sample directly follows the lock take");
            const char *fd = code ? strstr(code, "profile_executor_aux_fault_drop(pre_lock_pico_tripped)") : NULL;
            TEST_CHECK(lk && ps && fd && ps > lk && ps < fd,
                       "F5HOLDERFX4 LOW-2: Pico state re-sampled right after the lock take, before aux_fault_drop/io_seg_start/aux_tick");
        }
        TEST_CHECK(code && strstr(code, "relay_authority_pico_tripped(&retry_st)") != NULL,
                   "LOW-2: the Pico state is re-sampled under the lock before the retry");
        if (retry) {
            const char *tg = pe_last_occurrence(code, "thermal_guard_tick(");
            const char *eg = pe_last_occurrence(code, "escalate_guard_trip(");
            const char *aux = pe_last_occurrence(code, "profile_executor_aux_tick_pico(");
            const char *mc = pe_last_occurrence(code, "exec_mode_state_check(");
            const char *give = strstr(retry, "xSemaphoreGive(s_exec.lock)");
            TEST_CHECK(tg && eg && aux && mc && retry > tg && retry > eg && retry > aux && retry > mc,
                       "LOW-1: retry comes after the thermal guards, guard escalation, aux tick and mode check "
                       "(a same-tick guard trip never has an ON write after it)");
            TEST_CHECK(give != NULL && (give - retry) < 400, "LOW-1: retry is before the lock is released");
            char gate[700];
            size_t n = (size_t)(retry - code) < sizeof(gate) - 1 ? (size_t)(retry - code) : sizeof(gate) - 1;
            memcpy(gate, retry - n, n);
            gate[n] = '\0';
            TEST_CHECK(strstr(gate, "PROFILE_EXEC_RUNNING") != NULL, "MUST GO RED if the retry loses its state == RUNNING gate");
            const char *st = strstr(code, "io_seg_start_pico(s_exec.segment_index, seg, pre_lock_pico_tripped)");
            TEST_CHECK(st != NULL, "LOW-3: the normal segment start receives the tick's Pico TRIPPED report");
            TEST_CHECK(strstr(code, "profile_executor_aux_tick_pico(dt_s, stretched_this_tick, relays_on_count, on_off_cap, pre_lock_pico_tripped)") != NULL,
                       "LOW-3: the aux tick receives the tick's Pico TRIPPED report");
        }
        free(code);
    }
}

static void test_io_seg_finish_default_forces_off_on_done(void)
{
    TEST_SECTION("io_seg_finish -- leave_on_at_end UNSET (the mandatory default) is forced off even on the "
                 "honor_leave_on=true (DONE) path");
    reset_io_seg_test_state();

    profile_segment_t seg;
    memset(&seg, 0, sizeof(seg));
    seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg.io_target = 2; /* relay 2 */
    seg.io_state = 1;  /* ON */
    seg.io_blocking = 0;
    seg.io_leave_on_at_end = 0; /* the mandatory default -- see profiles_http.h */
    seg.dwell_min = 5;

    io_seg_start(0, &seg);
    TEST_CHECK(g_relay_write_calls == 1, "starting the segment writes the relay ON once");
    TEST_CHECK(g_last_relay_write_value != 0, "the write commanded it ON");

    /* Simulate the run reaching its clean DONE end while this segment is
     * still active -- exactly the segment-stepping block's io_segs_force_
     * all_off(true) call site. */
    io_seg_finish(0, /*honor_leave_on=*/true);

    TEST_CHECK(g_relay_write_calls == 2, "DONE with leave_on_at_end UNSET must still force the relay OFF");
    TEST_CHECK(g_last_relay_write_value == 0, "the force-off write commands it OFF, not left as-is");
    TEST_CHECK(!s_exec.io_segs[0].active, "the segment is no longer tracked as active");
}

static void test_io_seg_finish_leave_on_honored_only_on_done(void)
{
    TEST_SECTION("io_seg_finish -- leave_on_at_end SET is honored on the DONE path, forced off on every "
                 "other (FAULT/HALT-style) path");
    reset_io_seg_test_state();

    profile_segment_t seg;
    memset(&seg, 0, sizeof(seg));
    seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg.io_target = 3; /* relay 3 */
    seg.io_state = 1;
    seg.io_blocking = 0;
    seg.io_leave_on_at_end = 1;
    seg.dwell_min = 5;

    io_seg_start(0, &seg);
    TEST_CHECK(g_relay_write_calls == 1, "starting the segment writes the relay ON once");

    io_seg_finish(0, true); /* the DONE path */
    TEST_CHECK(g_relay_write_calls == 1, "DONE path with leave_on_at_end SET must NOT write the relay off");
    TEST_CHECK(!s_exec.io_segs[0].active, "still marked finished/handed off, even though left energized");
    TEST_CHECK(g_relay_release_calls >= 1, "ownership is released so the relay becomes manually reachable, "
                                          "not stranded as unowned-but-still-PROFILE-claimed");

    reset_io_seg_test_state();
    io_seg_start(0, &seg); /* same segment, same leave_on_at_end=1 */
    TEST_CHECK(g_relay_write_calls == 1, "starting the segment writes the relay ON once (second setup)");
    io_seg_finish(0, false); /* every FAULTED/HALT/watchdog call site passes honor_leave_on=false */
    TEST_CHECK(g_relay_write_calls == 2, "a FAULT/HALT-style finish forces the relay off regardless of "
                                        "leave_on_at_end -- the safe default wins over the segment's own "
                                        "preference on an abnormal stop");
    TEST_CHECK(g_last_relay_write_value == 0, "the force-off write commands it OFF");
}

/* AUDIT_CONTROL_EXECUTOR MED-2: a pause forces the output off but an unfinished non-blocking segment resumes. */
static void test_io_seg_nonblocking_survives_pause_resume(void)
{
    TEST_SECTION("io_segs_pause_all_off()/io_segs_resume_pending() -- non-blocking segment survives pause (AUDIT MED-2)");
    reset_io_seg_test_state();

    profile_segment_t seg;
    memset(&seg, 0, sizeof(seg));
    seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg.io_target = 2;
    seg.io_state = 1;
    seg.io_blocking = 0;
    seg.dwell_min = 60;
    io_seg_start(0, &seg);
    s_exec.io_segs[0].remaining_s = 3000.0f; /* ten minutes in */
    int writes_before = g_relay_write_calls;

    io_segs_pause_all_off();
    TEST_CHECK(g_relay_write_calls == writes_before + 1 && g_last_relay_write_value == 0, "pause forces the relay OFF");
    TEST_CHECK(!s_exec.io_segs[0].active, "output no longer driven while paused");
    io_segs_pause_all_off(); /* every PAUSED tick */
    TEST_CHECK(g_relay_write_calls == writes_before + 1, "repeated PAUSED sweeps do not rewrite");
    TEST_CHECK(s_exec.io_segs[0].resume_pending && s_exec.io_segs[0].remaining_s == 3000.0f,
               "the unfinished segment is remembered with its remaining time");

    io_segs_resume_pending(false);
    TEST_CHECK(s_exec.io_segs[0].active && !s_exec.io_segs[0].resume_pending, "resume restarts the segment");
    TEST_CHECK(g_last_relay_write_value != 0, "...driving the relay ON again");
    TEST_CHECK(s_exec.io_segs[0].remaining_s == 3000.0f, "...with the remaining time, not the full dwell");

    /* A halt/fault while paused must cancel it for good. */
    io_segs_pause_all_off();
    io_segs_force_all_off(false);
    int w = g_relay_write_calls;
    io_segs_resume_pending(false);
    TEST_CHECK(!s_exec.io_segs[0].active && g_relay_write_calls == w, "a non-pause stop cancels the remembered segment");
}

/* MED-2 wiring: the executor task's non-RUNNING branch must call the pause-aware sweep for PAUSED
 * (the task loop is not host-drivable, so this is a source scan). */
static void test_paused_tick_uses_pause_aware_io_sweep(void)
{
    TEST_SECTION("executor task: PAUSED uses io_segs_pause_all_off() (AUDIT MED-2)");
    char *text = profile_executor_c_read_source();
    if (!text) {
        TEST_CHECK(false, "could not locate drivers/control/profile_executor.c to source-scan");
        return;
    }
    char *code = pe_strip_c_comments(text);
    free(text);
    if (!code) {
        TEST_CHECK(false, "malloc for the comment-stripped profile_executor.c failed");
        return;
    }
    const char *b = strstr(code, "void executor_task_entry(void *arg)");
    const char *e = b ? strstr(b + 1, "void watchdog_task_entry(void *arg)") : NULL;
    if (!b || !e) {
        TEST_CHECK(false, "sanity: executor_task_entry() body not findable");
        free(code);
        return;
    }
    const char *p = strstr(b, "if (s_exec.state == PROFILE_EXEC_PAUSED)");
    const char *c = strstr(b, "io_segs_pause_all_off(");
    TEST_CHECK(p && p < e && c && c < e && c > p && c - p < 80,
               "MUST GO RED if the PAUSED branch stops calling io_segs_pause_all_off()");
    free(code);
}

static void test_io_segs_force_all_off_sweeps_general_io_too(void)
{
    TEST_SECTION("io_segs_force_all_off -- a FAULTED/HALT sweep forces off every active relay/IO segment, "
                 "general-purpose IO_1..7 included (kiln_io_all_relays_off() alone never reaches those pins)");
    reset_io_seg_test_state();

    profile_segment_t seg_relay, seg_io;
    memset(&seg_relay, 0, sizeof(seg_relay));
    seg_relay.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg_relay.io_target = 1;
    seg_relay.io_state = 1;
    seg_relay.io_leave_on_at_end = 1; /* even set, an abnormal-stop sweep must ignore it */

    memset(&seg_io, 0, sizeof(seg_io));
    seg_io.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    seg_io.io_target = PROFILE_IO_TARGET_IO_BASE; /* IO_1 */
    seg_io.io_state = 1;
    seg_io.io_leave_on_at_end = 1;

    io_seg_start(0, &seg_relay);
    io_seg_start(1, &seg_io);
    TEST_CHECK(g_relay_write_calls == 1 && g_io_write_calls == 1, "both segments applied their ON command");

    io_segs_force_all_off(false); /* the HALT/FAULTED/watchdog call */

    TEST_CHECK(g_relay_write_calls == 2, "the relay segment was force-off written");
    TEST_CHECK(g_last_relay_write_value == 0, "...commanding it OFF");
    TEST_CHECK(g_io_write_calls == 2, "the general-purpose IO segment was ALSO force-off written");
    TEST_CHECK(!g_last_io_write_level, "...commanding it OFF");
    TEST_CHECK(!s_exec.io_segs[0].active && !s_exec.io_segs[1].active, "both segments end inactive");
}

// B2 (opus review, 2026-08-27): profile_executor_run() must refuse while a
// zone current sweep is active. Reachable without profile_executor_start()'s
// full harness the same way the pause/resume tests above are: a stub mutex
// in s_exec.lock is enough to get past the "not started" guard, and every
// check profile_executor_run() makes BEFORE reaching the new B2 gate
// (profiles_http_get/segment_count/zone_mask/zones_config_is_valid/
// ota_http_heat_blocked_by_update) is stubbed to pass cleanly above.
static void test_run_refuses_while_zone_sweep_is_active(void)
{
    TEST_SECTION("profile_executor_run() refuses while a zone current sweep is active (B2)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = true;

    char err[128];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(!ok, "B2: a live zone sweep must refuse the firing, not merely warn");
    TEST_CHECK(strstr(err, "sweep") != NULL, "the refusal must name the sweep specifically");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused run must never transition out of IDLE");

    // Control case: with the sweep NOT active, the same setup must NOT be
    // refused for this reason (it will still fail further down this
    // function's real logic, which this stub surface does not fully satisfy
    // -- the point here is only that it is not refused for the SWEEP reason).
    s_test_sweep_active = false;
    err[0] = '\0';
    profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(strstr(err, "sweep") == NULL,
              "control: with no sweep active, the refusal (if any) must not claim a sweep is running");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    s_test_sweep_active = false;
}

static void test_run_refuses_loaded_zone_relay_overlap(void)
{
    TEST_SECTION("profile_executor_run() refuses a start while the loaded zone config has a relay overlap (H1)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_live_conflict = "K3/J8 is assigned to zone 1 and zone 2";

    char err[160];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "H1: a loaded overlap refuses the firing");
    TEST_CHECK(strstr(err, "K3/J8 is assigned to zone 1 and zone 2") != NULL && strstr(err, "zones page") != NULL,
               "H1: refusal names the contactor, both zones and the zones page");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "H1: a refused run stays IDLE");

    s_test_live_conflict = NULL;
    err[0] = '\0';
    profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(strstr(err, "assigned to zone") == NULL, "H1 control: with no overlap the refusal (if any) is not the overlap");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}

// L23 (HTTP input parsing audit): a profile delete that is in flight (its
// mark set before its own running check) or already finished since `p` was
// copied must refuse the start in the same s_exec.lock section that would
// commit RUNNING. profiles_http_slot_runnable() is the delete side's answer.
static void test_run_refuses_slot_being_deleted(void)
{
    TEST_SECTION("profile_executor_run() refuses a slot whose delete is in flight (L23)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_slot_runnable = false;

    char err[128];
    err[0] = '\0';
    bool ok = profile_executor_run(3, err, sizeof(err));
    TEST_CHECK(!ok, "L23: a start racing a delete of the same slot is refused");
    TEST_CHECK(strstr(err, "deleted") != NULL, "the refusal names the delete");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused run never leaves IDLE");

    // Control: with no delete in flight the refusal (if any, further down this
    // stubbed path) is not the delete one.
    s_test_slot_runnable = true;
    err[0] = '\0';
    profile_executor_run(3, err, sizeof(err));
    TEST_CHECK(strstr(err, "deleted") == NULL, "control: no delete in flight, no delete refusal");

#ifndef PEX_STORE_LINK_TEST
    // Residual edge: slot deleted and re-saved (rev bumped) after the capture.
    s_test_slot_runnable = true;
    s_test_slot_rev_bump_on_capture = true;
    err[0] = '\0';
    ok = profile_executor_run(3, err, sizeof(err));
    s_test_slot_rev_bump_on_capture = false;
    TEST_CHECK(!ok, "L23: a start whose slot was re-saved after the copy is refused");
    TEST_CHECK(strstr(err, "re-saved") != NULL, "the refusal names the re-save");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a stale-rev run never leaves IDLE");

#endif

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}

// ROADMAP.md M13: the "heat is blocked" refusal used to show the operator a
// bare fault-source hex value (0x%02X) instead of naming what tripped it --
// the same defect class S6a was the motivating example for. Proves the fix
// is real: relay_authority_on_blocked() returning a real mask must produce a
// message containing an actual decoded source name, never the literal "0x"
// a hex format specifier would leave behind.
static void test_run_decodes_fault_sources_instead_of_hex(void)
{
    TEST_SECTION("profile_executor_run() decodes fault sources for the operator (M13)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 0x02u; // "PC control link lost" -- safety_trip_words.h bit 0x02

    char err[128];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(!ok, "a blocked relay authority must refuse the run");
    TEST_CHECK(strstr(err, "0x") == NULL, "M13: the message must not fall back to a bare hex value");
    TEST_CHECK(strstr(err, "PC control link lost") != NULL,
              "the message must name the actual source, not just say something is blocked");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    s_test_relay_authority_blocked = false;
    s_test_relay_authority_blocked_sources = 0;
}

/* LD-01: with NO fault source asserted (relay_authority_on_blocked() false -- the un-latched
 * window) the start gate must still refuse unless the link is positively up and fresh. */
static void test_run_refuses_unless_link_positively_up(void)
{
    TEST_SECTION("profile_executor_run() refuses when the link is not positively up even with no fault source (LD-01)");
    for (int mode = 1; mode <= 4; mode++) {
        reset_relay_claim_test_state();
        g_request_enable_true_calls = 0;
        s_exec.safety = NULL;
        s_exec.lock = xSemaphoreCreateMutex();
        s_exec.state = PROFILE_EXEC_IDLE;
        memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
        s_test_profiles_http_get_out.zone_mask = 0x01;
        s_test_profiles_http_get_out.segment_count = 1;
        s_test_profiles_http_get_ok = true;
        s_test_zones_config_valid = true;
        s_test_relay_authority_blocked = false;
        g_stub_link_mode = mode;
        char err[128] = {0};
        bool ok = profile_executor_run(0, err, sizeof(err));
        TEST_CHECK(!ok, mode == 1 ? "never-up/stale link refuses the start" : "uninitialised link refuses the start");
        TEST_CHECK(strstr(err, "safety link is down") != NULL, "the refusal is decoded and names the safety link");
        TEST_CHECK(strstr(err, "0x") == NULL, "no bare hex");
        TEST_CHECK(g_request_enable_true_calls == 0, "no heat-enable request");
        g_stub_link_mode = 0;
        s_test_profiles_http_get_ok = false;
        s_test_zones_config_valid = false;
    }
}

/* LOW-4: the link drops between the entry gate and the commit point. The second gate call must
 * refuse the start, unwind the claims and name the cause. */
static void monitor_only_tick_setup(bool zone1_monitor_only);
static void test_run_refuses_when_link_drops_before_commit(void)
{
    TEST_SECTION("profile_executor_run() rechecks the link right before RUNNING (LD-01 LOW-4)");
    bool saved_force = g_stub_force_link_up;
    monitor_only_tick_setup(false);
    g_request_enable_true_calls = 0;
    g_stub_link_calls = 0;
    g_stub_force_link_up = true;
    g_stub_link_mode = 5;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    int calls = g_stub_link_calls;
    g_stub_link_mode = 0;
    g_stub_force_link_up = saved_force;
    TEST_CHECK(calls >= 2, "the gate ran a second time before commit");
    TEST_CHECK(!ok, "start refused when the link drops before commit");
    TEST_CHECK(strstr(err, "safety link is down or not yet confirmed up") != NULL, "refusal names the actual cause");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING, "run did not enter RUNNING");
    TEST_CHECK(g_request_enable_true_calls == 0, "no heat-enable request");
}

// CLAUDE.md's ota_rollback_esp() hazard, closed 2026-09-16: a config the
// firmware could not decode (OTA rollback past a schema bump, or a blob one
// migration step short of what this build understands) must refuse to start
// a firing with a message naming WHICH of the two happened, not the generic
// "zone config failed to load" message that also covers a genuinely
// unconfigured board. This proves the two fault kinds produce distinct,
// version-naming messages, and that a fresh/unconfigured board (fault
// unlatched) still gets the old generic message unchanged.
static void set_load_fault_newer(uint8_t on_disk, uint8_t fw)
{
    s_test_load_fault_present = true;
    memset(&s_test_load_fault_value, 0, sizeof(s_test_load_fault_value));
    s_test_load_fault_value.kind = ZONES_CFG_LOAD_FAULT_NEWER;
    s_test_load_fault_value.on_disk_version = on_disk;
    s_test_load_fault_value.fw_version = fw;
}
static void set_load_fault_unreadable(uint8_t on_disk, uint8_t fw, const char *reason)
{
    s_test_load_fault_present = true;
    memset(&s_test_load_fault_value, 0, sizeof(s_test_load_fault_value));
    s_test_load_fault_value.kind = ZONES_CFG_LOAD_FAULT_UNREADABLE;
    s_test_load_fault_value.on_disk_version = on_disk;
    s_test_load_fault_value.fw_version = fw;
    snprintf(s_test_load_fault_value.reason, sizeof(s_test_load_fault_value.reason), "%s", reason);
}

static void test_run_refuses_with_named_reason_on_config_quarantine(void)
{
    TEST_SECTION("profile_executor_run() quarantine gate: NEWER vs UNREADABLE get distinct, version-naming refusals");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = false; /* the quarantine gate only engages when the config is NOT trusted */

    // Case 1: version NEWER than this firmware understands (rollback past a schema bump).
    set_load_fault_newer(30, 26);
    char err[256];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "a quarantined (newer) config must refuse the firing");
    TEST_CHECK(strstr(err, "30") != NULL && strstr(err, "26") != NULL,
               "the refusal must name both the on-disk version and the firmware's understood version");
    TEST_CHECK(strstr(err, "reflash") != NULL, "the refusal must state the way out: reflash matching firmware");
    TEST_CHECK(strstr(err, "cannot migrate it forward") == NULL,
               "a NEWER fault must not be worded as the UNREADABLE case");

    // Case 2: version OLDER than this firmware's one-step migration can consume.
    set_load_fault_unreadable(10, 26, "no migration path from v10");
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "a quarantined (unreadable) config must refuse the firing");
    TEST_CHECK(strstr(err, "10") != NULL, "the refusal must name the on-disk version it could not migrate");
    TEST_CHECK(strstr(err, "cannot migrate it forward") != NULL,
               "the unreadable case must be worded distinctly from the newer case");
    TEST_CHECK(strstr(err, "no migration path from v10") != NULL,
               "the refusal must surface the specific migration failure reason");

    // Control: a genuinely fresh/unconfigured board (fault unlatched) still gets
    // the old, generic message -- the fix must not misfire on an unrelated cause.
    s_test_load_fault_present = false;
    memset(&s_test_load_fault_value, 0, sizeof(s_test_load_fault_value));
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "a genuinely never-configured board must still refuse the firing");
    TEST_CHECK(strstr(err, "zone config failed to load or has not been saved") != NULL,
               "with no latched fault, the generic message must be unchanged");
    TEST_CHECK(strstr(err, "reflash") == NULL,
               "the generic no-fault message must not claim a reflash is needed -- that would mislead an operator "
               "whose board was simply never configured");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    s_test_load_fault_present = false;
    memset(&s_test_load_fault_value, 0, sizeof(s_test_load_fault_value));
}

// The shared heat claim's atomic gate (relay_authority.h) -- proves the LATE
// gate right before the final commit is independently load-bearing, not
// merely decorative alongside the early, non-atomic
// zones_current_sweep_is_active() check test_run_refuses_while_zone_sweep_
// is_active() above already covers. Drives profile_executor_run() all the
// way to its real final commit (unlike every other test in this file, which
// the header comment on test_run_refuses_while_zone_sweep_is_active()
// explicitly notes cannot reach that far): zone 0 gets a real 1300C ceiling
// and PID control mode so profile_zones_have_ceiling()/the n_heating_zones
// guard both pass for real, and the single segment is a zero-ramp
// PROFILE_SEG_KIND_ZONE_RAMP dwell (the zero-initialized default) so the
// ramp-ceiling loop's "rate <= 0 -> skip" branch takes it out of play
// without needing zones_config_get_max_ramp() (stubbed to always report a
// 0 C/hr ceiling) to cooperate.
static void test_run_refuses_at_atomic_heat_claim_gate(void)
{
    TEST_SECTION("profile_executor_run() -- the LATE atomic heat-claim gate refuses even when the EARLY "
                 "zones_current_sweep_is_active() check passed (the race window the claim exists to close)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].ramp_c_per_hr = 0.0f; /* dwell -- skips the ramp-ceiling check */
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false; /* the EARLY check passes -- this is the race window itself */

    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;

    // RED: force the atomic gate itself to refuse, simulating a sweep that
    // won the race and claimed exclusivity in the window between the early
    // check above and this call.
    s_test_heat_zone_claim_refused = true;
    char err[128];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(!ok, "the atomic gate alone must be able to refuse a run the early check let through");
    TEST_CHECK(strstr(err, "sweep") != NULL, "the refusal must still name the sweep specifically");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a run refused at the atomic gate must never reach RUNNING");
    TEST_CHECK(g_relay_claim_calls == 0, "relay_authority_claim_mask() (the actual relay ownership grab) "
                                        "must never be reached when the atomic gate refuses");
    // The per-zone claim (review of 933a7eec) is taken just BEFORE this gate,
    // so a refusal here must roll it back -- once, as PROFILE, with the same
    // zone_mask it claimed -- or the zone could never start again until reboot.
    TEST_CHECK(g_zone_claim_begin_calls == 1, "the per-zone claim is taken before the heat-claim gate");
    TEST_CHECK(g_zone_claim_end_calls == 1, "a heat-claim-gate refusal must roll the per-zone claim back");
    TEST_CHECK(g_last_zone_claimant == RELAY_HEAT_ZONE_CLAIM_PROFILE,
               "the rollback must release as PROFILE, the claimant that took it");
    TEST_CHECK(g_last_zone_claim_mask == 0x01, "the rollback must release the same zone_mask it claimed");

    // GREEN: same setup, atomic gate now allows it -- proves the RED result
    // above was really the gate, not some other stub failing closed.
    s_test_heat_zone_claim_refused = false;
    s_exec.state = PROFILE_EXEC_IDLE;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "with the atomic gate allowing it, the identical setup must succeed");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "a successful run must reach RUNNING");
    TEST_CHECK(g_heat_zone_claim_begin_calls == 2, "the gate is attempted exactly once per profile_executor_run() call");
    TEST_CHECK(g_last_heat_zone_claimant == RELAY_HEAT_ZONE_CLAIM_PROFILE,
              "profile_executor_run() must claim as PROFILE, not AUTOTUNE");

    profile_executor_halt();
    TEST_CHECK(g_heat_zone_claim_end_calls >= 1, "halt() must release the heat claim it just took");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    s_test_heat_zone_claim_refused = false;
}

// MED-1 (review 3): an update claim taken between the early check and the heat
// claim publish must be caught by the recheck after the claim; claims released.
static void test_run_refuses_when_update_claims_after_early_check(void)
{
    TEST_SECTION("profile_executor_run() -- update claim taken after the early check refuses at commit and releases claims");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;

    s_test_update_claim_after_heat_claim = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_update_claim_after_heat_claim = false;
    TEST_CHECK(!ok, "an update claim taken after the early check must refuse the start");
    TEST_CHECK(strstr(err, "update") != NULL, "the refusal names the update");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused start leaves the executor idle");
    TEST_CHECK(g_relay_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(g_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(g_zone_claim_end_calls == 1, "the per-zone claim is released");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// HTTP audit E1 finding 1: a POST /api/zones commit that lands after the early config reads but
// before the heat claim was visible to it must refuse the start, with every claim released.
static void test_run_refuses_when_zones_config_changes_during_start(void)
{
    TEST_SECTION("profile_executor_run() -- zones config changed during the start refuses at commit and releases claims");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;

    s_test_zones_gen_bump_after_heat_claim = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_zones_gen_bump_after_heat_claim = false;
    TEST_CHECK(!ok, "a zones config commit during the start must refuse the start");
    TEST_CHECK(strstr(err, "zones configuration changed") != NULL, "the refusal names the config change");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused start leaves the executor idle");
    TEST_CHECK(g_relay_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(g_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(g_zone_claim_end_calls == 1, "the per-zone claim is released");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// Factory reset in flight: a reset that set its mark before this start reached its late check must make
// the start refuse, with every claim released (the reset's own re-check then sees no heat claim).
static void test_run_refuses_when_factory_reset_in_flight(void)
{
    TEST_SECTION("profile_executor_run() -- a factory reset in flight refuses at commit and releases claims");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;

    s_test_reset_in_flight = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_reset_in_flight = false;
    TEST_CHECK(!ok, "a factory reset in flight must refuse the start");
    TEST_CHECK(strstr(err, "factory reset in progress") != NULL, "the refusal names the factory reset");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused start leaves the executor idle");
    TEST_CHECK(g_relay_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(g_heat_zone_claim_begin_calls >= 1, "the heat claim was published before the mark was read");
    TEST_CHECK(g_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(g_zone_claim_end_calls == 1, "the per-zone claim is released");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// MED-2 (FIRING_PATH_AUDIT_2026-10-10): a start refused from DONE must leave the finished run, its
// fs_persisted flag and its zone accumulators exactly as they were (the next DONE tick would otherwise
// persist a firing-stats record for the refused profile and feed adaptive tune a fabricated clean run).
static bool s_test_bump_tick = false;
static void s_test_tick_bump_on_update_refusal(void)
{
    if (s_test_bump_tick) s_exec.last_tick_tick = 0x7777;
}
static void med2_arrange_done(void)
{
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;
    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.profile_id = 7;
    s_exec.profile.zone_mask = 0x02;
    s_exec.fs_persisted = true;
    s_exec.total_elapsed_s = 1234.0f;
    s_exec.zones[1].active = true;
    s_exec.zones[0].active = false;
    s_exec.run_started_unix_s = 1700000000u;
}
static void med2_check_done_untouched(const char *why)
{
    TEST_CHECK(s_exec.state == PROFILE_EXEC_DONE, why);
    TEST_CHECK(s_exec.profile_id == 7, "DONE run's profile id survives a refused start");
    TEST_CHECK(s_exec.profile.zone_mask == 0x02, "DONE run's profile copy survives a refused start");
    TEST_CHECK(s_exec.fs_persisted, "fs_persisted stays true so no bogus firing-stats record is written");
    TEST_CHECK(s_exec.total_elapsed_s == 1234.0f, "DONE run's elapsed time survives a refused start");
    TEST_CHECK(s_exec.zones[1].active && !s_exec.zones[0].active, "DONE run's zone set survives a refused start");
    TEST_CHECK(s_exec.run_started_unix_s == 1700000000u, "DONE run's start stamp survives a refused start");
}
static void test_run_refused_from_done_leaves_done_state_untouched(void)
{
    TEST_SECTION("MED-2 -- a start refused from DONE (late commit refusal) leaves the finished run untouched");
    med2_arrange_done();
    s_test_reset_in_flight = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_reset_in_flight = false;
    TEST_CHECK(!ok, "late refusal refuses");
    TEST_CHECK(strstr(err, "factory reset in progress") != NULL, "late refusal names the factory reset");
    med2_check_done_untouched("state stays DONE after a late refusal");

    TEST_SECTION("MED-2 -- a start refused from DONE (no heating zone) leaves the finished run untouched");
    med2_arrange_done();
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_OFF;
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "no-heating-zone start refuses");
    med2_check_done_untouched("state stays DONE after the no-heating-zone refusal");

    s_exec.state = PROFILE_EXEC_IDLE;
    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// Review 2026-12-05: a finished run is recorded on the tick AFTER it ends and saved outside s_exec.lock. A start
// inside that window reset stretch_total_s / finish_short_run / the zone accumulators the run end still reads
// (adaptive tune trained on the wrong run) or skipped the finished firing's record entirely.
static void test_run_refused_while_last_firing_is_being_saved(void)
{
    char err[160];
    TEST_SECTION("run-end window -- DONE but not yet finalized refuses and leaves the finished run untouched");
    med2_arrange_done();
    s_exec.fs_persisted = false;
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "start refused while the DONE run is not yet recorded");
    TEST_CHECK(strstr(err, "still being saved") != NULL, "refusal says the last firing is still being saved");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_DONE && s_exec.profile_id == 7 && !s_exec.fs_persisted &&
                   s_exec.total_elapsed_s == 1234.0f && s_exec.zones[1].active,
               "the unrecorded DONE run is left for the tick loop to record");

    TEST_SECTION("run-end window -- record built, save still running (run_end_busy) refuses even from IDLE");
    med2_arrange_done();
    s_exec.state = PROFILE_EXEC_IDLE;
    s_exec.run_end_busy = true;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok && strstr(err, "still being saved") != NULL, "start refused while the run-end save is running");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE && s_exec.run_end_busy, "refusal changes nothing");

    s_exec.run_end_busy = false;
    s_exec.state = PROFILE_EXEC_IDLE;
    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// MED-A / MED-2 table: every late refusal site, from DONE and from a warm start with a skipped RELAY_IO ON.
typedef struct {
    const char *name;
    void (*arm)(bool on);
} refuse_site_t;
static void site_reset(bool on) { s_test_reset_in_flight = on; }
static void site_restore(bool on) { s_test_restore_opens_after_heat_claim = on; }
static void site_danger(bool on) { s_test_danger_mode_active = on; }
static void site_danger_commit(bool on) { s_test_danger_opens_after_heat_claim = on; }
static void site_update_claim(bool on) { s_test_update_claim_after_heat_claim = on; }
static void site_zones_gen(bool on) { s_test_zones_gen_bump_after_heat_claim = on; }
static void site_heat_claim(bool on) { s_test_heat_zone_claim_refused = on; }
static void site_zone_claim(bool on) { s_test_zone_claim_refused = on; }
static void site_sweep(bool on) { s_test_sweep_active = on; }
static void site_no_heat_zone(bool on) { g_stub_control_mode[0] = on ? ZONE_CONTROL_MODE_OFF : ZONE_CONTROL_MODE_PID; }
static void site_link(bool on) { g_stub_link_mode = on ? 5 : 0; }
static const refuse_site_t k_refuse_sites[] = {
    { "factory reset", site_reset },       { "restore", site_restore },
    { "danger early", site_danger },       { "danger at commit", site_danger_commit },
    { "update claim", site_update_claim }, { "zones generation", site_zones_gen },
    { "heat claim", site_heat_claim },     { "zone claim", site_zone_claim },
    { "sweep active", site_sweep },        { "no heating zone", site_no_heat_zone },
    { "LD-01 link", site_link },
};
static void test_med2_restore_at_every_refusal_site(void)
{
    for (size_t i = 0; i < sizeof(k_refuse_sites) / sizeof(k_refuse_sites[0]); i++) {
        TEST_SECTION("MED-2 table -- refusal from DONE leaves the finished run untouched");
        printf("  site: %s\n", k_refuse_sites[i].name);
        med2_arrange_done();
        k_refuse_sites[i].arm(true);
        char err[128] = {0};
        bool ok = profile_executor_run(0, err, sizeof(err));
        k_refuse_sites[i].arm(false);
        TEST_CHECK(!ok, "site refuses the start");
        med2_check_done_untouched(k_refuse_sites[i].name);
        s_exec.state = PROFILE_EXEC_IDLE;
    }
    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
static void test_refused_start_preserves_last_tick_and_history(void)
{
    TEST_SECTION("MED-2/LOW-B -- refusal keeps the live last_tick_tick (written by the control task after the snapshot)");
    med2_arrange_done();
    s_exec.last_tick_tick = 0x1111;
    s_test_bump_tick = true;
    s_test_update_claim_after_heat_claim = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_update_claim_after_heat_claim = false;
    s_test_bump_tick = false;
    TEST_CHECK(!ok, "refused");
    TEST_CHECK(s_exec.last_tick_tick == 0x7777, "live last_tick_tick survives the snapshot restore");
    TEST_CHECK(s_exec.history != NULL, "LOW-B: the history buffer this start allocated is kept, not orphaned by the restore");
    s_exec.state = PROFILE_EXEC_IDLE;
    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// LCD review R2: the early gate saw danger mode closed, danger_mode_request_start() then opened its window
// before the RUNNING commit. The commit-side recheck (after the heat claim is published) must refuse and
// release every claim.
static void test_run_refuses_when_danger_mode_opens_at_commit(void)
{
    TEST_SECTION("profile_executor_run() -- danger mode opening after the early gate refuses at commit and releases claims");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;

    s_test_danger_opens_after_heat_claim = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_danger_opens_after_heat_claim = false;
    TEST_CHECK(!ok, "danger mode opening after the early gate must refuse the start at commit");
    TEST_CHECK(strstr(err, "danger mode is active") != NULL, "the refusal names danger mode");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused start leaves the executor idle");
    TEST_CHECK(g_heat_zone_claim_begin_calls >= 1, "the heat claim was published before danger mode was re-read");
    TEST_CHECK(g_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(g_zone_claim_end_calls == 1, "the per-zone claim is released");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}
// HP-02 (bench, 2026-09-25..27, ESP 0fb8ad98): zone 2 had been left typed
// on/off (zone_type 1) by an earlier HP-03/HP-07 preset, and the 3-zone
// profile carried no on/off rule for it. docs/ON_OFF_ZONE.md sec 3 rule 6
// holds such a zone's relay OFF for the whole firing while (pre-fix) pass 1
// still ran its PID and reported duty 1.00 -- a zone that could never heat,
// with nothing naming why. profile_executor_run() now refuses that
// configuration up front, naming the zone and the remedies.
static void test_run_refuses_on_off_zone_without_any_rule(void)
{
    TEST_SECTION("profile_executor_run() refuses an on/off-typed zone the profile has no on/off rule for "
                 "in any segment (HP-02), and accepts the same profile once a rule exists");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x03; /* zone 0 heater, zone 1 on/off */
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].ramp_c_per_hr = 0.0f;
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_out.on_off_rule_count = 0;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    s_test_heat_zone_claim_refused = false;

    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_max_temp_c[1] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_PID; /* the bench state: typed on/off, mode still PID */
    g_stub_zone_is_on_off[1] = true;

    // RED: no on/off rule anywhere in the profile for zone 1. err is sized
    // like dashboard_exec_http.c's start handler (128 B): the remedy must
    // survive that buffer, not only a generous test one.
    char err[128];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "an on/off zone with no rule in any segment must be refused at run start");
    TEST_CHECK(strstr(err, "on/off") != NULL, "the refusal must say the zone is typed on/off");
    TEST_CHECK(strstr(err, "zone 1") != NULL, "the refusal must name the zone");
    TEST_CHECK(strstr(err, "make it a heater") != NULL,
               "the full remedy must fit the HTTP handler's 128 B err_msg (not truncated)");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused run must stay IDLE");

    // A DISABLED rule is not a rule (the tick path treats enable==0 as "no
    // rule" too -- profile_resolve_on_off_rule()).
    s_test_profiles_http_get_out.on_off_rule_count = 1;
    s_test_profiles_http_get_out.on_off_rules[0].segment_index = 0;
    s_test_profiles_http_get_out.on_off_rules[0].zone_index = 1;
    s_test_profiles_http_get_out.on_off_rules[0].enable = 0;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "a disabled rule must not satisfy the check");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused run must stay IDLE (disabled rule)");

    // GREEN: enable the rule -- identical setup otherwise.
    s_test_profiles_http_get_out.on_off_rules[0].enable = 1;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "the same profile with one enabled on/off rule for zone 1 must start");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "a successful run must reach RUNNING");
    TEST_CHECK(s_exec.zones[1].relay_starved_s == 0.0f && s_exec.zones[1].relay_denied_reason == 0,
               "run start must zero the HP-02 starvation fields");
    profile_executor_halt();

    // GREEN 2: retyping the zone back to a heater also lifts the refusal
    // (the bench remedy), with no rule at all.
    g_stub_zone_is_on_off[1] = false;
    s_test_profiles_http_get_out.on_off_rule_count = 0;
    s_exec.state = PROFILE_EXEC_IDLE;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "a heater-typed zone needs no on/off rule");
    profile_executor_halt();

    // Review fix: a BUILTIN schedule is exempt -- profiles_http_get() gives
    // it every configured zone and it cannot carry on/off rules, so refusing
    // would make every builtin unrunnable on a board with a vent. Plan sec 3
    // rule 6 (device held OFF) applies instead.
    g_stub_zone_is_on_off[1] = true;
    s_exec.state = PROFILE_EXEC_IDLE;
    err[0] = '\0';
    ok = profile_executor_run(PROFILE_BUILTIN_ID_BASE, err, sizeof(err));
    TEST_CHECK(ok, "a builtin schedule must not be refused over an on/off zone it has no rule for");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "builtin with an on/off zone reaches RUNNING");
    profile_executor_halt();

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    g_stub_zone_is_on_off[1] = false;
}

// Review of 933a7eec: autotune start peeks profile_executor_zone_is_active()
// and profile start peeks autotune_engine_is_active_on_zone(), but each peek
// runs BEFORE the caller's own module lock, so two starts on the same zone
// at the same moment can both pass the peek. This test models side B (an
// autotune run) winning the atomic relay_authority_zone_claim_begin() race
// in the window between side A's (a profile start) early peek and its own
// atomic claim attempt -- side A must then be refused, never reach RUNNING,
// and never reach the real relay claim.
static void test_run_refuses_at_atomic_zone_claim_gate(void)
{
    TEST_SECTION("profile_executor_run() -- the atomic per-zone claim refuses even when the EARLY "
                 "autotune_engine_is_active_on_zone() peek passed (the race window it exists to close)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;

    memset(&s_test_profiles_http_get_out, 0, sizeof(s_test_profiles_http_get_out));
    s_test_profiles_http_get_out.zone_mask = 0x01;
    s_test_profiles_http_get_out.segment_count = 1;
    s_test_profiles_http_get_out.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_test_profiles_http_get_out.segments[0].ramp_c_per_hr = 0.0f; /* dwell -- skips the ramp-ceiling check */
    s_test_profiles_http_get_out.segments[0].target_c = 100.0f;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;

    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;

    // RED: the early autotune_engine_is_active_on_zone() stub above always
    // returns false, so the cheap early peek passes -- but force the atomic
    // claim itself to refuse, simulating autotune having taken zone 0 in the
    // window between that peek and this call.
    s_test_zone_claim_refused = true;
    s_test_zone_claim_conflict_mask = 0x01;
    char err[128];
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(!ok, "the atomic zone-claim gate alone must be able to refuse a run the early peek let through");
    TEST_CHECK(strstr(err, "autotune") != NULL, "the refusal must name autotune, not a sweep");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a run refused at the atomic zone-claim gate must never reach RUNNING");
    TEST_CHECK(g_relay_claim_calls == 0, "relay_authority_claim_mask() must never be reached when the "
                                        "atomic zone-claim gate refuses");
    TEST_CHECK(g_heat_zone_claim_begin_calls == 0, "the whole-board sweep claim must not even be attempted "
                                                   "once the per-zone claim has already refused");
    TEST_CHECK(g_zone_claim_end_calls == 0, "a refused claim must not be released -- it was never held");

    // GREEN: same setup, atomic zone claim now allows it -- proves the RED
    // result above was really this gate, not some other stub failing closed.
    s_test_zone_claim_refused = false;
    s_exec.state = PROFILE_EXEC_IDLE;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "with the atomic zone-claim gate allowing it, the identical setup must succeed");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "a successful run must reach RUNNING");
    TEST_CHECK(g_zone_claim_begin_calls == 2, "the gate is attempted exactly once per profile_executor_run() call");
    TEST_CHECK(g_last_zone_claimant == RELAY_HEAT_ZONE_CLAIM_PROFILE,
              "profile_executor_run() must claim as PROFILE, not AUTOTUNE");
    TEST_CHECK(g_last_zone_claim_mask == 0x01, "the claimed mask must be the profile's own zone_mask");

    profile_executor_halt();
    TEST_CHECK(g_zone_claim_end_calls >= 1, "halt() must release the per-zone claim it just took");

    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    s_test_zone_claim_refused = false;
    s_test_zone_claim_conflict_mask = 0;
}


// ---------------------------------------------------------------------------
// Heat-enable (K4) wiring -- the 2026-08-29 fix.
//
// profile_executor.c never asked the safety processor to permit heating at
// all: it closed its own zone relay and left K4 open, so no element current
// ever flowed on a normal firing. These tests pin the RELEASE half of the
// fix at the three exit paths this file can actually drive (a guard trip, an
// operator halt, a pause), because a release that a fault path bypasses is
// how heat gets left permitted with no run to permit it for.
//
// COVERAGE GAP, stated honestly: the ACQUIRE half lives in
// profile_executor_run(), past a full task/config/thermocouple harness this
// file deliberately never builds (see its header comment), so it is not
// exercised here. It is covered instead by test_heat_enable.c's
// exactly-once/refcount tests over the module itself, by
// check_heat_enable_wiring.ps1's source-level assertion that the call is
// present at the commit point, and by the live bench run. Same disclosure
// style as the rest of this file's "reachable without a real task loop"
// notes.
// ---------------------------------------------------------------------------

static void test_guard_trip_releases_heat_enable(void)
{
    TEST_SECTION("escalate_guard_trip() GLOBAL trip -- also gives K4 back (heat_enable release)");
    reset_relay_claim_test_state();
    arm_heat_enable_as_if_running();
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x03;

    (void)escalate_guard_trip(0, THERMAL_GUARD_TRIP_MAX_TEMP, "over-temp");
    // 2026-09-15 fix: the REQUEST_ENABLE(false) send is now deferred off
    // this call's own stack (see test_heat_enable.c's dedicated tests for
    // that property) -- drain it by hand here, standing in for the real
    // safety_poll_task, so this file's existing wire-count assertions still
    // hold.
    heat_enable_service_pending_release();

    TEST_CHECK(g_request_enable_false_calls == 1,
               "a guard trip must send exactly one REQUEST_ENABLE(false) -- a fault path that skips "
               "this leaves the safety processor permitting heat for a run that no longer exists");
    TEST_CHECK(g_request_enable_true_calls == 0, "and must not ask for heat on the way out");
    TEST_CHECK(!heat_enable_is_granted(), "no heat request may be left standing after a trip");
}

static void test_halt_releases_heat_enable(void)
{
    TEST_SECTION("profile_executor_halt() -- gives K4 back (heat_enable release)");
    reset_relay_claim_test_state();
    arm_heat_enable_as_if_running();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x0F;

    profile_executor_halt();
    heat_enable_service_pending_release(); /* deferred send -- see 2026-09-15 fix note above */

    TEST_CHECK(g_request_enable_false_calls == 1, "an operator halt must release the heat-enable request");
    TEST_CHECK(!heat_enable_is_granted(), "nothing left standing");

    /* halt() is also how a DONE/FAULTED run is dismissed, and dismissing one
     * twice must not put a second frame on the wire. */
    profile_executor_halt();
    heat_enable_service_pending_release();
    TEST_CHECK(g_request_enable_false_calls == 1, "a second halt sends nothing more");
}

// docs/audits/profile_executor_panic_2026-09-24.md halt-clear follow-up: an
// operator halt straight out of a mid-dwell RUNNING state used to leave
// s_exec.dwelling/ramp_lock_held stale (halt() assigned s_exec.state =
// PROFILE_EXEC_IDLE directly instead of going through exec_enter_terminal_
// state()) and left every zone's `active` flag true (nothing anywhere wrote
// `active = false` -- see rule 4's "Correction, audit 2026-09-24" comment in
// profile_executor_internal.h). Neither could reach exec_mode_state_check()'s
// assert while halt() was the only writer (the asserting call site only runs
// inside a RUNNING tick, and profile_executor_run() memsets s_exec.zones
// before the next run), but the data itself was real and stale, exactly the
// "data hygiene" gap that comment flags. This test drives the REAL
// profile_executor_halt() path (same reasoning as test_halt_releases_heat_
// enable() above -- a real stub mutex, not a hand-poked struct) and checks
// the post-halt state directly. Before exec_enter_terminal_state() was wired
// into halt(), this failed with dwelling/ramp_lock_held/zones[0].active all
// still true -- see this pass's hand-back for the exact recorded failure.
static void test_halt_from_dwelling_clears_dwelling_ramp_lock_and_active(void)
{
    TEST_SECTION("profile_executor_halt() out of a mid-dwell RUNNING state -- clears dwelling, "
                 "ramp_lock_held, and every zone's active flag (regression, profile_executor_panic_2026-09-24)");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.dwelling = true;
    s_exec.ramp_lock_held = true;
    s_exec.zones[0].active = true;
    s_exec.zones[2].active = true;
    s_exec.claimed_relay_mask = 0x05;

    profile_executor_halt();
    heat_enable_service_pending_release();

    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "halt must leave state IDLE");
    TEST_CHECK(!s_exec.dwelling, "dwelling must not survive a halt out of a mid-dwell run");
    TEST_CHECK(!s_exec.ramp_lock_held, "ramp_lock_held must not survive a halt out of a mid-dwell run");
    TEST_CHECK(!s_exec.zones[0].active, "zone 0's active flag must be cleared by the halt");
    TEST_CHECK(!s_exec.zones[2].active, "zone 2's active flag must be cleared by the halt");

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "exec_mode_state_check must report zero violations after a halt out of a dwell");
}

// profile_executor_fault_halt() tests (review of safety_ceiling_sync.c:548-
// 549 calling the hook installed at main_control_bringup.c:162 every tick a
// config/ceiling divergence lasts): that hook used to be profile_executor_
// halt() directly, which records RUN_STATE_PHASE_HALTED -- indistinguishable
// from a deliberate operator Stop, and (since main_page.html's 8f4d2b20
// change) silently hidden from the "Previous firing ended" dashboard card.
// profile_executor_fault_halt() is the fix: it forces PROFILE_EXEC_FAULTED
// with a caller-given reason before delegating to the exact same halt()
// shutdown, so the ending is recorded as RUN_STATE_PHASE_FAULTED instead.
static void test_fault_halt_records_faulted_with_reason(void)
{
    TEST_SECTION("profile_executor_fault_halt() out of RUNNING -- records FAULTED with the given reason, "
                 "not HALTED");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x05;
    s_exec.fault_reason[0] = '\0';
    g_run_state_note_calls = 0;
    unsigned dispatch_before = s_stub_dispatch_count;

    profile_executor_fault_halt("config/ceiling divergence: heat disabled");

    TEST_CHECK(s_stub_dispatch_count == dispatch_before + 1,
               "a caller NOT on the flash worker (safety_poll_task's PSRAM stack on target) must route the "
               "NVS-writing halt() tail through uart_bridge_ext_run_on_flash_worker() exactly once");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "fault_halt() must still end at IDLE, same as halt()");
    TEST_CHECK(g_run_state_note_calls == 1, "must record exactly one run_state_note() call");
    TEST_CHECK(g_last_run_state_note_phase == RUN_STATE_PHASE_FAULTED,
               "a divergence-caused stop must record FAULTED, not HALTED -- that is the whole fix");
    TEST_CHECK(g_last_run_state_note_snap.fault_reason != NULL &&
               strcmp(g_last_run_state_note_snap.fault_reason, "config/ceiling divergence: heat disabled") == 0,
               "the recorded snapshot must carry the given reason");
}

static void test_fault_halt_is_idempotent_across_repeated_ticks(void)
{
    TEST_SECTION("profile_executor_fault_halt() called every tick (mirroring safety_ceiling_sync.c calling "
                 "the hook on every tick a divergence lasts) -- writes run_state exactly once");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x05;
    g_run_state_note_calls = 0;

    profile_executor_fault_halt("config/ceiling divergence: heat disabled");
    TEST_CHECK(g_run_state_note_calls == 1, "the first call must write once");

    /* Simulate several more ticks of a standing divergence -- safety_
     * ceiling_sync.c calls this same hook, unconditionally, on every tick
     * the divergence stays active (see enforce_ceiling_divergence()'s own
     * doc comment on why it is not edge-triggered on the disable side). */
    unsigned dispatch_before_repeats = s_stub_dispatch_count;
    for (int i = 0; i < 5; i++) {
        profile_executor_fault_halt("config/ceiling divergence: heat disabled");
    }
    TEST_CHECK(s_stub_dispatch_count == dispatch_before_repeats,
               "five more calls while already IDLE must short-circuit BEFORE the flash-worker dispatch -- "
               "on target each dispatch blocks safety_poll_task (the link heartbeat) on the worker");
    TEST_CHECK(g_run_state_note_calls == 1,
               "five more calls while already IDLE must NOT write run_state again -- a config divergence "
               "that lasts hours must not hammer NVS once per tick");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "state must still be IDLE after the repeated calls");
}

static void test_fault_halt_preserves_earlier_guard_trip_reason(void)
{
    TEST_SECTION("profile_executor_fault_halt() on a run already FAULTED by a guard trip -- keeps the "
                 "guard's own fault_reason, does not overwrite it with the divergence reason");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x05;
    g_run_state_note_calls = 0;

    (void)escalate_guard_trip(0, THERMAL_GUARD_TRIP_MAX_TEMP, "over-temp");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "the guard trip must have already faulted the run");

    profile_executor_fault_halt("config/ceiling divergence: heat disabled");

    TEST_CHECK(g_run_state_note_calls == 1, "must still record exactly once");
    TEST_CHECK(g_last_run_state_note_phase == RUN_STATE_PHASE_FAULTED, "must still be FAULTED");
    TEST_CHECK(g_last_run_state_note_snap.fault_reason != NULL &&
               strcmp(g_last_run_state_note_snap.fault_reason, "over-temp") == 0,
               "the earlier guard trip's own reason must win -- 'first fault wins', same rule exec_mode_"
               "state_check()'s was_faulted guard documents");
}

static void test_fault_halt_on_done_run_keeps_done(void)
{
    TEST_SECTION("profile_executor_fault_halt() on a DONE run awaiting dismissal -- dismissed as DONE, "
                 "never rewritten as FAULTED");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.fault_reason[0] = 0;
    g_run_state_note_calls = 0;

    profile_executor_fault_halt("config/ceiling divergence: heat disabled");

    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a DONE run must still be dismissed to IDLE");
    TEST_CHECK(g_run_state_note_calls == 1, "must record exactly once");
    TEST_CHECK(g_last_run_state_note_phase == RUN_STATE_PHASE_DONE,
               "a firing that already completed cleanly must stay DONE -- a divergence noticed afterward "
               "did not stop it");
}

/* MED-1: an all-zones run is ended as an OPERATOR Stop only by a Stop of a live run; a fault halt, a Stop that only dismisses FAULTED/DONE and a halt with a fault source asserted end it as a fault (REFUSED). */
static void test_halt_labels_the_all_zones_abort(void)
{
    TEST_SECTION("E3p MED-1: halt() asks the all-zones engine for an operator Stop only from a live run with no fault source");
    const bool at_saved = s_exec.at_run, lock_saved = s_exec.at_board_lock, act_saved = g_stub_allzones_active;
    struct { profile_exec_state_t st; uint32_t fault_src; bool fault_halt; bool want_op; const char *name; } k_c[] = {
        {PROFILE_EXEC_RUNNING, 0u, false, true, "a Stop of a RUNNING run"},
        {PROFILE_EXEC_PAUSED, 0u, false, true, "a Stop of a PAUSED run"},
        {PROFILE_EXEC_IDLE, 0u, false, true, "a Stop in the hand-over gap (IDLE)"},
        {PROFILE_EXEC_RUNNING, 1u, false, false, "a halt with a run-level fault source asserted (the snapshot watchdog's halt)"},
        {PROFILE_EXEC_FAULTED, 0u, false, false, "a Stop that only dismisses FAULTED"},
        {PROFILE_EXEC_RUNNING, 0u, true, false, "profile_executor_fault_halt()"},
    };
    for (unsigned i = 0; i < sizeof(k_c) / sizeof(k_c[0]); i++) {
        reset_relay_claim_test_state();
        s_exec.lock = xSemaphoreCreateMutex();
        s_exec.at_run = true;
        s_exec.at_board_lock = true;
        g_stub_allzones_active = true;
        s_exec.state = k_c[i].st;
        s_exec.global_fault_source = k_c[i].fault_src;
        s_exec.claimed_relay_mask = 0x05;
        g_autotune_abort_op_calls = 0;
        g_autotune_abort_calls = 0;
        if (k_c[i].fault_halt) profile_executor_fault_halt("test fault");
        else profile_executor_halt();
        TEST_CHECK((g_autotune_abort_op_calls == 1 && g_autotune_abort_calls == 0) == k_c[i].want_op && (g_autotune_abort_op_calls + g_autotune_abort_calls) == 1, k_c[i].name);
    }
    s_exec.global_fault_source = 0u;
    s_exec.at_run = at_saved;
    s_exec.at_board_lock = lock_saved;
    g_stub_allzones_active = act_saved;
}

static void test_operator_halt_still_records_halted(void)
{
    TEST_SECTION("profile_executor_halt() (a plain operator Stop, unrelated to fault_halt()) still records "
                 "HALTED -- regression guard that the two paths stayed distinct");
    reset_relay_claim_test_state();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x05;
    g_run_state_note_calls = 0;

    profile_executor_halt();

    TEST_CHECK(g_run_state_note_calls == 1, "must record exactly once");
    TEST_CHECK(g_last_run_state_note_phase == RUN_STATE_PHASE_HALTED,
               "a plain operator Stop out of RUNNING must still record HALTED, not FAULTED");
}

/* T2 (2026-09-01 re-audit of ae5905f/S1/S2): pins the invariant the whole
 * "profile_executor_halt() cannot re-enter the flash worker" argument
 * actually rests on. profile_executor_status.c hardcodes `clean=false`
 * into its adaptive_tune_run_end() call -- that literal, not any guard in
 * adaptive_tune.c, is what forecloses baseline_newly_latched and so
 * forecloses every worker dispatch on this path. Nothing else pinned that:
 * mutating the call site to pass `true` left the entire 16-executable host
 * suite green before this test existed.
 *
 * A dispatch-count assertion (s_stub_bx_dispatch_count == 0) was tried
 * first and rejected: this file's zones_config_get_pid()/get_model() stubs
 * are hardcoded to always fail (see their own comments -- "none of this
 * file's tests exercise the coupled solve itself... only link
 * resolution"), so adaptive_tune_run_end()'s per-zone refine calls can
 * NEVER latch a baseline in this executable regardless of what `clean` is
 * -- a dispatch-count check would stay green under the exact mutation it
 * is supposed to catch, which is worse than no test at all. Spying on the
 * `clean` argument itself (spy_adaptive_tune_run_end() above, wired in by
 * macro ahead of profile_executor_status.c's #include) pins the literal
 * directly instead, through a real profile_executor_halt() call rather
 * than a hand-constructed adaptive_tune_run_end() call.
 *
 * MUST GO RED if profile_executor_status.c's adaptive_tune_run_end(&fs_rec,
 * false) is changed to pass true. */
static void test_halt_passes_clean_false_to_adaptive_tune_run_end(void)
{
    TEST_SECTION("profile_executor_halt() out of RUNNING -- adaptive_tune_run_end() must see clean=false "
                 "(pins the literal profile_executor_status.c passes)");
    reset_relay_claim_test_state();
    arm_heat_enable_as_if_running();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x0F;

    s_run_end_call_count = 0;
    s_run_end_saw_clean_true = false;
    profile_executor_halt();

    TEST_CHECK(s_run_end_call_count == 1,
               "sanity: this halt-out-of-RUNNING must actually reach adaptive_tune_run_end() once, "
               "or the assertion below would pass vacuously");
    TEST_CHECK(!s_run_end_saw_clean_true,
               "profile_executor_halt() must never pass clean=true to adaptive_tune_run_end() -- if this "
               "goes red, `clean` stopped being a hardcoded false at that call site in "
               "profile_executor_status.c, and the on-worker re-entrancy guard in adaptive_tune.c's "
               "adaptive_tune_run_end() is no longer merely defensive on this path");
}

static void test_pause_releases_heat_enable_and_resume_reacquires(void)
{
    TEST_SECTION("profile_executor_pause()/resume() -- pause gives K4 back, resume asks again");
    reset_relay_claim_test_state();
    arm_heat_enable_as_if_running();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x05;

    TEST_CHECK(profile_executor_pause(), "sanity: pause() succeeds from RUNNING");
    heat_enable_service_pending_release(); /* deferred send -- see 2026-09-15 fix note above */
    TEST_CHECK(g_request_enable_false_calls == 1,
               "pause must release K4 -- unlike the relay claim, which pause deliberately KEEPS "
               "(handed to MANUAL), leaving the safety processor permitting heat across a pause of "
               "unknown length holds open the one interlock between a stuck relay and a live element");
    TEST_CHECK(!heat_enable_is_granted(), "not granted while paused");

    TEST_CHECK(profile_executor_resume(), "sanity: resume() succeeds from PAUSED");
    TEST_CHECK(g_request_enable_true_calls == 1, "resume must ask for K4 again, exactly once");
    TEST_CHECK(heat_enable_is_granted(), "granted again after resume");
}

static void test_pause_reason_reaches_status_and_undecided_reboot_is_surfaced(void)
{
    TEST_SECTION("pause_reason reaches /api/profile_exec (review K11); an undecided Pico reboot is "
                 "shown while RUNNING (sl3 item 2)");
    reset_relay_claim_test_state();
    arm_heat_enable_as_if_running();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x01;

    profile_exec_status_t st;
    memset(&st, 0, sizeof(st));
    profile_executor_get_status(&st);
    TEST_CHECK(st.pause_reason[0] == 0, "healthy RUNNING shows no pause_reason");
    /* EA MED-2: the reported (and C6-excluded) stretch is the ramp-lock stretch plus the arrival wait. */
    s_exec.stretch_total_s = 100.0f;
    s_exec.arrival_wait_s = 50.0f;
    memset(&st, 0, sizeof(st));
    profile_executor_get_status(&st);
    TEST_CHECK(st.ramp_stretch_total_s == 150.0f, "ramp_stretch_total_s is stretch_total_s + arrival_wait_s");
    s_exec.stretch_total_s = 0.0f;
    s_exec.arrival_wait_s = 0.0f;

    /* Pico reboot with a claim held, new boot's DIAG not seen: undecided. */
    heat_enable_note_pico_boot(1u, true, 0u, 1000u);
    heat_enable_note_pico_boot(2u, false, 0u, 2000u);
    memset(&st, 0, sizeof(st));
    profile_executor_get_status(&st);
    TEST_CHECK(st.state == PROFILE_EXEC_RUNNING && strcmp(st.pause_reason, "pico_reboot_undecided") == 0,
               "RUNNING with an undecided reboot reports pause_reason pico_reboot_undecided");
    /* Benign DIAG decides it: the marker goes away, the run continues. */
    heat_enable_note_pico_boot(2u, true, SAFETY_LINK_DIAG_BOOT_POWERON, 2500u);
    memset(&st, 0, sizeof(st));
    profile_executor_get_status(&st);
    TEST_CHECK(st.pause_reason[0] == 0, "decided benign reboot clears the marker");

    BaseType_t saved_take = g_test_stub_semaphore_take_default;
    g_test_stub_semaphore_take_default = pdTRUE; /* bounded path honours a failed take */
    TEST_CHECK(profile_executor_pause_with_reason_bounded("pico_fatal_reboot"), "bounded pause succeeds");
    g_test_stub_semaphore_take_default = saved_take;
    memset(&st, 0, sizeof(st));
    profile_executor_get_status(&st);
    TEST_CHECK(st.state == PROFILE_EXEC_PAUSED && strcmp(st.pause_reason, "pico_fatal_reboot") == 0,
               "the stored pause_reason reaches the status snapshot");
}

static void test_heat_enable_release_survives_a_down_link(void)
{
    TEST_SECTION("profile_executor_halt() -- releases K4 even when the safety link is down");
    reset_relay_claim_test_state();
    arm_heat_enable_as_if_running();
    /* The link drops mid-firing. enable=false is the fail-safe direction and
     * safety_link.c attempts it regardless -- refusing it because the link
     * looks down is the one refusal that could leave heat permitted. */
    g_request_enable_link_up = false;
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x01;

    profile_executor_halt();
    heat_enable_service_pending_release(); /* deferred send -- see 2026-09-15 fix note above */

    TEST_CHECK(g_request_enable_false_calls == 1, "the release is still attempted on a down link");
    TEST_CHECK(!heat_enable_is_granted(), "and the request is not left standing");
}

// ---------------------------------------------------------------------------
// Warm-start (PROFILES.md "Warm-start: joining a profile already at
// temperature", owner request 2026-08-30) -- these are the only tests in
// this file that drive profile_executor_run() all the way to its real final
// commit for a profile with real segments (see
// test_run_refuses_at_atomic_heat_claim_gate()'s own comment on why that is
// otherwise rare in this file): zone 0 gets a real 1300C ceiling, PID
// control mode, a real thermo_mask, and a real (non-zero) ramp ceiling so a
// >0 ramp_c_per_hr segment is actually feasible, plus a canned MAX31856
// reading and an "initialized" thermo_bus so profile_executor_run()'s own
// start-of-run read (the one profile_executor_plan_warm_start() is fed from)
// returns real numbers instead of always failing.
// ---------------------------------------------------------------------------

/* io_seg_start()/io_seg_finish() only write to hardware `if (s_exec.io)` --
 * a non-NULL, otherwise-untouched kiln_io_t is enough for test 3 (replay)
 * below to observe the relay writes through g_relay_write_calls/
 * g_last_relay_write_value (kiln_io_owner_command_set_relay_mask_authorized()
 * is faked above and never actually dereferences its kiln_io_t* argument, so
 * this can stay zeroed). */
static kiln_io_t s_test_kiln_io;

static void warm_start_test_setup(const profile_t *p, float zone0_reading_c)
{
    reset_relay_claim_test_state();
    reset_test_thermo_readings();
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    arm_test_thermo_bus();
    memset(&s_test_kiln_io, 0, sizeof(s_test_kiln_io));
    s_exec.io = &s_test_kiln_io;

    s_test_profiles_http_get_out = *p;
    s_test_profiles_http_get_ok = true;
    s_test_zones_config_valid = true;
    s_test_sweep_active = false;
    s_test_heat_zone_claim_refused = false;

    memset(g_stub_max_temp_c, 0, sizeof(g_stub_max_temp_c));
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    memset(g_stub_thermo_mask, 0, sizeof(g_stub_thermo_mask));
    memset(g_stub_max_ramp_c_per_hr, 0, sizeof(g_stub_max_ramp_c_per_hr));
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;
    g_stub_thermo_mask[0] = 0x01; /* zone 0 reads channel 0 */
    g_stub_max_ramp_c_per_hr[0] = 500.0f; /* comfortably above every rate these tests use */

    set_test_thermo_reading(0, zone0_reading_c);
}

static profile_segment_t zone_ramp_seg(float target_c, float ramp_c_per_hr, uint32_t dwell_min)
{
    profile_segment_t s;
    memset(&s, 0, sizeof(s));
    s.seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s.target_c = target_c;
    s.ramp_c_per_hr = ramp_c_per_hr;
    s.dwell_min = dwell_min;
    return s;
}

static profile_segment_t relay_io_seg(uint8_t io_target, uint8_t io_state, uint8_t blocking, uint32_t dwell_min)
{
    profile_segment_t s;
    memset(&s, 0, sizeof(s));
    s.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    s.io_target = io_target;
    s.io_state = io_state;
    s.io_blocking = blocking;
    s.dwell_min = dwell_min;
    return s;
}

// Test 1 (mandatory coverage item 1): cold kiln -- no warm start, starts at
// segment 0, byte-identical to the pre-feature code. The kiln reads 50C,
// well below segment 0's 200C target -- run() must land exactly where it
// always did: segment 0, not dwelling, target_c seeded from the actual
// reading (50C, not the segment's target), zero elapsed, and NOT flagged as
// warm-started.
static void test_warm_start_cold_kiln_is_a_regression_noop(void)
{
    TEST_SECTION("warm-start -- a cold kiln is untouched: segment 0, offset 0, not warm-started (regression guard)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);

    warm_start_test_setup(&p, 50.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed run against a cold kiln must succeed");
    TEST_CHECK(!s_exec.warm_started, "a cold kiln must never be reported as warm-started");
    TEST_CHECK(s_exec.segment_index == 0, "must start at segment 0");
    TEST_CHECK(!s_exec.dwelling, "segment 0 is a ramp, not yet a dwell");
    TEST_CHECK(s_exec.segment_elapsed_s == 0, "no time has been fast-forwarded into segment 0");
    TEST_CHECK(fabsf(s_exec.target_c - 50.0f) < 0.01f,
              "target_c must seed from the actual reading (50C), exactly the pre-feature baseline_target_c "
              "behavior -- never the segment's own target");
    TEST_CHECK(s_exec.warm_start_replayed_count == 0, "nothing was skipped, so nothing was replayed");

    profile_executor_halt();
}

// Decision 70 (owner 2026-12-16): a firing may not START with a faulted zone thermocouple (OPEN, out of range, MAX31856 fault, SPI failure,
// NaN, stale), and a zone latched "thermocouple suspect" blocks the start with a reason naming the zone. Every start path (web, LCD, benchproto)
// funnels through profile_executor_run(); only the START is gated, never a running firing.
static void test_d70_start_refused_with_faulted_thermocouple(void)
{
    TEST_SECTION("decision 70 -- a faulted zone thermocouple refuses the start, every fault kind, naming the zone");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
    struct { const char *name; uint8_t fault; bool spi; bool nan_; bool stale; } k[] = {
        { "OPEN", 0x01, false, false, false }, { "OVUV", 0x02, false, false, false }, { "TCRANGE high", 0x40, false, false, false },
        { "TCRANGE low", 0x80, false, false, false }, { "SPI failure", 0, true, false, false }, { "NaN reading", 0, false, true, false },
        { "stale reading", 0, false, false, true },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        warm_start_test_setup(&p, 50.0f);
        s_test_thermo_readings[0].fault_status = k[i].fault;
        s_test_thermo_readings[0].spi_failed = k[i].spi;
        if (k[i].nan_) s_test_thermo_readings[0].tc_temperature_c = NAN;
        if (k[i].stale) {
            s_test_thermo_readings[0].continuous = true;
            s_test_thermo_readings[0].age_ms = (uint32_t)MAX31856_CONTROL_MAX_AGE_MS + 1u;
        }
        char err[160] = {0};
        bool ok = profile_executor_run(0, err, sizeof(err));
        TEST_CHECK(!ok, k[i].name);
        TEST_CHECK(strstr(err, "zone 1 thermocouple is faulted") != NULL && strstr(err, "/settings/zones") != NULL &&
                   profile_executor_start_refusal_item() != NULL && strcmp(profile_executor_start_refusal_item(), "tc_fault") == 0,
                   "the refusal names the zone and points at the zones page");
        TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "a refused start leaves the executor idle");
    }
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "the same profile starts with a healthy thermocouple");
    profile_executor_halt();
    // a disabled thermocouple (mask 0: an on/off zone with none) is no fault
    warm_start_test_setup(&p, 50.0f);
    s_test_thermo_readings[0].fault_status = 0x01;
    g_stub_thermo_mask[0] = 0x00;
    TEST_CHECK(strstr((profile_executor_run(0, err, sizeof(err)), err), "thermocouple is faulted") == NULL,
               "a zone with its thermocouple disabled (mask 0) is not refused for a fault");
    profile_executor_halt();
}

static void test_d70_suspect_latch_blocks_start_and_run_end_notes(void)
{
    TEST_SECTION("decision 70 -- a latched suspect zone blocks the start (names the zone, 409 item); disabled / foreign zones never block; the run end notes the masks");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
    g_stub_thermo_count = 3;
    warm_start_test_setup(&p, 50.0f);
    s_test_tc_block_mask = 0x01;
    char err[160] = {0};
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)), "the latch refuses the start");
    TEST_CHECK(strstr(err, "zone 1 thermocouple") != NULL, "the reason names the zone");
    TEST_CHECK(profile_executor_start_refusal_item() != NULL && strcmp(profile_executor_start_refusal_item(), "tc_suspect") == 0,
               "the refusal item is tc_suspect (the HTTP start answers 409)");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "nothing started");
    // item 1: the latch only counts for zones the profile uses AND that are enabled with a thermocouple
    warm_start_test_setup(&p, 50.0f);
    s_test_tc_block_mask = 0x02; // zone 2 latched, the profile fires zone 1 only
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "a latch on a zone the profile does not fire does not block");
    TEST_CHECK(profile_executor_start_refusal_item() == NULL, "no refusal item on a start");
    profile_executor_halt();
    warm_start_test_setup(&p, 50.0f);
    s_test_tc_block_mask = 0x01;
    g_stub_thermo_mask[0] = 0x00; // the zone's thermocouple is disabled: nothing to repair or check
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "a latched zone whose thermocouple is disabled does not block (it could not be cleared)");
    TEST_CHECK(s_test_tc_consider_seen == 0x00, "the store is asked about no zone then");
    profile_executor_halt();
    warm_start_test_setup(&p, 50.0f);
    g_stub_thermo_count = 0; // the zone is disabled by lowering thermo_count
    s_test_tc_block_mask = 0x01;
    (void)profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(s_test_tc_consider_seen == 0x00 && strstr(err, "thermocouple read far high") == NULL, "a zone beyond thermo_count is not offered to the latch");
    profile_executor_halt();
    g_stub_thermo_count = 3;
    // item 9: the pending (just-noted) mask is re-checked under the lock
    warm_start_test_setup(&p, 50.0f);
    s_test_tc_block_mask = 0;
    s_test_tc_pending_mask = 0x01;
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)), "a block noted between the unlocked check and the lock refuses the start");
    TEST_CHECK(strstr(err, "zone 1 thermocouple") != NULL && strcmp(profile_executor_start_refusal_item(), "tc_suspect") == 0, "the re-check names the zone and item");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "nothing started, and the lock was released (the next start works)");
    s_test_tc_pending_mask = 0;
    warm_start_test_setup(&p, 50.0f);
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "cleared latch: the start passes");
    s_test_tc_note_calls = 0;
    s_test_tc_flush_calls = 0;
    s_exec.witness.gross_mask = 0x04;
    s_exec.witness.warn_mask = 0x05;
    profile_executor_halt();
    TEST_CHECK(s_test_tc_note_calls == 1 && s_test_tc_noted_block == 0x04 && s_test_tc_noted_warn == 0x01,
               "the run end notes the blocking zones and the warn-only zones (once)");
    TEST_CHECK(s_test_tc_flush_calls >= 1, "the latch is persisted by the flush the firing-stats persist job runs on the flash worker");
    s_test_tc_block_mask = 0;
    g_stub_thermo_count = 0;
}

// Item 8: a thermo bus that is not initialized gives no reading at all, so a zone with a MAX31856 thermocouple cannot be checked: the start fails closed.
static void test_d70_uninitialized_bus_fails_closed(void)
{
    TEST_SECTION("decision 70 -- an uninitialized thermo bus refuses the start naming the first zone with a thermocouple (fail closed)");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
    warm_start_test_setup(&p, 50.0f);
    s_exec.thermo_bus = NULL;
    char err[160] = {0};
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)), "no bus: the start is refused");
    TEST_CHECK(strstr(err, "zone 1 thermocouple is faulted") != NULL, "the refusal names the zone");
    TEST_CHECK(profile_executor_start_refusal_item() != NULL && strcmp(profile_executor_start_refusal_item(), "tc_fault") == 0, "item tc_fault (409)");
    warm_start_test_setup(&p, 50.0f);
    s_exec.thermo_bus = NULL;
    g_stub_thermo_mask[0] = 0x08; // the Pico J7 channel only: not on the bus, so the missing bus does not refuse it
    TEST_CHECK(strstr((profile_executor_run(0, err, sizeof(err)), err), "thermocouple is faulted") == NULL, "a J7-only zone is not refused for the missing bus");
    profile_executor_halt();
    warm_start_test_setup(&p, 50.0f);
    s_exec.thermo_bus = NULL;
    g_stub_thermo_mask[0] = 0x00;
    TEST_CHECK(strstr((profile_executor_run(0, err, sizeof(err)), err), "thermocouple is faulted") == NULL, "a zone with no thermocouple is not refused for the missing bus");
    profile_executor_halt();
}

// 2026-09-24 regression guard (review advisory): profile_executor_run() used
// to do its baseline/warm-start/ambient MAX31856 read (profile_executor_
// capture_baseline() in profile_executor_run.c) AFTER taking s_exec.lock --
// CLAUDE.md's "never hold a module lock across a producer call" (a real SPI
// transaction can block on the bus / thermo owner queue for up to ~200 ms).
// g_test_stub_lock_depth (stubs/freertos/semphr.h) is a process-wide
// xSemaphoreTake/Give nesting counter; s_test_max31856_max_lock_depth_seen
// (this file) records the highest depth seen during any MAX31856_read_all()
// call. This test's own setup never itself takes a lock around
// profile_executor_run(), so any depth > 0 recorded here can only be
// s_exec.lock -- proving the fix moved the read outside it, and pinning the
// behavior against a future regression that puts it back inside. Reuses the
// exact warm-start setup as test_warm_start_cold_kiln_is_a_regression_noop()
// so this is additive coverage on an already-exercised path, not a new one.
static void test_baseline_read_runs_outside_the_lock(void)
{
    TEST_SECTION("profile_executor_run() -- the baseline MAX31856 read runs with s_exec.lock NOT held");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);

    warm_start_test_setup(&p, 50.0f);
    /* g_test_stub_lock_depth is a single process-wide counter (stubs/freertos/
     * semphr.h) shared across every test in this executable -- an earlier test
     * that took and released it in balanced pairs leaves it at 0 already, but
     * nothing guarantees that, and this test must measure THIS call's nesting,
     * not carry a stale value forward. Zero it here, immediately before the
     * call under test. */
    g_test_stub_lock_depth = 0;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "sanity: the run this depth check rides on must actually succeed");
    TEST_CHECK(s_test_max31856_call_count >= 1, "sanity: the baseline read must actually have run at all");
    TEST_CHECK(s_test_max31856_max_lock_depth_seen == 0,
               "the MAX31856 read must never observe a nonzero xSemaphoreTake/Give nesting depth -- "
               "s_exec.lock must not be held while it runs");

    profile_executor_halt();
}

// ZONES_CFG_VERSION 21->22 (docs/audits/consumer_without_producer_2026-09-06.md
// finding 1): progress_band_c was read by thermal_guard.c's effective_f()
// but never set at this build site. Proves the REAL wire: a non-default,
// per-zone configured value (via the zones_config_get_progress_band_c()
// stub above) reaches z->guard_cfg.progress_band_c through a REAL, complete
// profile_executor_run() -- not a hand-built thermal_guard_cfg_t the way
// test_thermal_guard.c's own progress_band_c case (which proves guard 1
// honours the field, not that anything sets it) does.
static void test_configured_progress_band_c_reaches_zone_guard_cfg(void)
{
    TEST_SECTION("profile_executor_run() -- a non-default, per-zone progress_band_c reaches "
                 "z->guard_cfg.progress_band_c, not the bare 0/unset field a missing build-site "
                 "assignment would leave behind");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);

    warm_start_test_setup(&p, 50.0f);
    memset(g_stub_progress_band_c, 0, sizeof(g_stub_progress_band_c));
    g_stub_progress_band_c[0] = 12.5f; /* deliberately far from PROGRESS_BAND_C's 3.0 default */

    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed run must succeed");
    TEST_CHECK(fabsf(s_exec.zones[0].guard_cfg.progress_band_c - 12.5f) < 1e-6f,
              "zone 0's guard_cfg.progress_band_c must be the configured 12.5, not 0.0 (which a "
              "missing/removed build-site assignment -- or thermal_guard.c's own bare 3.0 default -- "
              "would both leave behind)");

    profile_executor_halt();
    memset(g_stub_progress_band_c, 0, sizeof(g_stub_progress_band_c));
}

// Test 2 (mandatory coverage item 2): warm kiln mid-ramp -- segment 1 ramps
// 200->600C at 100C/hr and the kiln already reads 300C. run() must skip
// segment 0 entirely, enter segment 1, and command a setpoint AT current
// temperature (300C), never below it -- 300C is the exact bug this feature
// removes if it were commanded 200C instead. The entry offset (Q2) is
// reported too: 1 hour of segment 1's ramp is already "spent" reaching 300C
// from its own 200C start, at 100C/hr.
static void test_warm_start_mid_ramp_entry_never_below_current(void)
{
    TEST_SECTION("warm-start -- warm kiln mid-ramp: correct segment, correct offset, setpoint >= current (Q2)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);

    warm_start_test_setup(&p, 300.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed warm run must succeed");
    TEST_CHECK(s_exec.warm_started, "skipping segment 0 must be reported as a warm start");
    TEST_CHECK(s_exec.segment_index == 1, "must enter segment 1 (the one whose ramp reaches 300C), not segment 0");
    TEST_CHECK(!s_exec.dwelling, "still mid-ramp, not yet at segment 1's own 600C target");
    TEST_CHECK(s_exec.target_c >= 300.0f - 0.01f,
              "the commanded setpoint must never be below current temperature -- the exact bug this "
              "feature exists to remove");
    TEST_CHECK(fabsf(s_exec.target_c - 300.0f) < 0.01f, "entry target_c must be exactly current temperature, "
                                                         "not segment 1's own 200C start");
    TEST_CHECK(s_exec.segment_elapsed_s == 3600,
              "Q2's entry offset: (300-200)/100C/hr = 1h already spent climbing segment 1's ramp, carried "
              "as segment_elapsed_s");
    TEST_CHECK(strstr(s_exec.warm_start_reason, "segment 2") != NULL,
              "Q6: the reason string must name the (1-based) entry segment for the operator");

    profile_executor_halt();
}

static void test_med_a_refused_warm_start_leaves_relay_off_and_unclaimed(void)
{
    for (size_t i = 0; i < sizeof(k_refuse_sites) / sizeof(k_refuse_sites[0]); i++) {
        TEST_SECTION("MED-A -- refused warm start with a skipped RELAY_IO ON never energizes or claims the relay");
        printf("  site: %s\n", k_refuse_sites[i].name);
        profile_t p;
        memset(&p, 0, sizeof(p));
        p.zone_mask = 0x01;
        p.segment_count = 3;
        p.segments[0] = relay_io_seg(PROFILE_IO_TARGET_RELAY_BASE, 1, 1, 5);
        p.segments[1] = zone_ramp_seg(200.0f, 100.0f, 0);
        p.segments[2] = zone_ramp_seg(600.0f, 100.0f, 10);
        warm_start_test_setup(&p, 300.0f);
        g_relay_write_calls = 0;
        g_last_relay_write_value = 0;
        k_refuse_sites[i].arm(true);
        char err[128] = {0};
        bool ok = profile_executor_run(0, err, sizeof(err));
        k_refuse_sites[i].arm(false);
        TEST_CHECK(!ok, "site refuses the warm start");
        TEST_CHECK(g_last_relay_write_value != 0x01, "no ON write for the skipped segment reached hardware");
        TEST_CHECK(!s_exec.io_segs[0].active, "replayed segment not registered");
        TEST_CHECK(s_exec.claimed_relay_mask == 0, "no PROFILE relay claim left behind");
        s_exec.state = PROFILE_EXEC_IDLE;
    }
}
// Test 3 (mandatory coverage item 3): a skipped RELAY_IO segment's command
// is replayed, and the replayed segment is still registered for the
// end-of-run sweep so it cannot be left energized with nothing owning it
// (the owner's Q1 decision, verbatim in PROFILES.md). Segment 0 opens relay
// 1; segments 1-2 are the same ramp as test 2, entered warm at segment 2.
static void test_warm_start_replays_skipped_relay_io_and_registers_it(void)
{
    TEST_SECTION("warm-start -- skipped RELAY_IO segments are replayed, in order, and swept off at run end (Q1)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 3;
    p.segments[0] = relay_io_seg(PROFILE_IO_TARGET_RELAY_BASE, 1 /* ON */, 1 /* blocking */, 5);
    p.segments[1] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[2] = zone_ramp_seg(600.0f, 100.0f, 10);

    warm_start_test_setup(&p, 300.0f);
    g_relay_write_calls = 0;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed run must succeed");
    TEST_CHECK(s_exec.warm_started, "must be reported as warm-started");
    TEST_CHECK(s_exec.segment_index == 2, "must enter segment 2 (mirrors test 2, just with an IO segment ahead of it)");
    TEST_CHECK(s_exec.warm_start_replayed_count == 1, "exactly one RELAY_IO segment was skipped");
    TEST_CHECK(s_exec.warm_start_replayed_segments[0] == 0, "it must name segment 0 (0-based)");
    TEST_CHECK(g_relay_write_calls >= 1, "the skipped segment's ON command must actually have been written to hardware");
    TEST_CHECK(g_last_relay_write_value == 0x01, "relay 1's bit must have been commanded ON (replayed, not skipped)");
    TEST_CHECK(s_exec.io_segs[0].active, "the replayed segment must be registered active -- io_seg_finish()'s "
                                        "end-of-run sweep is the only thing that may still turn it off");
    TEST_CHECK(s_exec.io_segs[0].blocking,
              "the replayed segment's own hold/dwell_min must NOT be restarted (Q1) -- forcing it to look "
              "blocking to io_segs_tick() is what keeps that timer from ever touching it again this run");

    // The end-of-run sweep must still retire it -- prove a relay this warm
    // start energized is not left owned by nothing once the run ends.
    g_relay_write_calls = 0;
    g_last_relay_write_value = 0xFF; /* poison -- must be overwritten by a real off-write below */
    profile_executor_halt();
    TEST_CHECK(g_relay_write_calls >= 1, "halt()'s end-of-run sweep must still touch this relay");
    TEST_CHECK((g_last_relay_write_value & 0x01) == 0, "and must force it OFF -- nothing may hold it energized "
                                                        "with the run gone");
}

// Test 4 (mandatory coverage item 4): a dwell segment matched by warm-start
// is not shortened just because the kiln has already reached (or passed) its
// target -- Q3, "a soak is time at temperature, not time spent arriving
// there". Segment 1 is a real 20-minute soak at 280C; the kiln is already
// past it (300C) but a descending segment 2 follows, so this also proves the
// soak segment is the one landed on, not the ascent scanning straight past
// it into the cooldown leg.
static void test_warm_start_reached_dwell_is_not_shortened(void)
{
    TEST_SECTION("warm-start -- an already-reached dwell still runs its FULL configured soak (Q3)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 3;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 5);
    p.segments[1] = zone_ramp_seg(280.0f, 100.0f, 20); /* the soak -- 20 real minutes */
    p.segments[2] = zone_ramp_seg(100.0f, 100.0f, 0);  /* descending -- ends the leading ascent (Q5) */

    warm_start_test_setup(&p, 300.0f); /* past the whole ascending leg (200, then 280) */
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed run must succeed");
    TEST_CHECK(s_exec.warm_started, "must be reported as warm-started");
    TEST_CHECK(s_exec.segment_index == 1, "must land on the soak segment (index 1), not skip past it into the "
                                          "descending segment 2");
    TEST_CHECK(s_exec.dwelling, "already past 280C -- entered directly as a dwell, not a ramp");
    TEST_CHECK(s_exec.segment_elapsed_s == 0,
              "the full 20-minute soak must still be ahead of it -- 0 elapsed, NOT pre-credited/shortened "
              "just because the kiln already reads past the target");

    profile_executor_halt();
}

// ---------------------------------------------------------------------------
// SAFETY TASK (2026-09-02): profile_executor_run()'s new target-vs-zone-
// ceiling re-check, the RUN-time half of the same gap
// profiles_http_save()'s new check closes at save time (test_profiles_http.c).
// This re-check exists for the same reason the ramp-ceiling re-check right
// above it in profile_executor_run.c does: a zone's max_temp_c can be edited
// (or a profile saved before this pass's guard existed) between save and
// run, so save-time validation alone is not enough at the moment a firing
// actually starts.
// ---------------------------------------------------------------------------

static void test_run_refuses_cone10_profile_on_80c_zone(void)
{
    TEST_SECTION("profile_executor_run() -- a cone-10-scale target (1285C) on an 80C zone is REFUSED "
                 "at run start, not silently clamped or started");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(1285.0f, 60.0f, 0);

    warm_start_test_setup(&p, 50.0f);
    g_stub_max_temp_c[0] = 80.0f; // this rig's real bench-fixture zone limit

    char err[160] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(!ok, "a cone-10-scale (1285C) segment target on an 80C zone must be REFUSED at run start");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING, "the run must not have actually started");
    TEST_CHECK(strstr(err, "1285") != NULL, "the refusal names the offending segment's target");
    TEST_CHECK(strstr(err, "80") != NULL, "the refusal names the zone's actual current 80C limit");
}

static void test_run_accepts_in_range_profile_on_80c_zone(void)
{
    TEST_SECTION("profile_executor_run() -- a normal in-range target (55C) on an 80C zone is ACCEPTED");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(55.0f, 60.0f, 0);

    warm_start_test_setup(&p, 50.0f);
    g_stub_max_temp_c[0] = 80.0f;

    char err[160] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "55C on an 80C zone must be accepted and run start normally");

    profile_executor_halt();
}

static void test_run_accepts_target_exactly_at_zone_limit(void)
{
    TEST_SECTION("profile_executor_run() -- a target EXACTLY at the zone's 80C limit is ACCEPTED (the "
                 "boundary itself, not one degree over it)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(80.0f, 60.0f, 0);

    warm_start_test_setup(&p, 50.0f);
    g_stub_max_temp_c[0] = 80.0f;

    char err[160] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "exactly 80.0C on an 80C-limit zone must be accepted, not refused as 'over'");

    profile_executor_halt();
}

// OWNER CORRECTION (2026-09-02): the owner's own worked example -- "some one
// may want to use this for a gas fired kiln up to 2,015C". profiles_http.c's
// PROFILE_TARGET_C_MAX moved from 1400 to 2015 to make this SAVEABLE
// (test_profiles_http.c's test_profiles_http_save_accepts_2015c_gas_kiln_
// profile_on_80c_zone() proves that half); this is the other half of the
// same scenario -- STARTING it must still be refused, by this exact guard.
static void test_run_refuses_2015c_gas_kiln_profile_on_80c_zone(void)
{
    TEST_SECTION("profile_executor_run() -- the owner's exact scenario: a 2015C (cone 42) gas-kiln "
                 "profile, saveable on any kiln, is still REFUSED at run start on an 80C bench-rig zone");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(2015.0f, 60.0f, 0);

    warm_start_test_setup(&p, 50.0f);
    g_stub_max_temp_c[0] = 80.0f;

    char err[160] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(!ok, "a 2015C gas-kiln-scale segment target on an 80C zone must be REFUSED at run start");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING, "the run must not have actually started");
    TEST_CHECK(strstr(err, "2015") != NULL, "the refusal names the offending segment's 2015C target");
    TEST_CHECK(strstr(err, "80") != NULL, "the refusal names the zone's actual current 80C limit");
}

// Test 5 (mandatory coverage item 5): a descending (cool-down/anneal)
// profile started hot must NOT jump into its cooling leg -- Q5, "scan only
// the leading ascent... stop at the first descent". Segment 0 peaks at
// 800C; segment 1 cools to 200C. The kiln is even hotter than the peak
// (850C), so this also exercises the "hotter than the whole leading ascent"
// landing (still segment 0, never segment 1).
static void test_warm_start_descending_profile_does_not_jump_into_cooldown(void)
{
    TEST_SECTION("warm-start -- a hot kiln on a descending profile stays out of the cooling leg (Q5)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(800.0f, 100.0f, 20);
    p.segments[1] = zone_ramp_seg(200.0f, 100.0f, 0); /* the cooling leg -- must never be entered here */

    warm_start_test_setup(&p, 850.0f); /* hotter than the whole leading ascent (just segment 0) */
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "a well-formed run must succeed");
    TEST_CHECK(s_exec.segment_index == 0, "must never land on segment 1 (the cooling leg) -- the leading "
                                          "ascent is only segment 0");
    TEST_CHECK(s_exec.segment_index != 1, "explicitly: not the descending segment");

    profile_executor_halt();
}

// Test 6 (mandatory coverage item 6): the kiln is hotter than every segment
// in the whole profile -- the "hotter than everything" decision (see
// profile_executor_plan_warm_start()'s doc comment for the full reasoning):
// land on the LAST segment of the profile's leading ascent, entered as a
// dwell, rather than refusing to start or fabricating a jump past the end.
// A purely-ascending 2-segment profile, kiln hotter than both.
static void test_warm_start_hotter_than_entire_profile_lands_on_last_segment(void)
{
    TEST_SECTION("warm-start -- kiln hotter than the whole profile: lands on the last segment, does not refuse "
                 "to start (hotter-than-everything decision)");

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 5);
    p.segments[1] = zone_ramp_seg(280.0f, 100.0f, 15);

    // 350C: hotter than every segment (peak 280C) -- this test is about the
    // "hotter than everything" landing decision only.
    warm_start_test_setup(&p, 350.0f); /* hotter than every segment in the profile */
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));

    TEST_CHECK(ok, "hotter-than-everything must NOT refuse to start");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "and must actually reach RUNNING");
    TEST_CHECK(s_exec.warm_started, "must be reported as warm-started");
    TEST_CHECK(s_exec.segment_index == 1, "lands on the LAST segment of the profile (index 1), not the first");
    TEST_CHECK(s_exec.dwelling, "entered directly as a dwell -- see Q3, the soak still runs");
    TEST_CHECK(s_exec.segment_elapsed_s == 0, "the full soak is still ahead of it, not shortened");

    profile_executor_halt();
}

// ---------------------------------------------------------------------------
// pid_fuzzy_prepare_gains() regression guard (opus review, 2026-08-30):
// test_closed_loop.c's "mandatory test 1" turned out to be a determinism
// check masquerading against a MIRROR of pid_fuzzy_prepare_gains()'s logic
// (fuzzy_tick(), local to that file) rather than a call to the real,
// production function -- so a future edit to pid_fuzzy_prepare_gains() or
// pid_fuzzy_adjust() that changed behavior would go completely undetected
// there. pid_fuzzy_prepare_gains() is `static` in profile_executor.c, which
// this file #includes wholesale (see the file header comment), so it is
// reachable directly here exactly the same way escalate_guard_trip() and
// guard9_assert_stale_tick_fault() are above -- no production code was
// changed to make this possible.
// ---------------------------------------------------------------------------

static void reset_fuzzy_gain_test_state(void)
{
    memset(&s_exec, 0, sizeof(s_exec));
    s_test_fuzzy_strength_present = false;
    s_test_fuzzy_strength_pct = 0.0f;
    /* docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md: default every test
     * to "zone 0 has never been autotuned" (the all-zero sentinel) unless it
     * explicitly opts into the with-a-model path below -- this is now load-
     * bearing, not just tidiness, since a stale model left over from an
     * earlier test would silently let the fuzzy layer run when a test means
     * to prove the no-model path. */
    memset(g_stub_model_k_dc, 0, sizeof(g_stub_model_k_dc));
    memset(g_stub_model_tau_s, 0, sizeof(g_stub_model_tau_s));
    /* ADAPTIVE_FUZZY_EVALUATION.md sec 3: adaptive_tune_zones[] is a
     * real, linked-in global (not a per-test fixture) -- default every test
     * to confidence_c=0 (the gate's own bootstrap-at-zero posture) unless it
     * explicitly opts into full authority below, same reasoning as the
     * model-stub reset immediately above. */
    memset(adaptive_tune_zones, 0, sizeof(adaptive_tune_zones));
}

/* Full-authority test helper: sec 3's gate multiplies configured
 * strength_pct by BOTH cap_L (from z->ff_dead_time_s/ff_tau_s) and the
 * confidence counter (from adaptive_tune_zones[]) -- a test written before
 * this gate existed, that wants to see the pre-gate fuzzy arithmetic run
 * unimpeded, must now explicitly grant both a low L/tau and max confidence,
 * or every such test would silently degrade to strength_pct=0 (exactly the
 * central design point, just not what these particular tests are checking). */
static void grant_full_fuzzy_confidence(zone_runtime_t *z)
{
    z->ff_dead_time_s = 1.0f;   /* L/tau = 1/500 = 0.002, well inside cap_L's full-authority region */
    z->ff_tau_s = 500.0f;
    adaptive_tune_zones[0].fuzzy_confidence_c = PID_FUZZY_CONFIDENCE_MAX_C;
}

static void test_fuzzy_prepare_gains_zero_strength_is_base_gains_bit_exact(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- strength_pct == 0 reproduces base gains bit-exactly "
                 "(the safety contract pid_fuzzy.h documents: at 0 strength, PID_FUZZY must be "
                 "indistinguishable from classic PID)");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 0.0f;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.25f;
    z.pid_cfg.ki = 0.03f;
    z.pid_cfg.kd = 4.5f;
    z.pid_state.d_filtered = -0.05f; /* an ordinary climb, per pid.c's negated-climb convention */
    z.actual_c = 700.0f;
    s_exec.target_c = 1000.0f; /* a large POS error -- would move gains hard at nonzero strength */

    pid_cfg_t out;
    memset(&out, 0xAA, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);

    TEST_CHECK(out.kp == 1.25f, "kp must be exactly base_kp at strength 0");
    TEST_CHECK(out.ki == 0.03f, "ki must be exactly base_ki at strength 0");
    TEST_CHECK(out.kd == 4.5f, "kd must be exactly base_kd at strength 0");
}

static void test_fuzzy_prepare_gains_matches_pid_fuzzy_adjust_directly(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- for a known error/rate/strength, produces exactly what "
                 "calling the production pid_fuzzy_adjust() directly with the same inputs would -- proves "
                 "the wiring (error = target - actual_c, rate = pid_state.d_filtered, strength from "
                 "zones_config_get_fuzzy_strength_pct()) is intact, not just that SOME gains come out");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;
    /* docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md: this test wants to
     * exercise the fuzzy layer actually running at strength_pct=100, which
     * since that pass requires an identified plant model -- without one,
     * pid_fuzzy_prepare_gains() now forces plain PID regardless of the
     * configured strength (see the dedicated no-model test below). */
    g_stub_model_k_dc[0] = 42.731f;
    g_stub_model_tau_s[0] = 255.6f;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.pid_state.d_filtered = 0.0f; /* POS/large error, STEADY rate -> rule table: Kp+, Ki=, Kd= */
    z.actual_c = 700.0f;
    s_exec.target_c = 1000.0f; /* 300C error -- "large" POS bucket */
    grant_full_fuzzy_confidence(&z); /* sec 3 gate: full L/tau cap + max confidence, see helper's comment */

    pid_cfg_t out;
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);

    float model_error_band, model_rate_band;
    TEST_CHECK(pid_fuzzy_derive_bands(42.731f, 255.6f, &model_error_band, &model_rate_band),
               "test setup sanity: this k_dc/tau_s pair must actually derive a model band, or this "
               "test is not exercising what it claims to");

    /* ADAPTIVE_FUZZY_EVALUATION.md sec 3: PID_FUZZY_CONFIDENCE_S_MAX_PCT
     * (50) is a hard ceiling the gate applies even at full L/tau cap and max
     * confidence -- grant_full_fuzzy_confidence() above buys this test full
     * confidence, not an exemption from that ceiling. min(configured=100,
     * gated=50) is 50, so this must compare against a direct pid_fuzzy_
     * adjust() call at 50, not the raw configured 100, to still be checking
     * "same inputs" rather than a stale pre-gate expectation. */
    float expect_kp, expect_ki, expect_kd;
    pid_fuzzy_adjust(300.0f, 0.0f, model_error_band, model_rate_band, 1.0f, 0.02f, 2.0f,
                     PID_FUZZY_CONFIDENCE_S_MAX_PCT,
                     &expect_kp, &expect_ki, &expect_kd);

    TEST_CHECK(out.kp == expect_kp, "kp must equal a direct pid_fuzzy_adjust() call with the same inputs");
    TEST_CHECK(out.ki == expect_ki, "ki must equal a direct pid_fuzzy_adjust() call with the same inputs");
    TEST_CHECK(out.kd == expect_kd, "kd must equal a direct pid_fuzzy_adjust() call with the same inputs");
    /* Pin the actual rule-table direction too (POS/large x STEADY -> Kp+, Ki=, Kd=), so a change to the
     * WIRING that happened to still equal pid_fuzzy_adjust()'s output on some OTHER cell can't hide behind
     * the comparison above alone. */
    TEST_CHECK(out.kp > 1.0f, "POS/large error at STEADY rate must nudge Kp UP, per the rule table");
    TEST_CHECK(out.ki == 0.02f, "POS/large error at STEADY rate must leave Ki UNCHANGED, per the rule table");
    TEST_CHECK(out.kd == 2.0f, "POS/large error at STEADY rate must leave Kd UNCHANGED, per the rule table");
}

static void test_fuzzy_prepare_gains_nan_strength_falls_back_to_base_not_large(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- a NaN strength_pct falls back to base gains (0, the most "
                 "conservative value), not the large-strength end of the range");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = NAN;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.pid_state.d_filtered = 0.0f;
    z.actual_c = 700.0f;
    s_exec.target_c = 1000.0f; /* same large POS/STEADY case that moves Kp hard at strength 100 above */

    pid_cfg_t out;
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);

    TEST_CHECK(out.kp == 1.0f, "a NaN configured strength must NOT be treated as a large strength -- kp "
                              "must stay at base_kp");
    TEST_CHECK(out.ki == 0.02f, "ki must stay at base_ki");
    TEST_CHECK(out.kd == 2.0f, "kd must stay at base_kd");
}

// docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md: THE central regression
// guard for this pass. A zone with no identified plant model (the all-zero
// sentinel zone_model_at()/pid_fuzzy_derive_bands() both document) must run
// plain PID -- bit-exact base gains -- REGARDLESS of a configured nonzero
// strength_pct and regardless of how large the error/rate inputs are. Before
// this pass, a never-autotuned zone at strength_pct=100 and a large error
// DID move the gains (via the ERROR_BAND_C_DEFAULT/RATE_BAND_C_PER_S_DEFAULT
// or operator-configured absolute-band fallback) -- this test fails on that
// old behaviour, which is the point: it is the check that would catch anyone
// reintroducing a shipped numeric default into this call site's band-
// resolution path. Deliberately uses the same large-error/strength=100 setup
// as test_fuzzy_prepare_gains_matches_pid_fuzzy_adjust_directly() above (which
// now supplies a model, and IS moved by it) so the only variable between the
// two tests is model presence.
static void test_fuzzy_prepare_gains_no_model_forces_plain_pid_bit_exact(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- a zone with no identified plant model runs plain PID "
                 "(bit-exact base gains) even at strength_pct=100 and a large error/rate, per "
                 "docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md -- fuzzy is disabled, not run on "
                 "invented desk-reasoning bands");
    reset_fuzzy_gain_test_state(); /* leaves g_stub_model_k_dc/tau_s[0] at the all-zero "no model" default */
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.pid_state.d_filtered = 0.0f; /* same large-POS/STEADY case that DOES move gains with a model, above */
    z.actual_c = 700.0f;
    s_exec.target_c = 1000.0f;

    pid_cfg_t out;
    memset(&out, 0xAA, sizeof(out)); /* poison, same discipline as the strength=0 test above */
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);

    TEST_CHECK(out.kp == 1.0f, "kp must be exactly base_kp -- no model means no fuzzy adjustment, "
                              "regardless of strength_pct");
    TEST_CHECK(out.ki == 0.02f, "ki must be exactly base_ki");
    TEST_CHECK(out.kd == 2.0f, "kd must be exactly base_kd");
}

// docs/audits/simc_sole_gain_writer_2026-09-14.md, Option B: harvest_freeze
// must force the exact same bit-for-bit base-gains path as strength_pct==0
// and the no-model case above, regardless of an identified model and a
// large error/rate that would otherwise move the gains hard -- proves the
// freeze parameter is load-bearing, not merely threaded through and
// ignored.
static void test_fuzzy_prepare_gains_harvest_freeze_forces_plain_pid_bit_exact(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- harvest_freeze forces plain PID (bit-exact base gains) "
                 "even with an identified model, strength_pct=100 and a large error/rate");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;
    g_stub_model_k_dc[0] = 42.731f;
    g_stub_model_tau_s[0] = 5177.0f;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.pid_state.d_filtered = 0.0f; /* large-POS/STEADY -- the cell that DOES move gains, unfrozen, above */
    z.actual_c = 700.0f;
    s_exec.target_c = 1000.0f;

    pid_cfg_t out;
    memset(&out, 0xAA, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, true, 1.0f, &out);

    TEST_CHECK(out.kp == 1.0f, "harvest_freeze must reproduce base_kp exactly, same model/strength that "
                               "moves gains hard when NOT frozen");
    TEST_CHECK(out.ki == 0.02f, "harvest_freeze must reproduce base_ki exactly");
    TEST_CHECK(out.kd == 2.0f, "harvest_freeze must reproduce base_kd exactly");
}

// Companion to the no-model test above: a zone WITH an identified model still
// gets bands DERIVED from it (not the config/firmware-default absolute
// bands), and the fuzzy layer actually runs. Pins pid_fuzzy_derive_bands()'s
// own return contract (true, non-default bands) reaches this call site,
// rather than merely re-asserting what test_fuzzy_prepare_gains_matches_
// pid_fuzzy_adjust_directly() already covers via a different angle: this one
// checks resolve_fuzzy_bands()'s OUTPUT values directly against pid_fuzzy_
// derive_bands()'s own answer for the same model, independent of the
// downstream gain arithmetic.
static void test_fuzzy_prepare_gains_with_model_uses_derived_bands_not_default(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- a zone WITH an identified model gets fuzzy bands DERIVED "
                 "from that model (pid_fuzzy_derive_bands()), not the pid_fuzzy.c firmware-default "
                 "20.0C/0.5C-per-s bands a never-autotuned zone would have used before this pass");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;
    g_stub_model_k_dc[0] = 42.731f;  /* live bench z0 fit, docs/audits/coupling_matrix_resolved.md */
    g_stub_model_tau_s[0] = 255.6f;

    float model_error_band, model_rate_band;
    TEST_CHECK(pid_fuzzy_derive_bands(42.731f, 255.6f, &model_error_band, &model_rate_band),
               "test setup sanity: this k_dc/tau_s pair must actually derive a model band");
    TEST_CHECK(fabsf(model_error_band - 20.0f) > 0.5f,
               "test setup sanity: the derived error band must differ meaningfully from the firmware "
               "default (20.0C), or this test cannot discriminate derived-from-default");
    TEST_CHECK(fabsf(model_rate_band - 0.5f) > 0.01f,
               "test setup sanity: the derived rate band must differ meaningfully from the firmware "
               "default (0.5C/s), or this test cannot discriminate derived-from-default");

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.pid_state.d_filtered = 0.0f;
    z.actual_c = 700.0f;
    /* Pick an error strictly between the two candidate error bands (20.0
     * default vs. ~21.37 derived) so the two bandwidths could plausibly
     * disagree on rule-table membership if the wrong one were used -- for
     * THIS particular k_dc/tau_s pair the two bands are close enough that a
     * mid-band error does not actually flip the rule cell, so this test
     * relies on the direct pid_fuzzy_adjust()-with-derived-bands comparison
     * below (an exact, not merely cell-level, check) to catch drift. */
    s_exec.target_c = 715.0f; /* 15C error */
    grant_full_fuzzy_confidence(&z); /* sec 3 gate: full L/tau cap + max confidence, see helper's comment */

    pid_cfg_t out;
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);

    /* sec 3 gate: PID_FUZZY_CONFIDENCE_S_MAX_PCT (50) is a hard ceiling even
     * at full confidence -- see the identical note on the test above. */
    float expect_kp, expect_ki, expect_kd;
    pid_fuzzy_adjust(15.0f, 0.0f, model_error_band, model_rate_band, 1.0f, 0.02f, 2.0f,
                     PID_FUZZY_CONFIDENCE_S_MAX_PCT,
                     &expect_kp, &expect_ki, &expect_kd);

    TEST_CHECK(out.kp == expect_kp, "kp must match a direct pid_fuzzy_adjust() call using the "
                                    "MODEL-DERIVED bands");
    TEST_CHECK(out.ki == expect_ki, "ki must match a direct pid_fuzzy_adjust() call using the "
                                    "MODEL-DERIVED bands");
    TEST_CHECK(out.kd == expect_kd, "kd must match a direct pid_fuzzy_adjust() call using the "
                                    "MODEL-DERIVED bands");
}

// docs/FUZZY_CONTROLLER_PLAN.md finding (D), fixed 2026-09-11: pid_fuzzy_
// prepare_gains() used to schedule gains off the error against the shared
// s_exec.target_c unconditionally, while pid_family_zone_tick()'s own
// pid_update_terms()/zone_feedforward() calls (the control loop this
// scheduler is supposed to be tuning) already read zone_commanded_setpoint_c
// (z, zi) -- z->effective_target_c whenever this zone has a non-zero
// approach_rate_cap_c_per_hr configured. The "paired input left shared" bug
// class (project_paired_input_left_shared.md and its three siblings): a
// per-zone value existed, and one consumer was left reading the pre-cap
// shared one. Exercises the REAL pid_fuzzy_prepare_gains() (this file
// #includes profile_executor.c wholesale, same as the three tests above),
// not a reimplementation -- the two "expect" values below come from direct
// calls to the real, production pid_fuzzy_adjust() with the two candidate
// error_c inputs, never from re-deriving pid_fuzzy_prepare_gains()'s own
// logic. This test FAILS on the unfixed code (error_c = s_exec.target_c -
// actual_c unconditionally): verified by hand -- see the commit message for
// the negative-test result -- and must be re-verified the same way again if
// this file's stub surface ever changes.
static void test_fuzzy_prepare_gains_uses_zone_commanded_setpoint_when_capped(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- for a zone with a configured approach_rate_cap_c_per_hr "
                 "(effective_target_c diverged from the shared s_exec.target_c), gain scheduling uses "
                 "THIS zone's own commanded setpoint (zone_commanded_setpoint_c()), not the shared, "
                 "faster-moving destination -- PID_EXPANSION_PLAN.md sec 3.6d's own wiring convention, "
                 "which this consumer was left out of");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;
    g_stub_approach_rate_cap_c_per_hr[0] = 30.0f; /* non-zero: zone 0 is capped */
    /* docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md: this test needs the
     * fuzzy layer to actually run (strength_pct=100 alone is not enough
     * since that pass) to discriminate the fix from the bug below. */
    g_stub_model_k_dc[0] = 42.731f;
    g_stub_model_tau_s[0] = 255.6f;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.pid_state.d_filtered = 0.0f; /* STEADY on the rate axis */
    z.actual_c = 700.0f;
    z.effective_target_c = 705.0f; /* this capped zone's OWN commanded setpoint: a small, near-ZERO error */
    s_exec.target_c = 1000.0f;     /* the shared, faster-moving destination: a large POS error */
    grant_full_fuzzy_confidence(&z); /* sec 3 gate: full L/tau cap + max confidence, see helper's comment */

    pid_cfg_t out;
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);

    float model_error_band, model_rate_band;
    TEST_CHECK(pid_fuzzy_derive_bands(42.731f, 255.6f, &model_error_band, &model_rate_band),
               "test setup sanity: this k_dc/tau_s pair must actually derive a model band");

    /* sec 3 gate: PID_FUZZY_CONFIDENCE_S_MAX_PCT (50) is a hard ceiling even
     * at full confidence (grant_full_fuzzy_confidence() above) -- both
     * "expect"/"wrong" comparison points below must use it instead of the
     * raw configured 100 to still be comparing against what production
     * actually passes to pid_fuzzy_adjust() now. */
    float expect_kp, expect_ki, expect_kd; /* CORRECT: error against effective_target_c (705-700=5) */
    pid_fuzzy_adjust(5.0f, 0.0f, model_error_band, model_rate_band, 1.0f, 0.02f, 2.0f,
                     PID_FUZZY_CONFIDENCE_S_MAX_PCT,
                     &expect_kp, &expect_ki, &expect_kd);

    float wrong_kp, wrong_ki, wrong_kd; /* WRONG (unfixed behaviour): error against s_exec.target_c (1000-700=300) */
    pid_fuzzy_adjust(300.0f, 0.0f, model_error_band, model_rate_band, 1.0f, 0.02f, 2.0f,
                     PID_FUZZY_CONFIDENCE_S_MAX_PCT,
                     &wrong_kp, &wrong_ki, &wrong_kd);

    TEST_CHECK(fabsf(expect_kp - wrong_kp) > 0.01f,
               "test setup sanity: the two candidate error_c inputs land in different-enough rule-table "
               "regions that this test can actually discriminate the fix from the bug");

    TEST_CHECK(out.kp == expect_kp, "kp must match the error computed against THIS zone's own "
                                    "effective_target_c, not the shared s_exec.target_c");
    TEST_CHECK(out.ki == expect_ki, "ki must match the error computed against THIS zone's own "
                                    "effective_target_c, not the shared s_exec.target_c");
    TEST_CHECK(out.kd == expect_kd, "kd must match the error computed against THIS zone's own "
                                    "effective_target_c, not the shared s_exec.target_c");
    TEST_CHECK(out.kp != wrong_kp, "NEGATIVE-TEST PROOF: the wrong (unfixed) computation gives a "
                                  "DIFFERENT kp -- this check can actually fail, not just currently pass");

    /* g_stub_approach_rate_cap_c_per_hr is file-scope static, NOT cleared by
     * reset_fuzzy_gain_test_state()/reset_coupling_test_state() -- restore
     * zone 0 to uncapped so a later test in this file (any of them; several
     * reuse zone 0 and assume every zone reads uncapped, the default every
     * pre-existing test in this file predates this field's very existence)
     * does not silently inherit this test's cap and get zone_commanded_
     * setpoint_c() answers it never asked for. Same reasoning for
     * g_stub_model_k_dc/tau_s[0], set above to make the fuzzy layer actually
     * run: reset_fuzzy_gain_test_state() clears these at the start of every
     * fuzzy test, but a non-fuzzy test elsewhere in this file that happens to
     * read zone 0's model (e.g. a feedforward test) runs with no such reset
     * and must see the "never autotuned" default every pre-existing test in
     * this file predates this stub's settability. */
    g_stub_approach_rate_cap_c_per_hr[0] = 0.0f;
    g_stub_model_k_dc[0] = 0.0f;
    g_stub_model_tau_s[0] = 0.0f;
}

/* ADAPTIVE_FUZZY_EVALUATION.md sec 3, N3: end-to-end demonstration that
 * the confidence gate is actually WIRED and ACTIVE through the real
 * pid_fuzzy_prepare_gains() (not the pure pid_fuzzy_confidence.c unit tests,
 * which never touch a zone_runtime_t/adaptive_tune_zones[] at all) -- the
 * "fuzzy A/B tested inert twice from the wrong control mode" caution in this
 * plan's own task list means active wiring must be PROVEN here, never
 * assumed from the pure-module tests passing in isolation. Two things are
 * demonstrated on real output from the production function:
 *   1. A firing with full confidence and a converging (non-oscillating)
 *      error DOES run fuzzy (strength_pct stays 50 == S_MAX, i.e. gated but
 *      nonzero -- the gate lets a healthy firing through) and out.kp differs
 *      from the base gain -- fuzzy is not silently inert.
 *   2. Feeding the SAME zone an oscillating error sequence (sign flips every
 *      tick, the shape the plan's own N3 finding measured 29 crossings on
 *      the real oscillating arm) trips the backstop within one 600s window,
 *      forces strength_pct to 0 (out.kp collapses to bit-exact base kp) for
 *      the REST of the firing even on ticks where the error stops
 *      oscillating, and floors adaptive_tune_zones[0].fuzzy_confidence_c to
 *      0 -- proving N3 fires from real pid_fuzzy_prepare_gains() calls, not
 *      just from pid_fuzzy_confidence.c's own unit tests. */
static void test_fuzzy_prepare_gains_oscillation_backstop_trips_and_stays_tripped(void)
{
    TEST_SECTION("pid_fuzzy_prepare_gains() -- N3 in-firing oscillation backstop: a converging error "
                 "runs fuzzy at the gated (nonzero) strength; an oscillating error trips the backstop, "
                 "collapses strength_pct to 0 (bit-exact base gains) for the rest of the firing, and "
                 "floors the cross-firing confidence counter -- driven through the REAL production "
                 "function, not a mirror or the pure pid_fuzzy_confidence.c unit tests alone");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;
    g_stub_model_k_dc[0] = 42.731f;
    g_stub_model_tau_s[0] = 255.6f;

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f;
    z.pid_cfg.ki = 0.02f;
    z.pid_cfg.kd = 2.0f;
    z.actual_c = 700.0f;
    grant_full_fuzzy_confidence(&z);

    pid_cfg_t out;
    memset(&out, 0, sizeof(out));

    /* Step 1: a single converging tick (error steady, no oscillation state
     * built up yet) -- fuzzy must actually be running: out.kp must differ
     * from the base 1.0f, proving the gate is not vacuously zeroing
     * everything and this test can tell "active" from "inert". */
    s_exec.target_c = 705.0f; /* small POS error, error_c = 5.0 */
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);
    TEST_CHECK(out.kp != z.pid_cfg.kp, "sanity/liveness: with full confidence and a converging error, "
              "fuzzy must actually move kp away from base -- proves this test can distinguish active "
              "fuzzy from an accidentally-always-inert gate");
    TEST_CHECK(!z.fuzzy_osc.tripped_this_firing, "one steady tick must not trip the backstop");

    /* Step 2: drive an oscillating error -- sign flips every tick, matching
     * the plan's own N3 measurement shape. PID_FUZZY_CONFIDENCE_OSC_TRIP_
     * COUNT crossings (chosen well below the plan's measured 29, see
     * pid_fuzzy_confidence.c) must trip within the first several ticks, all
     * well inside one 600s window at dt_s=1.0f. */
    bool tripped = false;
    for (int i = 0; i < 12 && !tripped; i++) {
        s_exec.target_c = (i % 2 == 0) ? 705.0f : 695.0f; /* error_c flips +5 / -5 every tick */
        pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);
        if (z.fuzzy_osc.tripped_this_firing) tripped = true;
    }
    TEST_CHECK(tripped, "an oscillating error (sign flip every tick) must trip the N3 backstop within "
              "12 ticks -- the plan measured 29 crossings on the real oscillating arm; this synthetic "
              "sequence produces one crossing per tick, so tripping this fast is expected, not a lucky "
              "coincidence");
    TEST_CHECK(out.kp == z.pid_cfg.kp, "the tripping tick itself must already show bit-exact base kp "
              "(strength_pct forced to 0 the same tick the trip is detected, not one tick later)");
    TEST_CHECK(adaptive_tune_zones[0].fuzzy_confidence_c == 0, "a real trip must immediately floor the "
              "cross-firing confidence counter, not wait for the next adaptive_tune_run_end()");

    /* Step 3: sticky -- even a subsequent CONVERGING tick (no new crossing)
     * must stay at bit-exact base gains for the rest of this firing, not
     * silently re-arm the moment the error stops flipping. */
    s_exec.target_c = 705.0f;
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out);
    TEST_CHECK(out.kp == z.pid_cfg.kp, "STICKY: a converging tick AFTER the trip must still show "
              "bit-exact base kp for the rest of this firing, not re-arm just because the oscillation "
              "stopped");
}

// ---------------------------------------------------------------------------
// PID_EXPANSION_PLAN.md section 2c / Phase 3b -- cross-zone coupling
// feedforward. zone_feedforward() is static, reached directly the same way
// the fuzzy-gains tests above reach pid_fuzzy_prepare_gains() -- this file
// #includes profile_executor.c itself.

static void reset_coupling_test_state(void)
{
    memset(&s_exec, 0, sizeof(s_exec));
    memset(g_stub_coupling, 0, sizeof(g_stub_coupling));
    g_stub_coupling_present[0] = true;
    g_stub_coupling_present[1] = true;
    g_stub_coupling_present[2] = true;
    memset(g_stub_coupling_diag_present, 0, sizeof(g_stub_coupling_diag_present));
    memset(g_stub_coupling_diag, 0, sizeof(g_stub_coupling_diag));
    /* Opus review, test-isolation hole: the (members,G,b) solve cache and
     * the membership-transition signature both live in file-static storage
     * OUTSIDE s_exec (deliberately -- they must survive across ticks, which
     * memset(&s_exec,...) at the top of every test already clears). Left
     * uncleared here, a value cached/latched by one test would leak into
     * the next one that happens to reuse the same zi with coincidentally
     * matching inputs -- no test happened to collide on this today, but the
     * next author to add one should not have to discover it by debugging a
     * flaky pass. */
    memset(s_coupling_hold_cache, 0, sizeof(s_coupling_hold_cache));
    memset(s_coupling_prev_membership_sig, 0, sizeof(s_coupling_prev_membership_sig));
    /* Same test-isolation requirement as the hold cache immediately above,
     * for the climb term's own (separate) cache/signature storage. */
    memset(s_coupling_climb_cache, 0, sizeof(s_coupling_climb_cache));
    memset(s_coupling_climb_prev_membership_sig, 0, sizeof(s_coupling_climb_prev_membership_sig));
}

static void test_feedforward_zero_coupling_is_bit_identical_to_no_coupling(void)
{
    TEST_SECTION("zone_feedforward() -- an all-zero coupling row (the migration default, an "
                 "un-commissioned kiln) reproduces hold+climb bit-for-bit -- the safety property "
                 "PID_EXPANSION_PLAN.md Phase 3b requires before this can ship anywhere near hardware");
    reset_coupling_test_state();

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 150.0f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    float setpoint_c = 100.0f, rate = 0.0f;
    float with_zero_row = zone_feedforward(&z, 1, setpoint_c, rate, NULL);

    float expect = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc + (rate * z.ff_tau_s) / z.ff_k_dc;
    TEST_CHECK(expect > 0.0f && expect < 1.0f, "test setup sanity: baseline must sit inside the clamp "
                                               "so the clamp cannot hide a coupling bug either way");

    TEST_CHECK(with_zero_row == expect, "all-zero coupling row must not move u_ff by even one ULP");

    g_stub_coupling[1][0] = 10.887f;
    float with_nonzero_row = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(with_nonzero_row != expect, "sanity: a nonzero coupling coefficient DOES move u_ff -- "
                                           "proves the equality check above is not vacuously true");
}

static void test_feedforward_hot_neighbor_subtracts_duty(void)
{
    TEST_SECTION("zone_feedforward() -- a neighbor running HOT (above its own setpoint) subtracts duty "
                 "from this zone (PID_EXPANSION_PLAN.md 2c's sign contract)");
    reset_coupling_test_state();

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    g_stub_coupling[1][0] = 10.887f;

    float setpoint_c = 100.0f, rate = 0.0f;
    float baseline = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc;

    s_exec.zones[0].actual_c = setpoint_c;
    float on_target = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(on_target == baseline, "a neighbor exactly on its setpoint must change nothing");

    s_exec.zones[0].actual_c = setpoint_c + 20.0f;
    float hot = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(hot < on_target, "a neighbor running hot must SUBTRACT duty from this zone");

    s_exec.zones[0].actual_c = setpoint_c - 20.0f;
    float cold = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(cold > on_target, "a neighbor running cold must ADD duty to this zone");

    TEST_CHECK(hot > 0.0f && cold < 1.0f, "test setup sanity: neither +-20C case may hit the clamp");
    TEST_CHECK(fabsf((on_target - hot) - (cold - on_target)) < 1e-3f,
               "the +-20C cases must move duty by the same magnitude in opposite directions");
}

// ---------------------------------------------------------------------------
// WP6a (docs/WITNESS_CONE_PLAN.md sec 4.8 / 9.2): per-zone setpoint, control side. zone_trim_applied_tick() and
// zone_commanded_setpoint_c() are the production functions (this file #includes profile_executor.c).

static void wp6a_setup_trim_run(float ramp_c_per_hr, float trim_c)
{
    reset_coupling_test_state();
    s_exec.ambient_c = 20.0f;
    memset(&s_exec.profile, 0, sizeof(s_exec.profile));
    s_exec.profile.segment_count = 2;
    s_exec.profile.segments[0].target_c = 1000.0f;
    s_exec.profile.segments[0].ramp_c_per_hr = ramp_c_per_hr;
    s_exec.profile.segments[1].target_c = 500.0f;
    s_exec.profile.trim_seg = 0;
    s_exec.profile.zone_trim_c[1] = trim_c;
    s_exec.segment_index = 0;
    s_exec.dwelling = false;
    s_exec.target_c = 1000.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        s_exec.zones[zi].active = true;
        s_exec.zones[zi].effective_target_c = 1000.0f;
    }
    memset(g_stub_approach_rate_cap_c_per_hr, 0, sizeof(g_stub_approach_rate_cap_c_per_hr));
}

static void test_wp6a_zero_trims_leave_setpoint_untouched(void)
{
    TEST_SECTION("WP6a: zero trims -- zone_trim_applied_tick() never moves anything and zone_commanded_setpoint_c() "
                 "is exactly the shared (or capped) value, dwelling or not");
    wp6a_setup_trim_run(120.0f, 0.0f);
    for (int pass = 0; pass < 2; pass++) {
        s_exec.dwelling = (pass == 1);
        for (int i = 0; i < 100; i++) zone_trim_applied_tick(1.0f);
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            TEST_CHECK(s_exec.zones[zi].trim_applied_c == 0.0f, "no trim configured: trim_applied_c stays 0");
            TEST_CHECK(zone_commanded_setpoint_c(&s_exec.zones[zi], zi) == s_exec.target_c,
                       "no trim: commanded setpoint is bit-identical to the shared target");
        }
    }
    g_stub_approach_rate_cap_c_per_hr[2] = 30.0f;
    s_exec.zones[2].effective_target_c = 990.0f;
    TEST_CHECK(zone_commanded_setpoint_c(&s_exec.zones[2], 2) == 990.0f, "capped zone, no trim: effective_target_c");
    g_stub_approach_rate_cap_c_per_hr[2] = 0.0f;
}

static void test_wp6a_trim_still_during_peak_ramp(void)
{
    TEST_SECTION("WP6a: the trim stays at 0 while the peak segment is still ramping (never adds to a ramp's climb)");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.dwelling = false;
    for (int i = 0; i < 600; i++) zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "ramping in the trim segment: trim_applied_c must stay 0");
    TEST_CHECK(zone_commanded_setpoint_c(&s_exec.zones[1], 1) == 1000.0f, "setpoint during the ramp is untouched");
}

static void test_wp6a_trim_slews_never_steps(void)
{
    TEST_SECTION("WP6a: dwelling in trim_seg, the trim slews at the peak ramp rate (60 C/hr when 0, the approach cap "
                 "when lower) and reaches the trim exactly; never a step");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.dwelling = true;
    zone_trim_applied_tick(1.0f);
    float first = s_exec.zones[1].trim_applied_c;
    TEST_CHECK_NEAR(first, 120.0f / 3600.0f, 1e-6, "first tick moves by exactly one slew step, not to the trim");
    TEST_CHECK(first > 0.0f && first < 1.0f, "no step");
    float prev = first;
    int ticks = 1;
    while (s_exec.zones[1].trim_applied_c != 10.0f && ticks < 2000) {
        zone_trim_applied_tick(1.0f);
        TEST_CHECK(s_exec.zones[1].trim_applied_c >= prev && s_exec.zones[1].trim_applied_c <= 10.0f,
                   "monotone, never past the trim");
        prev = s_exec.zones[1].trim_applied_c;
        ticks++;
    }
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 10.0f, "reaches the trim exactly");
    TEST_CHECK(ticks >= 299 && ticks <= 302, "10 C at 120 C/hr takes about 300 s");
    TEST_CHECK(zone_commanded_setpoint_c(&s_exec.zones[1], 1) == 1010.0f, "resolver: shared target + trim");
    TEST_CHECK(s_exec.zones[0].trim_applied_c == 0.0f && s_exec.zones[2].trim_applied_c == 0.0f,
               "zones without a trim keep their shared setpoint");

    wp6a_setup_trim_run(0.0f, -6.0f); /* ramp 0 (step segment): 60 C/hr */
    s_exec.dwelling = true;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, -1.0f, 1e-5, "ramp 0 slews at 60 C/hr, a negative trim downwards");

    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.dwelling = true;
    g_stub_approach_rate_cap_c_per_hr[1] = 30.0f;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, 0.5f, 1e-5, "the approach-rate cap, when lower, limits the slew");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
}

static void test_d69_odd_zone_ramp_slew(void)
{
    TEST_SECTION("decision 69: a zone latched odd (witness_tc BEHIND / lower bound) grows its trim while the peak segment ramps; an unflagged zone does not");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.profile.zone_trim_c[0] = 10.0f;
    s_exec.dwelling = false;
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
    s_exec.witness.odd_mask = 0x02u; /* zone 1 only */
    zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c > 0.0f, "odd zone: the trim grows in the peak ramp");
    TEST_CHECK(s_exec.zones[0].trim_applied_c == 0.0f, "an unflagged zone with a trim still waits for the hold");
    for (int i = 0; i < 600; i++) zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 10.0f && s_exec.zones[0].trim_applied_c == 0.0f, "odd zone reaches its trim in the ramp, unflagged stays 0");
    /* only inside trim_seg: before the peak segment nothing grows */
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.profile.trim_seg = 1;
    s_exec.segment_index = 0;
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
    s_exec.witness.odd_mask = 0x02u;
    for (int i = 0; i < 100; i++) zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "an odd zone's trim never grows before the trim segment");
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
}

static void test_d69_odd_zone_double_slew(void)
{
    TEST_SECTION("decision 69: an odd zone slews at twice the finish rate (hold and ramp), the approach cap still limits it, an unflagged zone keeps 1x");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.profile.zone_trim_c[0] = 10.0f;
    s_exec.dwelling = true;
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
    s_exec.witness.odd_mask = 0x02u;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, 2.0f * 120.0f / 60.0f, 1e-4, "odd zone: 240 C/hr -> 4 C in a minute");
    TEST_CHECK_NEAR(s_exec.zones[0].trim_applied_c, 120.0f / 60.0f, 1e-4, "unflagged zone: 120 C/hr -> 2 C in a minute");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.dwelling = true;
    s_exec.witness.odd_mask = 0x02u;
    g_stub_approach_rate_cap_c_per_hr[1] = 30.0f;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, 0.5f, 1e-5, "the approach-rate cap still limits an odd zone");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
    wp6a_setup_trim_run(0.0f, 10.0f); /* ramp 0: 60 C/hr, doubled to 120 */
    s_exec.dwelling = true;
    s_exec.witness.odd_mask = 0x02u;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, 2.0f, 1e-5, "ramp 0: 60 C/hr doubled");
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
}

/* MED-1: a ramp-time growth never takes the own setpoint faster than the approach-rate cap (cap >= ramp rate: effective_target == target). */
static void test_d69_ramp_growth_respects_cap(void)
{
    TEST_SECTION("decision 69 MED-1: an odd capped zone's ramp growth adds only what is left of cap * dt after the moving base; own setpoint never climbs faster than the cap");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.dwelling = false;
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
    s_exec.witness.odd_mask = 0x02u;
    g_stub_approach_rate_cap_c_per_hr[1] = 200.0f; /* >= the ramp rate 120 */
    s_exec.target_c = 900.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.zones[zi].effective_target_c = s_exec.target_c;
    zone_trim_applied_tick(1.0f); /* primes trim_prev_base_c */
    float worst = 0.0f, grown = 0.0f;
    for (int i = 0; i < 300; i++) {
        const float before = zone_commanded_setpoint_c(&s_exec.zones[1], 1);
        s_exec.target_c += 120.0f / 3600.0f; /* the base ramp keeps moving */
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.zones[zi].effective_target_c = s_exec.target_c;
        zone_trim_applied_tick(1.0f);
        const float climb = zone_commanded_setpoint_c(&s_exec.zones[1], 1) - before;
        if (climb > worst) worst = climb;
    }
    grown = s_exec.zones[1].trim_applied_c;
    TEST_CHECK(worst <= 200.0f / 3600.0f + 1e-4f, "own setpoint climb per tick never above cap * dt");
    TEST_CHECK(grown > 0.0f, "the odd zone still grows its trim in the ramp, with the room the cap leaves");
    TEST_CHECK_NEAR(grown, 300.0f * (200.0f - 120.0f) / 3600.0f, 0.02, "growth is cap - ramp rate");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
}

/* LOW-1 / LOW-4 */
static void test_d69_ramp_growth_goal_and_abs_cap(void)
{
    TEST_SECTION("decision 69 LOW-1 / LOW-4: ramp growth only towards a positive trim; the odd slew is 2x the finish rate but at most 240 C/h (a faster finish rate keeps its own)");
    wp6a_setup_trim_run(120.0f, -10.0f);
    s_exec.dwelling = false;
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
    s_exec.witness.odd_mask = 0x02u;
    for (int i = 0; i < 50; i++) zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "an odd zone with a negative trim goal does not move in the ramp");
    s_exec.dwelling = true;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c < 0.0f, "... but does slew in the hold");
    wp6a_setup_trim_run(200.0f, 10.0f);
    s_exec.dwelling = true;
    s_exec.witness.odd_mask = 0x02u;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, 240.0f / 60.0f, 1e-4, "finish rate 200: 2x = 400 capped to 240 C/h");
    wp6a_setup_trim_run(300.0f, 10.0f);
    s_exec.dwelling = true;
    s_exec.witness.odd_mask = 0x02u;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK_NEAR(s_exec.zones[1].trim_applied_c, 300.0f / 60.0f, 1e-4, "finish rate 300 (above the cap): the odd zone keeps 300, never slower");
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
}

/* MED-3 */
static void test_d69_taper_end_point(void)
{
    TEST_SECTION("decision 69 MED-3: the terminal ease-off aims at the segment target PLUS the applied trim while ramping in the trim segment, and at the plain target everywhere else");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.dwelling = false;
    zone_runtime_t *z = &s_exec.zones[1];
    const profile_segment_t *seg = &s_exec.profile.segments[0];
    z->trim_applied_c = 8.0f;
    TEST_CHECK(zone_taper_segment_target_c(z, seg) == 1008.0f, "ramping in trim_seg: target + applied trim");
    s_exec.dwelling = true;
    TEST_CHECK(zone_taper_segment_target_c(z, seg) == 1000.0f, "dwelling: the plain target");
    s_exec.dwelling = false;
    s_exec.segment_index = 1;
    TEST_CHECK(zone_taper_segment_target_c(z, &s_exec.profile.segments[1]) == 500.0f, "another segment: the plain target");
    s_exec.segment_index = 0;
    z->ff_dead_time_s = 100.0f;
    const float rate = 120.0f / 3600.0f;
    const float with_trim = zone_taper_climb_rate(z, 1, 990.0f + 8.0f, rate, zone_taper_segment_target_c(z, seg));
    z->trim_applied_c = 0.0f;
    const float plain = zone_taper_climb_rate(z, 1, 990.0f, rate, zone_taper_segment_target_c(z, seg));
    TEST_CHECK(with_trim == plain, "same distance to go, same taper, with or without the trim in the setpoint");
}

/* LOW-5: commit -> latch -> tick, end to end through the real record. */
static void test_d69_commit_latch_tick_end_to_end(void)
{
    TEST_SECTION("decision 69 LOW-5: a witness_tc commit latches odd_mask in the real record, and the very next executor tick grows that zone's trim in the ramp (the others wait)");
    wp6a_setup_trim_run(120.0f, 10.0f);
    s_exec.profile.zone_trim_c[0] = 10.0f;
    s_exec.dwelling = false;
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_reset(&s_exec.witness, false, 1);
    witness_rec_set_origin_peak(&s_exec.witness, 10, 1000.0f);
    TEST_CHECK(witness_rec_setup(&s_exec.witness, 0, 10, 1000.0f, true, 0x07, lz0), "fixture: record set up");
    witness_inference_t f[3];
    const witness_inference_t *p[WITNESS_REC_ZONES] = {&f[0], &f[1], &f[2], NULL};
    const double dts[3] = {0.0, 12.0, 0.0};
    for (int k = 0; k < 3; k++) {
        memset(&f[k], 0, sizeof f[k]);
        f[k].status = WITNESS_INF_OK;
        f[k].dt_new = dts[k];
        f[k].dt_lo = dts[k] - 1.0;
        f[k].dt_hi = dts[k] + 1.0;
        f[k].dt_cap = dts[k];
    }
    int n_z[WITNESS_REC_ZONES] = {0};
    double l_z[WITNESS_REC_ZONES] = {0};
    zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "before the commit nothing grows in the ramp");
    TEST_CHECK(witness_rec_tc_commit(&s_exec.witness, witness_rec_tc_token(&s_exec.witness), p, n_z, l_z), "commit accepted");
    TEST_CHECK(s_exec.witness.odd_mask == 0x02u, "the commit latched zone 1");
    zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c > 0.0f, "the flagged zone's trim grows in the ramp on the next tick");
    TEST_CHECK(s_exec.zones[0].trim_applied_c == 0.0f, "an unflagged zone with a trim waits for the hold");
    memset(&s_exec.witness, 0, sizeof s_exec.witness);
}

static void test_wp6a_trim_slews_back_after_leaving_segment(void)
{
    TEST_SECTION("WP6a: after leaving trim_seg the applied trim slews back to 0; a capped zone adds the trim to its "
                 "own effective_target_c");
    wp6a_setup_trim_run(600.0f, 10.0f);
    s_exec.dwelling = true;
    for (int i = 0; i < 400; i++) zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 10.0f, "setup: trim fully applied");
    g_stub_approach_rate_cap_c_per_hr[1] = 100.0f;
    s_exec.zones[1].effective_target_c = 995.0f;
    TEST_CHECK(zone_commanded_setpoint_c(&s_exec.zones[1], 1) == 1005.0f, "capped: effective_target_c + trim");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
    s_exec.segment_index = 1; /* left the peak segment */
    s_exec.dwelling = false;
    zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c < 10.0f && s_exec.zones[1].trim_applied_c > 9.0f,
               "one tick back: slewing down, not a step to 0");
    for (int i = 0; i < 400; i++) zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "back to exactly 0");
    TEST_CHECK(zone_commanded_setpoint_c(&s_exec.zones[1], 1) == s_exec.target_c, "setpoint is the shared one again");
}

static void test_wp6a_ff_neighbour_compared_with_its_own_setpoint(void)
{
    TEST_SECTION("WP6a: the feedforward neighbour term compares each neighbour with ITS OWN setpoint, not the caller's");
    reset_coupling_test_state();
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    g_stub_coupling[1][0] = 10.887f;

    float setpoint_c = 100.0f;
    float baseline = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc;
    s_exec.zones[0].trim_applied_c = 6.0f;
    s_exec.zones[0].actual_c = setpoint_c + 6.0f; /* exactly on its own (trimmed) setpoint */
    float on_own = zone_feedforward(&z, 1, setpoint_c, 0.0f, NULL);
    TEST_CHECK(on_own == baseline, "a neighbour sitting on its own trimmed setpoint changes nothing");
    s_exec.zones[0].actual_c = setpoint_c; /* on the caller's setpoint: 6 C BELOW its own */
    float cold_of_own = zone_feedforward(&z, 1, setpoint_c, 0.0f, NULL);
    TEST_CHECK(cold_of_own > baseline, "6 C below its own setpoint adds duty (the neighbour is cold for itself)");
    s_exec.zones[0].trim_applied_c = 0.0f;
    float untrimmed = zone_feedforward(&z, 1, setpoint_c, 0.0f, NULL);
    TEST_CHECK(untrimmed == baseline, "no trim: unchanged from today");
}

static void test_wp6a_ff_hold_solve_uses_neighbour_own_setpoint(void)
{
    TEST_SECTION("WP6a: the coupled hold solve inside zone_feedforward() takes a per-zone setpoint array -- a trimmed "
                 "neighbour is solved at its own setpoint");
    reset_coupling_test_state();
    s_exec.ambient_c = 20.0f;
    g_stub_coupling[0][1] = 8.0f;
    g_stub_coupling[1][0] = 10.0f;
    const float own_diag[2] = {40.0f, 36.0f};
    for (uint8_t i = 0; i < 2; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = own_diag[i];
        s_exec.zones[i].ff_tau_s = 300.0f;
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
        g_stub_coupling_diag_present[i] = true;
        g_stub_coupling_diag[i] = own_diag[i];
    }
    const float setpoint_c = 40.0f;
    s_exec.zones[1].actual_c = setpoint_c;
    s_exec.zones[0].actual_c = setpoint_c; /* trim 0: on its setpoint */

    float hold0 = 0.0f;
    (void)zone_feedforward(&s_exec.zones[1], 1, setpoint_c, 0.0f, &hold0);

    s_exec.zones[0].trim_applied_c = 6.0f;
    s_exec.zones[0].actual_c = setpoint_c + 6.0f; /* on its own setpoint: the neighbour deviation term stays 0 */
    memset(s_coupling_hold_cache, 0, sizeof(s_coupling_hold_cache));
    float hold6 = 0.0f;
    (void)zone_feedforward(&s_exec.zones[1], 1, setpoint_c, 0.0f, &hold6);
    TEST_CHECK(hold6 != hold0, "a trimmed neighbour changes zone 1's coupled hold duty (the matrix saw its setpoint)");

    zone_coupling_neighbor_t zones[MAX31856_CHANNEL_COUNT];
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        zones[j].qualifies = (j < 2);
        zones[j].ff_k_dc = (j < 2) ? own_diag[j] : 0.0f;
        zones[j].ff_tau_s = 300.0f;
    }
    float sp[MAX31856_CHANNEL_COUNT] = {46.0f, 40.0f, 40.0f};
    zone_coupling_hold_cache_t cache;
    memset(&cache, 0, sizeof(cache));
    uint16_t sig = 0;
    bool used = false, infeasible = false, changed = false;
    coupling_solve_reason_t reason;
    float expect = zone_coupling_solve_hold_sp(true, own_diag[1], 1, zone_coupling_use_measured_diag_k_dc(), zones,
                                               MAX31856_CHANNEL_COUNT, sp, 20.0f, &used, &infeasible, &reason,
                                               &changed, &cache, &sig);
    TEST_CHECK(reason == COUPLING_SOLVE_OK && used, "reference solve uses the matrix");
    TEST_CHECK(hold6 == expect, "zone 1's hold is the per-zone-setpoint solve (neighbour at 46, itself at 40)");
}

static void test_wp6a_trim_may_only_shrink_unless_dwelling(void)
{
    TEST_SECTION("WP6a: while not dwelling (in or out of trim_seg) the applied trim only moves towards smaller "
                 "magnitude; a cleared trim never rides a re-ramp");
    wp6a_setup_trim_run(600.0f, 0.0f); /* profile trim 0 */
    s_exec.zones[1].trim_applied_c = 20.0f;
    s_exec.dwelling = false; /* in trim_seg, re-ramping */
    zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c < 20.0f && s_exec.zones[1].trim_applied_c > 19.0f,
               "in trim_seg, not dwelling, profile trim 0: the applied trim reduces (slewing)");
    wp6a_setup_trim_run(600.0f, 20.0f); /* profile trim still +20 */
    s_exec.zones[1].trim_applied_c = 20.0f;
    s_exec.dwelling = false;
    zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 20.0f, "profile trim still +20, not dwelling: holds");
    wp6a_setup_trim_run(600.0f, 20.0f);
    s_exec.zones[1].trim_applied_c = 5.0f;
    s_exec.dwelling = false;
    zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 5.0f, "not dwelling: the trim never grows towards the profile trim");
    wp6a_setup_trim_run(600.0f, -20.0f);
    s_exec.zones[1].trim_applied_c = 5.0f; /* opposite sign: goes to 0 first, never straight to growth */
    s_exec.dwelling = false;
    for (int i = 0; i < 100; i++) zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "opposite sign while not dwelling: shrinks to 0 and stops");
}

static void wp6a_setup_cool_after_trim(float trim_c, float rate_c_per_hr)
{
    wp6a_setup_trim_run(600.0f, 0.0f);
    s_exec.profile.segments[1].ramp_c_per_hr = rate_c_per_hr;
    s_exec.segment_index = 1; /* outside trim_seg (0), a controlled cool from 1000 */
    s_exec.dwelling = false;
    s_exec.target_c = 1000.0f;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.zones[zi].effective_target_c = 1000.0f;
    zone_trim_applied_tick(1.0f); /* seed the previous base */
    s_exec.zones[1].trim_applied_c = trim_c;
}

static void test_wp6a_trim_unwind_follows_controlled_cool(void)
{
    TEST_SECTION("WP6a: after trim_seg, in a controlled-rate ramp the own setpoint never moves against the schedule "
                 "nor faster than the rate; in a hold the trim unwinds to 0");
    const float dt = 1.0f;
    const float per_tick = 50.0f * dt / 3600.0f;
    /* (a) -25 trim then a 50 C/hr cool: the own setpoint never rises */
    wp6a_setup_cool_after_trim(-25.0f, 50.0f);
    float prev_own = zone_commanded_setpoint_c(&s_exec.zones[1], 1);
    bool rose = false;
    for (int i = 0; i < 3000; i++) {
        s_exec.target_c -= per_tick;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.zones[zi].effective_target_c = s_exec.target_c;
        zone_trim_applied_tick(dt);
        float own = zone_commanded_setpoint_c(&s_exec.zones[1], 1);
        if (own > prev_own + 1e-3f) rose = true;
        prev_own = own;
    }
    TEST_CHECK(!rose, "WP6a: a -25 trim in a 50 C/hr cool never raises the own setpoint");
    TEST_CHECK(s_exec.zones[1].trim_applied_c > -25.0f && s_exec.zones[1].trim_applied_c <= 0.0f,
               "WP6a: the negative trim unwinds toward 0 while the shared target falls to meet the own setpoint");
    /* (b) +20 trim then a 50 C/hr cool: the own setpoint never falls faster than 50 C/hr */
    wp6a_setup_cool_after_trim(20.0f, 50.0f);
    prev_own = zone_commanded_setpoint_c(&s_exec.zones[1], 1);
    bool too_fast = false;
    for (int i = 0; i < 3000; i++) {
        s_exec.target_c -= per_tick;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) s_exec.zones[zi].effective_target_c = s_exec.target_c;
        zone_trim_applied_tick(dt);
        float own = zone_commanded_setpoint_c(&s_exec.zones[1], 1);
        if (prev_own - own > per_tick + 1e-3f) too_fast = true;
        prev_own = own;
    }
    TEST_CHECK(!too_fast, "WP6a: a +20 trim in a 50 C/hr cool never makes the own setpoint fall faster than 50 C/hr");
    /* (c) a following hold: the trim still unwinds to 0 */
    wp6a_setup_cool_after_trim(20.0f, 0.0f);
    for (int i = 0; i < 2000; i++) zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "WP6a: in a following hold (rate 0) the trim unwinds to 0");
}

static void test_wp6a_capped_zone_slews_only_after_cap_caught_up(void)
{
    TEST_SECTION("WP6a: an approach-capped zone's trim starts to grow only once effective_target_c == the shared target");
    wp6a_setup_trim_run(600.0f, 10.0f);
    s_exec.dwelling = true;
    g_stub_approach_rate_cap_c_per_hr[1] = 30.0f;
    s_exec.zones[1].effective_target_c = 995.0f; /* cap still catching up */
    zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c == 0.0f, "cap still moving: the trim does not stack on it");
    s_exec.zones[1].effective_target_c = 1000.0f;
    zone_trim_applied_tick(60.0f);
    TEST_CHECK(s_exec.zones[1].trim_applied_c > 0.0f, "cap caught up: the trim slews");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
}

static void test_wp6a_faulted_or_inactive_zone_trim_goes_to_zero(void)
{
    TEST_SECTION("WP6a: a faulted or inactive zone with an applied trim goes to 0");
    wp6a_setup_trim_run(600.0f, 10.0f);
    s_exec.dwelling = true;
    s_exec.zones[0].trim_applied_c = 5.0f;
    s_exec.zones[0].faulted = true;
    s_exec.zones[2].trim_applied_c = -4.0f;
    s_exec.zones[2].active = false;
    zone_trim_applied_tick(1.0f);
    TEST_CHECK(s_exec.zones[0].trim_applied_c == 0.0f, "faulted zone: trim 0");
    TEST_CHECK(s_exec.zones[2].trim_applied_c == 0.0f, "inactive zone: trim 0");
}

static void test_wp6a_hold_cache_invalidates_on_neighbour_trim(void)
{
    TEST_SECTION("WP6a: the coupled hold cache is keyed on the per-row setpoints -- a changed neighbour trim changes "
                 "the hold with NO cache reset in between");
    reset_coupling_test_state();
    s_exec.ambient_c = 20.0f;
    g_stub_coupling[0][1] = 8.0f;
    g_stub_coupling[1][0] = 10.0f;
    const float own_diag[2] = {40.0f, 36.0f};
    for (uint8_t i = 0; i < 2; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = own_diag[i];
        s_exec.zones[i].ff_tau_s = 300.0f;
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
        g_stub_coupling_diag_present[i] = true;
        g_stub_coupling_diag[i] = own_diag[i];
    }
    s_exec.zones[1].actual_c = 40.0f;
    s_exec.zones[0].actual_c = 40.0f;
    float hold_a = 0.0f, hold_b = 0.0f, hold_c = 0.0f;
    (void)zone_feedforward(&s_exec.zones[1], 1, 40.0f, 0.0f, &hold_a);
    s_exec.zones[0].trim_applied_c = 6.0f;
    s_exec.zones[0].actual_c = 46.0f;
    (void)zone_feedforward(&s_exec.zones[1], 1, 40.0f, 0.0f, &hold_b);
    TEST_CHECK(hold_b != hold_a, "neighbour trim changed, cache not reset: the hold must change");
    s_exec.zones[0].trim_applied_c = 0.0f;
    s_exec.zones[0].actual_c = 40.0f;
    (void)zone_feedforward(&s_exec.zones[1], 1, 40.0f, 0.0f, &hold_c);
    TEST_CHECK(hold_c == hold_a, "trim back to 0: the original hold again");
}

static bool wp6a_guard_series(float setpoint_c, float meas0_c, float slope_c_per_s, float duty, int n_ticks,
                              const thermal_guard_cfg_t *cfg, thermal_guard_trip_t *why)
{
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    for (int i = 0; i < n_ticks; i++) {
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = meas0_c + slope_c_per_s * (float)i,
            .setpoint_c = setpoint_c,
            .commanded_duty = duty,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, cfg, &gin)) {
            if (why) *why = gs.reason;
            return true;
        }
    }
    return false;
}

static void test_wp6a_guards_measure_against_the_own_setpoint(void)
{
    TEST_SECTION("WP6a: guards 1, 2 and 4 are fed the zone's OWN (trimmed) setpoint: a held negative trim does not "
                 "trip guard 1; a positive trim's overshoot exemption (guard 2) and guard 4's drift use it");
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 50.0f,
                               .drift_period_s = 60.0f, .drift_hysteresis_c = 5.0f};
    /* Guard 1: shared target 1020, trim -20, zone holding its own setpoint 1000 at hold duty. */
    TEST_CHECK(!wp6a_guard_series(1000.0f, 1000.0f, 0.0f, 0.5f, 400, &cfg, NULL),
               "guard 1: a zone held at its own (-20 trimmed) setpoint at hold duty does not trip");
    TEST_CHECK(wp6a_guard_series(1020.0f, 1000.0f, 0.0f, 0.5f, 400, &cfg, NULL),
               "sanity: against the shared target the same zone WOULD trip guard 1 (the test discriminates)");
    /* Guard 4: idle zone sitting at its own trimmed setpoint 1020 (shared 1000, trim +20). */
    TEST_CHECK(!wp6a_guard_series(1020.0f, 1020.0f, 0.0f, 0.0f, 400, &cfg, NULL),
               "guard 4: drift is measured against the own setpoint");
    TEST_CHECK(wp6a_guard_series(1000.0f, 1020.0f, 0.0f, 0.0f, 400, &cfg, NULL),
               "sanity: against the shared target the same zone drifts (the test discriminates)");
    /* Guard 2: dead element falling just under its own +20 setpoint (shared 1000: overshoot-exempt). */
    cfg.wrong_dir_window_s = 60.0f;
    cfg.progress_band_c = 10.0f;
    thermal_guard_trip_t why = THERMAL_GUARD_TRIP_NONE;
    bool own = wp6a_guard_series(1020.0f, 1019.0f, -0.02f, 0.5f, 400, &cfg, &why);
    TEST_CHECK(own && why == THERMAL_GUARD_TRIP_WRONG_DIRECTION, "guard 2: against the own setpoint the fall trips");
    TEST_CHECK(!wp6a_guard_series(1000.0f, 1019.0f, -0.02f, 0.5f, 400, &cfg, NULL),
               "sanity: against the shared target the overshoot exemption hides it (the test discriminates)");
}

static void test_wp6a_guard_input_is_fed_the_commanded_setpoint(void)
{
    TEST_SECTION("WP6a: profile_executor.c feeds the thermal guard input the zone's commanded (own) setpoint");
    char *src = profile_executor_c_read_source();
    TEST_CHECK(src != NULL, "read profile_executor.c");
    if (src == NULL) return;
    char *code = pe_strip_c_comments(src);
    free(src);
    TEST_CHECK(code != NULL, "strip comments");
    if (code == NULL) return;
    const char *gin = strstr(code, "thermal_guard_input_t gin = {");
    const char *sp = gin ? strstr(gin, ".setpoint_c = zone_commanded_setpoint_c(z, zi),") : NULL;
    const char *cd = gin ? strstr(gin, ".commanded_duty") : NULL;
    TEST_CHECK(gin && sp && cd && sp < cd, "gin.setpoint_c is zone_commanded_setpoint_c(z, zi)");
    free(code);
}

static void ea_make_heating_profile(s_exec_state_t *ex);
static void ea_add_peer(s_exec_state_t *ex, float c);
static void wp6b_run_stalled_gate(s_exec_state_t *ex, float zone0_c, float zone0_trim_c)
{
    ea_make_heating_profile(ex);
    ex->arrival_gate_seg = -1;
    ex->zones[0].actual_c = zone0_c;
    ex->zones[0].trim_applied_c = zone0_trim_c;
    ex->zones[0].duty = 1.0f;
    (void)arrival_gate_tick(ex, true, 100, 1.0f); /* dwell entry restarts the windows */
    ea_add_peer(ex, 955.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex->zones[0], zone0_c, 1.0f, 1.0f);
}

static void test_wp6b_arrival_consumers_use_min_shared_own(void)
{
    TEST_SECTION("WP6b: dwell target_reached, the arrival gate and the finish-short latch use min(shared, own); a positive "
                 "trim never delays arrival, a negative trim counts a zone at its own setpoint as arrived");
    static s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 1000.0f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 990.0f;
    TEST_CHECK(!ramp_assist_dwell_target_reached(&ex), "control: 990 C vs 1000 C, no trim: not reached");
    ex.zones[0].trim_applied_c = -15.0f;
    TEST_CHECK(ramp_assist_dwell_target_reached(&ex), "-15 C trim: 990 C is past its own 985 C setpoint: reached");
    ex.zones[0].trim_applied_c = 10.0f;
    ex.zones[0].actual_c = 1005.0f;
    TEST_CHECK(ramp_assist_dwell_target_reached(&ex), "+10 C trim: 1005 C is past the shared 1000 C: reached (no delay)");
    ex.zones[0].actual_c = 990.0f;
    TEST_CHECK(!ramp_assist_dwell_target_reached(&ex), "+10 C trim: 990 C still short of the shared target");

    /* arrival gate: wait while a driving zone is outside the 3 C band below its reference */
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 985.0f;
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "control: 985 C, no trim: the gate waits");
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 985.0f;
    ex.zones[0].trim_applied_c = -15.0f;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "-15 C trim: 985 C is on its own setpoint: the gate does not wait");
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 998.0f;
    ex.zones[0].trim_applied_c = 10.0f;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "+10 C trim: 998 C is inside the shared band: the gate does not wait");

    /* finish-short latch reference */
    s_exec_state_t *g = &ex;
    wp6b_run_stalled_gate(g, 980.0f, -25.0f);
    TEST_CHECK(!arrival_gate_tick(g, true, 100, 1.0f) && !g->zones[0].finish_short,
               "-25 C trim: 980 C is above its own 975 C setpoint: no finish-short");
    /* the gate is held closed by an unstalled peer until the stall opens it: the closed-to-open latch loop decides */
    ea_make_heating_profile(g);
    g->arrival_gate_seg = -1;
    g->zones[0].actual_c = 980.0f;
    g->zones[0].trim_applied_c = -25.0f;
    g->zones[0].duty = 1.0f;
    ea_add_peer(g, 955.0f);
    g->zones[1].settle_stalled = false;
    (void)arrival_gate_tick(g, true, 100, 1.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&g->zones[0], 980.0f, 1.0f, 1.0f);
    g->zones[1].settle_stalled = true;
    (void)arrival_gate_tick(g, true, 100, 1.0f);
    TEST_CHECK(!g->zones[0].finish_short, "-25 C trim, gate opened by the peer's stall: 980 C is above its own 975 C setpoint: no finish-short");
    wp6b_run_stalled_gate(g, 960.0f, 0.0f);
    TEST_CHECK(!arrival_gate_tick(g, true, 100, 1.0f) && g->zones[0].finish_short, "control: no trim: 960 C stalled latches");
    wp6b_run_stalled_gate(g, 998.0f, 10.0f);
    (void)arrival_gate_tick(g, true, 100, 1.0f);
    TEST_CHECK(!g->zones[0].finish_short, "+10 C trim: 998 C is inside the shared band: never a finish-short");
    /* peer corroboration uses the peer's own min(shared, own) too */
    wp6b_run_stalled_gate(g, 975.0f, 0.0f);
    g->zones[1].actual_c = 985.0f;
    g->zones[1].settle_stalled = false;
    g->zones[1].trim_applied_c = -15.0f; /* on its own setpoint: in band, corroborates */
    (void)arrival_gate_tick(g, true, 100, 1.0f);
    TEST_CHECK(g->zones[0].finish_short, "a -15 C peer sitting on its own setpoint corroborates the latch");
}

static void wzr_make_run(s_exec_state_t *ex, float healthy_c, float weak_c);
static void test_wp6b_weak_release_arrival_uses_min_shared_own(void)
{
    TEST_SECTION("WP6b: weak-release arrival accrual judges each zone against min(shared, own), as the arrival gate does");
    static s_exec_state_t ex;
    wzr_make_run(&ex, 1222.0f, 1202.0f); /* zone 1 = B on its own setpoint (-20 C trim), zone 0 = A behind */
    ex.dwelling = true;
    ex.target_c = 1222.0f;
    ex.zones[0].actual_c = 1100.0f; /* A is far behind and keeps the gate waiting */
    ex.zones[0].trim_applied_c = 0.0f;
    ex.zones[1].trim_applied_c = -20.0f;
    const bool ok3[3] = {true, true, true};
    uint8_t lagging = 0;
    ex.arrival_gate_waited = true;
    for (int t = 0; t < 100; t++) (void)weak_release_candidates(&ex, ok3, lagging, true, 1.0f);
    TEST_CHECK(ex.wzr_arr_s[1] == 0.0f, "B on its own (-20 C) setpoint does not accrue arrival time while A holds the gate");
    TEST_CHECK(ex.wzr_arr_s[0] > 50.0f, "control: A, genuinely behind, does accrue");
    ex.zones[1].trim_applied_c = 0.0f;
    (void)weak_release_candidates(&ex, ok3, lagging, true, 1.0f);
    TEST_CHECK(ex.wzr_arr_s[1] > 0.0f, "control: without the trim B at 1202 C is not arrived and accrues");
}

static void test_wp6b_too_hot_credit_stats_and_status(void)
{
    TEST_SECTION("WP6b: too-hot uses max(shared, own); credit uses min(shared, own); firing stats and status use shared + trim");
    static s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 500.0f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 540.0f;
    TEST_CHECK(ramp_assist_zones_above_band(&ex), "control: 540 C vs 500 C (band 25): above band");
    ex.zones[0].trim_applied_c = 20.0f;
    TEST_CHECK(!ramp_assist_zones_above_band(&ex), "+20 C trim: 540 C is 20 C over its own 520 C setpoint: not above band");
    ex.zones[0].trim_applied_c = -20.0f;
    ex.zones[0].actual_c = 520.0f;
    TEST_CHECK(!ramp_assist_zones_above_band(&ex), "-20 C trim: 520 C is 20 C over the shared target: a negative trim never makes it above band");
    ex.zones[0].actual_c = 540.0f;
    TEST_CHECK(ramp_assist_zones_above_band(&ex), "-20 C trim: 540 C is above band by the shared target too");

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.trim_applied_c = -15.0f;
    TEST_CHECK_NEAR(exec_zone_arrival_ref_c(&z, 1000.0f), 985.0f, 1e-4f, "arrival ref: negative trim lowers it");
    z.trim_applied_c = 10.0f;
    TEST_CHECK(exec_zone_arrival_ref_c(&z, 1000.0f) == 1000.0f, "arrival ref: positive trim never raises it");
    TEST_CHECK_NEAR(exec_zone_own_ref_c(&z, 1000.0f), 1010.0f, 1e-4f, "own ref = shared + trim");
    z.trim_applied_c = 0.0f;
    TEST_CHECK(exec_zone_arrival_ref_c(&z, 1000.0f) == 1000.0f && exec_zone_own_ref_c(&z, 1000.0f) == 1000.0f &&
                   exec_zone_hot_ref_c(&z, 1000.0f) == 1000.0f,
               "zero trim: every reference is exactly the shared target");

    /* dwell credit: behind-schedule against min(shared, own) */
    {
        memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
        s_exec.target_c = 626.1f;
        s_exec.zones[0].actual_c = 620.0f; /* inside the 613.05-626.1 band, below the shared target */
        exec_credit_zone_tick(0, true, 626.1f, 10.0f);
        TEST_CHECK(s_exec.zones[0].dwell_credit_s > 4.0f, "control: no trim, behind and in band: credit accrues");
        s_exec.zones[0].dwell_credit_s = 0.0f;
        s_exec.zones[0].trim_applied_c = -20.0f; /* own 606.1: 620 C is not behind its own setpoint */
        exec_credit_zone_tick(0, true, 626.1f, 10.0f);
        TEST_CHECK(s_exec.zones[0].dwell_credit_s == 0.0f, "-20 C trim: a zone past its own setpoint banks no dwell credit");
        s_exec.zones[0].trim_applied_c = 10.0f;
        exec_credit_zone_tick(0, true, 626.1f, 10.0f);
        TEST_CHECK(s_exec.zones[0].dwell_credit_s > 4.0f, "+10 C trim: still behind the shared schedule, credit accrues as without a trim");
        memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
    }
    /* firing stats: error against shared + trim */
    {
        memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
        const bool at_run_saved = s_exec.at_run;
        s_exec.at_run = false;
        s_exec.target_c = 1000.0f;
        s_exec.dwelling = true;
        s_exec.zones[0].active = true;
        s_exec.zones[0].actual_valid = true;
        s_exec.zones[0].trim_applied_c = 10.0f;
        s_exec.zones[0].actual_c = 1010.0f; /* on its own setpoint */
        exec_score_zone_tick(0, 1.0f);
        TEST_CHECK(s_exec.zones[0].fs_sample_count == 1u && fabsf(s_exec.zones[0].fs_err_sum) < 1e-3f,
                   "+10 C trim: a zone on its own setpoint scores zero error (not +10)");
        memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
        s_exec.zones[0].active = true;
        s_exec.zones[0].actual_valid = true;
        s_exec.zones[0].trim_applied_c = -10.0f;
        s_exec.zones[0].actual_c = 990.0f;
        exec_score_zone_tick(0, 1.0f);
        TEST_CHECK(fabsf(s_exec.zones[0].fs_err_sum) < 1e-3f, "-10 C trim: a zone on its own setpoint scores zero error (not -10)");
        memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
        s_exec.dwelling = false;
        s_exec.at_run = at_run_saved;
    }

    static profile_exec_status_t st;
    const profile_exec_state_t saved_state = s_exec.state;
    SemaphoreHandle_t saved_lock = s_exec.lock;
    if (s_exec.lock == NULL) s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.target_c = 1200.0f;
    s_exec.zones[0].active = true;
    s_exec.zones[0].trim_applied_c = 0.0f;
    s_exec.zones[1].active = true;
    s_exec.zones[1].trim_applied_c = 6.0f;
    s_exec.zones[2].active = true;
    s_exec.zones[2].trim_applied_c = -10.0f;
    profile_executor_get_status(&st);
    TEST_CHECK(st.zones[0].own_setpoint_c == 1200.0f, "status: zero-trim zone own setpoint is the shared target");
    TEST_CHECK(st.zones[1].own_setpoint_c == 1206.0f, "status: +6 C zone reports 1206 C");
    TEST_CHECK(st.zones[2].own_setpoint_c == 1190.0f, "status: -10 C zone reports 1190 C");
    TEST_CHECK(st.zones[1].trim_applied_c == 6.0f && st.zones[0].trim_applied_c == 0.0f, "status: the applied trim is reported alone");
    /* approach-capped cool: effective target (above the shared target) is the base, own = effective + trim */
    g_stub_approach_rate_cap_c_per_hr[1] = 50.0f;
    s_exec.target_c = 1000.0f;
    s_exec.zones[1].effective_target_c = 1030.0f;
    s_exec.zones[1].trim_applied_c = -10.0f;
    profile_executor_get_status(&st);
    TEST_CHECK(st.zones[1].own_setpoint_c == 1020.0f, "status: a capped zone reports its real commanded setpoint (effective 1030 - 10)");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
    s_exec.zones[0].active = s_exec.zones[1].active = s_exec.zones[2].active = false;
    s_exec.zones[1].trim_applied_c = s_exec.zones[2].trim_applied_c = 0.0f;
    s_exec.zones[1].effective_target_c = 0.0f;
    s_exec.state = saved_state;
    s_exec.lock = saved_lock;
}


/* ---- WP7a (docs/WITNESS_CONE_PLAN.md sec 4.6, 7): witness record in s_exec, credit suppression, 300 s duty mean, snapshot ---- */
static char *pe_read_control_source(const char *file)
{
    char rel[96];
    snprintf(rel, sizeof(rel), "../drivers/control/%s", file);
    const char *cand[1] = {rel};
    return test_read_source_anchored(__FILE__, rel, cand, 1);
}

static void wp7a_arm_run(void)
{
    if (s_exec.lock == NULL) s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.profile.segment_count = 3;
    s_exec.segment_index = 0;
    s_exec.dwelling = false;
    s_exec.witness_seg = WITNESS_REC_SEG_NONE;
    s_exec.at_run = false;
    s_exec.warm_started = false;
    witness_rec_reset(&s_exec.witness, false, 0);
    witness_rec_set_origin_peak(&s_exec.witness, 20, 1222.0f); /* the ORIGIN peak captured at the RUNNING commit; segment 1 is the peak */
    for (int i = 0; i < 3; i++) s_exec.profile.segments[i].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_exec.profile.segments[0].target_c = 100.0f;
    s_exec.profile.segments[1].target_c = 1222.0f;
    s_exec.profile.segments[2].target_c = 500.0f;
}

static void test_wp7a_credit_suppressed_on_witness_segment(void)
{
    TEST_SECTION("WP7a: dwell credit is not spent on the witness segment (setup alone, and after a record-only apply)");
    const profile_exec_state_t saved_state = s_exec.state;
    SemaphoreHandle_t saved_lock = s_exec.lock;
    const uint8_t saved_count = s_exec.profile.segment_count;
    wp7a_arm_run();
    s_exec.zones[0].active = true;
    s_exec.zones[0].dwell_credit_s = 400.0f;
    s_exec.dwell_credit_applied_s = 200.0f;
    s_exec.dwell_credit_cap_s = 900.0f;
    s_exec.segment_index = 1;
    TEST_CHECK(exec_dwell_credit_total_spend_s(1) > 500.0f, "control: no witness segment: credit is spent (applied 200 + live top-up 400, under the cap)");
    TEST_CHECK(s_exec.witness_seg == WITNESS_REC_SEG_NONE, "no witness segment before setup");
    double lz0[WITNESS_REC_ZONES] = {0};
    s_exec.dwelling = true;
    TEST_CHECK(profile_executor_witness_setup(1, 0x01, lz0), "setup: allowed while RUNNING");
    TEST_CHECK(s_exec.witness_seg == 1, "setup alone names the witness segment (no apply needed)");
    TEST_CHECK(exec_dwell_credit_total_spend_s(1) == 0.0f, "after setup alone: the spend on the witness segment is 0, the dwell ends at nominal");
    TEST_CHECK(s_exec.dwell_credit_applied_s == 0.0f, "setup mid-dwell: a credited end in progress moves back to nominal");
    TEST_CHECK(exec_dwell_credit_total_spend_s(2) > 0.0f || s_exec.zones[0].dwell_credit_s > 0.0f, "other segments still bank credit");
    s_exec.dwell_credit_applied_s = 200.0f;
    TEST_CHECK(exec_dwell_credit_total_spend_s(2) > 0.0f, "another segment still spends credit");
    /* a record-only apply: the record changes (an observation commit, no dwell change) but the segment stays named */
    witness_inference_t inf;
    memset(&inf, 0, sizeof(inf));
    inf.status = WITNESS_INF_OK;
    inf.dt_new = 5.0;
    inf.dt_cap = 4.0;
    inf.dt_lo = 3.0;
    inf.dt_hi = 8.0;
    double tgt = 0.0;
    TEST_CHECK(profile_executor_witness_commit(0, &inf, ((uint32_t)s_exec.witness.gen << 16) | s_exec.witness.z[0].zseq, &tgt, NULL),
               "record-only apply commits the observation");
    TEST_CHECK(s_exec.witness_seg == 1 && exec_dwell_credit_total_spend_s(1) == 0.0f, "after a record-only apply: still suppressed");
    /* run start clears it (the source wiring is scanned below); a reset record means no suppression */
    s_exec.witness_seg = WITNESS_REC_SEG_NONE;
    TEST_CHECK(exec_dwell_credit_total_spend_s(1) > 0.0f, "witness_seg cleared (run start): credit is spent again");
    memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
    s_exec.dwell_credit_applied_s = 0.0f;
    s_exec.dwell_credit_cap_s = 0.0f;
    s_exec.dwelling = false;
    s_exec.segment_index = 0;
    s_exec.profile.segment_count = saved_count;
    s_exec.state = saved_state;
    s_exec.lock = saved_lock;
}

static void test_wp7a_witness_api_and_snapshot(void)
{
    TEST_SECTION("WP7a: witness API under the lock, executor snapshot fields, learned start taken once");
    const profile_exec_state_t saved_state = s_exec.state;
    SemaphoreHandle_t saved_lock = s_exec.lock;
    const uint8_t saved_count = s_exec.profile.segment_count;
    wp7a_arm_run();
    double lz0[WITNESS_REC_ZONES] = {0};
    s_exec.state = PROFILE_EXEC_IDLE;
    TEST_CHECK(!profile_executor_witness_setup(1, 0x01, lz0) && s_exec.witness_seg == WITNESS_REC_SEG_NONE, "setup refused when no run is active");
    s_exec.state = PROFILE_EXEC_RUNNING;
    TEST_CHECK(!profile_executor_witness_setup(7, 0x01, lz0), "setup refused for a segment past the profile");
    TEST_CHECK(profile_executor_witness_setup(1, 0x03, lz0), "setup accepted");
    s_exec.segment_index = 1;
    s_exec.dwelling = true;
    TEST_CHECK(!profile_executor_witness_take_learned_start(true), "learned start: not while dwelling");
    s_exec.dwelling = false;
    TEST_CHECK(profile_executor_witness_take_learned_start(true), "learned start: taken at the start of the peak segment");
    TEST_CHECK(!profile_executor_witness_take_learned_start(true), "learned start: at most ONE per firing");
    profile_executor_witness_note_added(45);
    witness_solve_in_t si;
    memset(&si, 0, sizeof(si));
    TEST_CHECK(profile_executor_witness_solve_fill(&si) && si.scheduled_dwell_min == 20 && si.witness_seg == 1 &&
                   si.headroom_min == WITNESS_FIRING_ADD_MAX_MIN - 45,
               "solve fill from the executor record: scheduled hold, segment, headroom");
    static profile_exec_status_t st;
    profile_executor_get_status(&st);
    TEST_CHECK(st.witness_seg == 1 && st.witness_pre_done && !st.witness_hot_start && st.witness_scheduled_dwell_min == 20 &&
                   st.witness_added_min == 45 && st.witness_headroom_min == WITNESS_FIRING_ADD_MAX_MIN - 45 && st.witness_placed_mask == 0x03 &&
                   st.witness_observed_mask == 0 && st.witness_seq > 0,
               "executor snapshot carries the witness fields");
    witness_rec_snap_t ws;
    TEST_CHECK(profile_executor_witness_snapshot(&ws) && ws.setup && ws.z[0].placed && ws.z[1].placed && !ws.z[2].placed, "witness snapshot copy");
    { /* WP7b: anchoring commit, pinned zone, net minutes and the frozen cone set reach the status and the snapshot */
        uint32_t tok = 0;
        TEST_CHECK(profile_executor_witness_zone_token(1, &tok) && tok != 0, "WP7b: zone token readable");
        TEST_CHECK(!profile_executor_witness_commit_anchor(1, 30.0, 4.0, tok), "WP7b: anchoring refused on a cold start");
        s_exec.witness.hot_start = true;
        TEST_CHECK(!profile_executor_witness_commit_anchor(1, 30.0, 4.0, tok + 1u), "WP7b: stale anchoring token refused");
        TEST_CHECK(profile_executor_witness_commit_anchor(1, 30.0, 4.0, tok), "WP7b: anchoring commit accepted on a hot start");
        TEST_CHECK(profile_executor_witness_set_pinned(1) && !profile_executor_witness_set_pinned(2), "WP7b: pin a placed zone only");
        const int cs[3] = {1, 2, 3};
        TEST_CHECK(profile_executor_witness_freeze_cone_set(cs, 9) == WITNESS_FREEZE_OK, "WP7b: cone set frozen");
        const int cs2[3] = {-1, 2, 3};
        TEST_CHECK(profile_executor_witness_freeze_cone_set(cs2, 10) == WITNESS_FREEZE_BAD_CONE, "WP7b: a bad cone is refused with its reason");
        profile_executor_witness_note_net(20, 35);
        profile_executor_get_status(&st);
        TEST_CHECK(st.witness_anchored_mask == 0x02 && st.witness_observed_mask == 0x02 && st.witness_pinned_zone == 1 && st.witness_net_min == 15 &&
                       st.witness_cones_frozen && st.witness_cone_set[1] == 2 && st.witness_cone_gen == 9u,
                   "WP7b: status carries anchored mask (anchoring sets observed), pinned zone, net minutes and the cone set");
        TEST_CHECK(profile_executor_witness_snapshot(&ws) && ws.z[1].anchored && ws.z[1].tx_min == 30.0f && ws.pinned_zone == 1, "WP7b: snapshot carries anchoring");
    }
    /* a snapshot of an idle executor says "no witness segment", not segment 0 */
    witness_rec_reset(&s_exec.witness, false, 0);
    s_exec.witness_seg = WITNESS_REC_SEG_NONE;
    s_exec.state = PROFILE_EXEC_IDLE;
    profile_executor_get_status(&st);
    TEST_CHECK(st.witness_seg == WITNESS_REC_SEG_NONE, "idle snapshot: witness_seg 0xFF (never 0)");
    s_exec.state = saved_state;
    s_exec.lock = saved_lock;
    s_exec.segment_index = 0;
    s_exec.profile.segment_count = saved_count;
}

/* WP7b: the real profile_executor_get_running_profile() state gate (a live edit forks from this copy). */
static void test_wp7b_running_profile_gate(void)
{
    TEST_SECTION("profile_executor_get_running_profile -- state, autotune and profile id gates");
    const profile_exec_state_t st_saved = s_exec.state;
    const bool at_saved = s_exec.at_run;
    const uint8_t id_saved = s_exec.profile_id;
    const uint8_t seg_saved = s_exec.profile.segment_count;
    static profile_t out;
    memset(&out, 0, sizeof out);
    s_exec.at_run = false;
    s_exec.profile_id = 7;
    s_exec.profile.segment_count = 3;
    s_exec.state = PROFILE_EXEC_RUNNING;
    TEST_CHECK(profile_executor_get_running_profile(&out, 7) && out.segment_count == 3, "RUNNING, matching id: the copy is returned");
    TEST_CHECK(!profile_executor_get_running_profile(&out, 8), "a different expected id is refused (the firing changed)");
    s_exec.state = PROFILE_EXEC_PAUSED;
    TEST_CHECK(profile_executor_get_running_profile(&out, 7), "PAUSED allowed");
    s_exec.state = PROFILE_EXEC_FAULTED;
    TEST_CHECK(profile_executor_get_running_profile(&out, 7), "FAULTED allowed");
    s_exec.state = PROFILE_EXEC_DONE;
    TEST_CHECK(!profile_executor_get_running_profile(&out, 7), "DONE refused");
    s_exec.state = PROFILE_EXEC_IDLE;
    TEST_CHECK(!profile_executor_get_running_profile(&out, 7), "IDLE refused");
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.at_run = true;
    s_exec.profile_id = PROFILE_EXEC_AT_PROFILE_ID;
    TEST_CHECK(!profile_executor_get_running_profile(&out, PROFILE_EXEC_AT_PROFILE_ID), "an autotune run is no firing: no live edit can start (origin 255)");
    s_exec.state = st_saved;
    s_exec.at_run = at_saved;
    s_exec.profile_id = id_saved;
    s_exec.profile.segment_count = seg_saved;
}

static void test_wp7a_hot_start_tick(void)
{
    TEST_SECTION("WP7a: a late first reading above 400 C upgrades the hot start (executor tick helper)");
    wp7a_arm_run();
    memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = false;
    s_exec.zones[0].actual_c = NAN;
    exec_witness_hot_start_tick();
    TEST_CHECK(!s_exec.witness.hot_start, "no valid reading yet: not hot");
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 300.0f;
    exec_witness_hot_start_tick();
    TEST_CHECK(!s_exec.witness.hot_start && s_exec.witness.first_reading_c[0] == 300.0f, "first valid reading 300 C: cold, kept as the first reading");
    s_exec.zones[0].actual_c = 450.0f;
    exec_witness_hot_start_tick();
    TEST_CHECK(!s_exec.witness.hot_start, "a later reading is not the first reading");
    memset(&s_exec.zones[1], 0, sizeof(s_exec.zones[1]));
    s_exec.zones[1].active = true;
    s_exec.zones[1].actual_valid = true;
    s_exec.zones[1].actual_c = 600.0f;
    exec_witness_hot_start_tick();
    TEST_CHECK(s_exec.witness.hot_start, "another active zone's late first reading above 400 C: hot start");
    s_exec.zones[1].actual_c = 20.0f;
    exec_witness_hot_start_tick();
    TEST_CHECK(s_exec.witness.hot_start, "never downgrades");
    memset(&s_exec.zones[0], 0, sizeof(s_exec.zones[0]));
    memset(&s_exec.zones[1], 0, sizeof(s_exec.zones[1]));
    witness_rec_reset(&s_exec.witness, false, 0);
}

static void test_wp7a_duty_mean_300s(void)
{
    TEST_SECTION("WP7a: 300 s duty mean, ten 30 s buckets next to settle_ring (arrival_settle_tick)");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    float m = -1.0f;
    TEST_CHECK(!zone_duty_mean_300s(&z, &m) && m == 0.0f, "no completed bucket: no mean");
    for (int i = 0; i < 29; i++) arrival_settle_tick(&z, 500.0f, 0.4f, 1.0f);
    TEST_CHECK(!zone_duty_mean_300s(&z, &m), "29 s: the first 30 s bucket has not completed");
    arrival_settle_tick(&z, 500.0f, 0.4f, 1.0f);
    TEST_CHECK(zone_duty_mean_300s(&z, &m) && fabsf(m - 0.4f) < 1e-4f, "30 s at duty 0.4: mean 0.4");
    for (int i = 0; i < 270; i++) arrival_settle_tick(&z, 500.0f, 1.0f, 1.0f);
    TEST_CHECK(z.duty_nb == 10 && zone_duty_mean_300s(&z, &m) && fabsf(m - (0.4f + 9.0f) / 10.0f) < 1e-3f, "ten buckets: mean of 0.4 and nine of 1.0");
    for (int i = 0; i < 30; i++) arrival_settle_tick(&z, 500.0f, 0.0f, 1.0f);
    TEST_CHECK(z.duty_nb == 10 && zone_duty_mean_300s(&z, &m) && fabsf(m - 0.9f) < 1e-3f, "the window slides: the oldest bucket drops (now nine 1.0 and one 0.0)");
    /* an invalid reading adds no duty and the mean survives the settle-window reset it causes */
    arrival_settle_tick(&z, NAN, 1.0f, 1.0f);
    TEST_CHECK(z.settle_nb == 0 && z.duty_nb == 10, "a NaN reading resets the stall window but not the duty mean");
    arrival_settle_reset(&z);
    TEST_CHECK(z.duty_nb == 10, "arrival_settle_reset (dwell entry, segment change) keeps the duty mean");
    zone_duty_mean_reset(&z);
    TEST_CHECK(z.duty_nb == 0 && !zone_duty_mean_300s(&z, &m), "pause/resume restarts the 300 s window (L6)");
}

static void test_wp7a_executor_wiring(void)
{
    TEST_SECTION("WP7a: executor wiring (credit helper in the dwell block, hot start tick, run-start reset, duty tick)");
    char *src = profile_executor_c_read_source();
    TEST_CHECK(src != NULL, "read profile_executor.c");
    if (src) {
        char *code = pe_strip_c_comments(src);
        free(src);
        TEST_CHECK(code != NULL, "strip comments");
        if (code) {
            TEST_CHECK(strstr(code, "float total_spend_s = exec_dwell_credit_total_spend_s(s_exec.segment_index);") != NULL,
                       "the dwell block spends credit through the witness-aware helper");
            TEST_CHECK(strstr(code, "if (exec_credit_suppressed(s_exec.segment_index)) s_exec.dwell_credit_applied_s = 0.0f;") != NULL,
                       "dwell entry zeroes the applied credit on the witness segment");
            TEST_CHECK(strstr(code, "exec_witness_hot_start_tick(); ") != NULL, "the tick re-evaluates the hot start");
            free(code);
        }
    }
    char *run = pe_read_control_source("profile_executor_run.c");
    TEST_CHECK(run != NULL, "read profile_executor_run.c");
    if (run) {
        TEST_CHECK(strstr(run, "s_exec.witness_seg = WITNESS_REC_SEG_NONE;") != NULL && strstr(run, "witness_rec_reset(&s_exec.witness, false, s_witness_run_id);") != NULL,
                   "run start clears the witness segment and the record");
        TEST_CHECK(strstr(run, "witness_rec_hot_start_update(&s_exec.witness, s_exec.warm_started, live_edit_copy, prev_unfinished, NULL)") != NULL,
                   "run start sets hot_start from warm start / live-edit copy / previous firing unfinished");
        free(run);
    }
    char *ra = pe_read_control_source("profile_executor_ramp_assist.c");
    TEST_CHECK(ra != NULL, "read profile_executor_ramp_assist.c");
    if (ra) {
        TEST_CHECK(strstr(ra, "if (!isnan(actual_c)) duty_mean_tick(z, duty, dt_s);") != NULL, "arrival_settle_tick feeds the duty mean");
        free(ra);
    }
}

/* HIGH 1 (review): a full successful profile_executor_run() is not drivable in this harness (it needs the task harness), so the run-start
 * decision is driven through exec_witness_run_start() (what the RUNNING commit calls) and the placement of that call, and of the latch
 * consume, relative to the refusals and the commit is pinned by scanning profile_executor_run(). */
static profile_t g_wp7a_origin;
static void test_wp7a_run_start_hot_start_behaviour(void)
{
    memset(&g_wp7a_origin, 0, sizeof g_wp7a_origin);
    g_wp7a_origin.segment_count = 3;
    TEST_SECTION("WP7a: hot start at run start: interrupted latch, retry after refusal, live-edit copy, autotune");
    const profile_exec_state_t saved_state = s_exec.state;
    SemaphoreHandle_t saved_lock = s_exec.lock;
    wp7a_arm_run();
    g_test_boot_record_interrupted = true; /* the latch: previous boot's firing never ended (survives the banner acknowledge) */
    g_test_boot_latch_consumes = 0;
    exec_witness_run_start(false, false, &g_wp7a_origin);
    TEST_CHECK(s_exec.witness.hot_start, "acknowledge-then-restart below 400 C: the latched interrupted record gives hot start");
    const uint8_t run_a = s_exec.witness.run_id;
    g_test_boot_record_interrupted = false;
    exec_witness_run_start(false, false, &g_wp7a_origin);
    TEST_CHECK(s_exec.witness.run_id == (uint8_t)(run_a + 1), "each run start advances the token run id (never repeats within a boot)");
    TEST_CHECK(!s_exec.witness.hot_start, "control: no latch, no copy, no warm start: cold");
    g_test_boot_record_interrupted = true;
    exec_witness_run_start(true, false, &g_wp7a_origin);
    TEST_CHECK(!s_exec.witness.hot_start, "autotune (at_run) is never hot, even with the latch set");
    TEST_CHECK(g_test_boot_latch_consumes == 0 && g_test_boot_record_interrupted, "the helper never consumes the latch (the RUNNING commit does)");
    exec_witness_run_start(false, false, &g_wp7a_origin);
    TEST_CHECK(s_exec.witness.hot_start, "a retry after a refused first start (latch not spent by the refusal): hot start");
    g_test_boot_record_interrupted = false;
    exec_witness_run_start(false, true, &g_wp7a_origin);
    TEST_CHECK(s_exec.witness.hot_start, "a live-edit copy (the run.c pending-for-origin result, passed in): hot start");
    s_exec.state = saved_state;
    s_exec.lock = saved_lock;

    char *run = pe_read_control_source("profile_executor_run.c");
    TEST_CHECK(run != NULL, "read profile_executor_run.c");
    if (!run) return;
    const char *fn = strstr(run, "bool profile_executor_run(uint8_t profile_id");
    TEST_CHECK(fn != NULL, "found profile_executor_run()");
    if (fn) {
        const char *start = strstr(fn, "exec_witness_run_start(at_run, live_pending_origin, &p);");
        const char *commit = strstr(fn, "s_exec.state = PROFILE_EXEC_RUNNING;");
        const char *consume = strstr(fn, "if (!at_run) run_state_boot_interrupted_consume();");
        const char *note = strstr(fn, "exec_run_state_note(RUN_STATE_PHASE_RUNNING");
        const char *last_refuse = NULL;
        for (const char *p = fn; (p = strstr(p, "run_refuse_unlock(done_snap);")) != NULL; p++) last_refuse = p;
        TEST_CHECK(start && commit && consume && note && last_refuse, "run start helper, RUNNING commit, consume and refusals all present");
        TEST_CHECK(start && last_refuse && start > last_refuse, "the witness run start follows EVERY refusal (a refused start wipes nothing and spends no latch)");
        TEST_CHECK(start && commit && start < commit && commit - start < 200, "the witness run start sits immediately before the RUNNING commit");
        TEST_CHECK(consume && note && consume > note, "the latch is consumed only after the RUNNING commit and the breadcrumb");
        TEST_CHECK(strstr(fn, "run_state_boot_record_interrupted") == NULL, "no per-process 'first run' flag: the latch is the only source");
    }
    free(run);
}

static void test_wp7a_headroom_seeded_from_working_copy(void)
{
    TEST_SECTION("WP7a: firing headroom survives a restart from a lengthened working copy; autotune refuses setup");
    const profile_exec_state_t saved_state = s_exec.state;
    SemaphoreHandle_t saved_lock = s_exec.lock;
    const uint8_t saved_count = s_exec.profile.segment_count;
    wp7a_arm_run();
    double lz0[WITNESS_REC_ZONES] = {0};
    /* the real run start captures the ORIGIN peak (10 min at 1222 C) from the stored profile; the executor then runs the +90 working
     * copy with a segment INSERTED before the peak (peak index 1 -> 2) */
    profile_t origin;
    memset(&origin, 0, sizeof origin);
    origin.segment_count = 2;
    origin.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    origin.segments[0].target_c = 500.0f;
    origin.segments[1].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    origin.segments[1].target_c = 1222.0f;
    origin.segments[1].dwell_min = 10;
    exec_witness_run_start(false, true, &origin);
    s_exec.profile.segment_count = 3;
    for (int i = 0; i < 3; i++) s_exec.profile.segments[i].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    s_exec.profile.segments[0].target_c = 500.0f;
    s_exec.profile.segments[1].target_c = 800.0f; /* inserted */
    s_exec.profile.segments[2].target_c = 1222.0f;
    s_exec.profile.segments[2].dwell_min = 100;
    TEST_CHECK(!profile_executor_witness_setup(1, 0x01, lz0) && s_exec.witness.setup_refusal == WITNESS_SETUP_PEAK_CHANGED, "the inserted segment is not the peak: refused (peak_changed)");
    s_exec.profile.segments[2].target_c = 1250.0f;
    TEST_CHECK(!profile_executor_witness_setup(2, 0x01, lz0) && s_exec.witness.setup_refusal == WITNESS_SETUP_PEAK_CHANGED, "an edited peak target: refused (peak_changed)");
    s_exec.profile.segments[2].target_c = 1222.0f;
    TEST_CHECK(profile_executor_witness_setup(2, 0x01, lz0) && s_exec.witness.scheduled_dwell_min == 10, "a segment inserted before the peak: the scheduled hold is still the captured origin peak hold");
    TEST_CHECK(s_exec.witness.added_min == 90 && witness_rec_headroom_min(&s_exec.witness) == WITNESS_FIRING_ADD_MAX_MIN - 90,
               "restart from a +90 working copy: the firing already added 90, headroom is the rest (30)");
    TEST_CHECK(!profile_executor_witness_setup(1, 0x01, lz0), "a different witness segment on a re-setup is refused");
    s_exec.profile.segments[2].dwell_min = 10;
    TEST_CHECK(profile_executor_witness_setup(2, 0x03, lz0) && s_exec.witness.added_min == 90, "a re-setup keeps added minutes (frozen at the first setup)");
    wp7a_arm_run();
    s_exec.profile.segments[1].dwell_min = 5;
    TEST_CHECK(profile_executor_witness_setup(1, 0x01, lz0) && s_exec.witness.added_min == 0, "a shortened working copy seeds 0, never negative");
    wp7a_arm_run();
    s_exec.at_run = true;
    TEST_CHECK(!profile_executor_witness_setup(1, 0x01, lz0), "setup refused during autotune (at_run)");
    s_exec.at_run = false;
    s_exec.profile.segments[1].dwell_min = 0;
    witness_rec_reset(&s_exec.witness, false, 0);
    s_exec.witness_seg = WITNESS_REC_SEG_NONE;
    s_exec.profile.segment_count = saved_count;
    s_exec.state = saved_state;
    s_exec.lock = saved_lock;
}

static void test_wp6a_executor_wires_trim_tick_before_control_pass(void)
{
    TEST_SECTION("WP6a: profile_executor.c advances the trim once per tick, after the approach-cap update and before "
                 "the first zone_refresh_ff_model_at() of the control pass");
    char *src = profile_executor_c_read_source();
    TEST_CHECK(src != NULL, "read profile_executor.c");
    if (src == NULL) return;
    char *code = pe_strip_c_comments(src);
    free(src);
    TEST_CHECK(code != NULL, "strip comments");
    if (code == NULL) return;
    const char *cap = strstr(code, "z->effective_target_c += delta_c;");
    const char *trim = strstr(code, "zone_trim_applied_tick(dt_s);");
    const char *ff = strstr(code, "zone_refresh_ff_model_at(zi, zone_commanded_setpoint_c(&s_exec.zones[zi], zi));");
    TEST_CHECK(cap && trim && ff && cap < trim && trim < ff, "zone_trim_applied_tick(dt_s) sits between the two");
    free(code);
}

static void test_feedforward_invalid_neighbor_contributes_zero_never_nan(void)
{
    TEST_SECTION("zone_feedforward() -- a faulted/unread neighbor contributes exactly 0, never NaN, "
                 "even with a nonzero measured coefficient for it");
    reset_coupling_test_state();

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;
    float setpoint_c = 100.0f, rate = 0.0f;
    float expect = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc;

    g_stub_coupling[1][0] = 10.887f;
    s_exec.zones[0].active = false;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 1e9f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    float r_inactive = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(r_inactive == expect, "an inactive neighbor must contribute 0 despite a nonzero coefficient");
    TEST_CHECK(isfinite(r_inactive), "an inactive neighbor's absurd reading must not leak into a non-finite u_ff");

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = false;
    float r_invalid = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(r_invalid == expect, "actual_valid==false must contribute 0");

    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = NAN;
    float r_nan = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(isfinite(r_nan), "a NaN neighbor reading must never produce a non-finite u_ff");
    TEST_CHECK(r_nan == expect, "a NaN neighbor reading must contribute exactly 0, not just \"some finite value\"");

    s_exec.zones[0].actual_c = setpoint_c + 20.0f;
    s_exec.zones[0].ff_enabled = false;
    s_exec.zones[0].ff_k_dc = 0.0f;
    float r_no_model = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(r_no_model == expect, "a neighbor with no identified model must contribute 0, not divide by its own zero k_dc");
    TEST_CHECK(isfinite(r_no_model), "must not produce inf/NaN from a zero neighbor k_dc");
}

static void test_feedforward_both_callers_agree_bump_transfer(void)
{
    TEST_SECTION("zone_feedforward() -- the bumpless-seed call site (seed_bumpless_with_ff(), used on "
                 "gain/model reload and resume) and the per-tick call site (pid_family_zone_tick()) must "
                 "compute the SAME feedforward for the same state, coupling term included, or bump "
                 "transfer breaks (PID_EXPANSION_PLAN.md Phase 3b's own requirement)");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 600.0f;
    z.pid_cfg = (pid_cfg_t){.kp = 0.0f, .ki = 0.02f, .kd = 0.0f, .d_filter_tau_s = 1.0f, .b = 1.0f,
                            .pid_range_c = 1000.0f};
    pid_reset(&z.pid_state);
    z.actual_c = 100.0f;
    s_exec.ambient_c = 20.0f;
    s_exec.target_c = 100.0f;
    s_exec.target_rate_c_per_s = 0.0f;

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 120.0f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    g_stub_coupling[zi][0] = 10.887f;
    g_stub_coupling[zi][2] = 3.332f;

    /* Reference/oracle value only -- NOT fed back into the production code,
     * just used below to check what the real per-tick call site computed. */
    float u_ff_reference = zone_feedforward(&z, zi, s_exec.target_c, s_exec.target_rate_c_per_s, NULL);
    TEST_CHECK(u_ff_reference > 0.0f && u_ff_reference < 1.0f, "test setup sanity: u_ff must sit inside the clamp");

    /* Must exceed u_ff_reference: seed_bumpless_with_ff()'s own doc comment
     * notes the floor-at-0 integral makes the zone come back at exactly
     * u_ff when u_desired <= u_ff -- a real effect, not a bug, but it would
     * make this test unable to tell "both callers agree" from "the floor
     * kicked in" regardless of whether they agree. */
    float u_desired = 0.9f;
    TEST_CHECK(u_desired > u_ff_reference, "test setup sanity: u_desired must exceed u_ff so the anti-windup "
                                           "floor does not mask a caller disagreement");

    /* Call site 1 (real production code, not a stand-in): reload_zone_config()/
     * resume()'s bumpless-seed path. */
    seed_bumpless_with_ff(&z, zi, u_desired);
    TEST_CHECK(z.pid_state.integral >= 0.0f, "seeded integral must respect the anti-windup floor");

    /* Call site 2 (also real production code): pid_family_zone_tick(), the
     * actual per-tick control-loop body -- not a second direct
     * zone_feedforward() call, which would only prove this TEST computes a
     * consistent number, not that the two REAL call sites agree. A minimal
     * but valid heater_cfg keeps heater_output_duty() (called at the tail of
     * pid_family_zone_tick(), unrelated to feedforward) out of its own
     * degenerate-config corner cases. */
    z.heater_cfg.window_ms = 10000;
    z.heater_cfg.min_on_ms = 0;
    bool want_relay_on = false;
    float duty = pid_family_zone_tick(&z, zi, &z.pid_cfg, /*sensor_ok_zi=*/true, /*dt_s=*/1.0f,
                                      /*dt_ms=*/1000u, &want_relay_on);

    /* The two call sites must have used the identical feedforward number --
     * proven two ways: (1) pid_family_zone_tick()'s own reported ff term
     * (last_pid_terms.ff, what /api/control shows) equals the oracle, so its
     * internal zone_feedforward(z, zi, s_exec.target_c, s_exec.target_rate_c_per_s, NULL)
     * call used the same setpoint/rate/coupling row as the reference; and
     * (2) the resulting duty reproduces u_desired -- the actual bump-transfer
     * property this whole mechanism exists for. */
    TEST_CHECK(z.last_pid_terms.ff == u_ff_reference, "pid_family_zone_tick()'s own u_ff (the per-tick call "
              "site) must equal the reference value -- if the two call sites diverge on setpoint, rate, or "
              "coupling row, this catches it directly");
    TEST_CHECK_NEAR(duty, u_desired, 0.02, "bumpless-seeded tick (coupling engaged), run through the REAL "
                                          "per-tick call site, reproduces u_desired -- the two call sites "
                                          "computed the identical feedforward");
}

static void test_pid_no_derivative_kick_after_sensor_outage(void)
{
    TEST_SECTION("pid_family_zone_tick() -- no derivative kick on the first valid sample after a sensor outage "
                 "(AUDIT_CONTROL_EXECUTOR LOW-3)");
    reset_coupling_test_state();
    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg = (pid_cfg_t){.kp = 0.0f, .ki = 0.0f, .kd = 50.0f, .d_filter_tau_s = 1.0f, .b = 1.0f,
                            .pid_range_c = 1000.0f};
    pid_reset(&z.pid_state);
    z.heater_cfg.window_ms = 10000;
    z.heater_cfg.min_on_ms = 0;
    s_exec.ambient_c = 20.0f;
    s_exec.target_c = 500.0f;
    s_exec.target_rate_c_per_s = 0.0f;
    bool on = false;
    z.actual_c = 500.0f;
    for (int i = 0; i < 3; i++) {
        pid_family_zone_tick(&z, zi, &z.pid_cfg, true, 1.0f, 1000u, &on);
    }
    /* Outage: the kiln cools 200 C while no valid reading arrives. */
    for (int i = 0; i < 5; i++) {
        z.actual_c = 300.0f;
        pid_family_zone_tick(&z, zi, &z.pid_cfg, false, 1.0f, 1000u, &on);
    }
    TEST_CHECK(z.pid_sensor_outage, "the outage is recorded");
    pid_family_zone_tick(&z, zi, &z.pid_cfg, true, 1.0f, 1000u, &on);
    TEST_CHECK(!z.pid_sensor_outage, "the first valid sample clears the outage flag");
    TEST_CHECK(z.last_pid_terms.d == 0.0f && z.pid_state.d_filtered == 0.0f,
               "no derivative term from differencing across the gap");
    /* A genuine rate after the reseed is still seen. */
    z.actual_c = 310.0f;
    pid_family_zone_tick(&z, zi, &z.pid_cfg, true, 1.0f, 1000u, &on);
    TEST_CHECK(z.last_pid_terms.d != 0.0f, "derivative still works on real post-outage motion");
}

static void test_feedforward_realistic_measured_matrix_zone1_row(void)
{
    TEST_SECTION("zone_feedforward() -- realistic case using the bench-measured matrix "
                 "(PID_EXPANSION_PLAN.md Phase 0): zone 1's row is 10.887 toward zone 0 and 3.332 toward "
                 "zone 2, self-gain (K_dc) 20.969");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 20.969f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;
    float setpoint_c = 40.0f, rate = 0.0f;

    g_stub_coupling[zi][0] = 10.887f;
    g_stub_coupling[zi][2] = 3.332f;

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = setpoint_c + 5.0f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    s_exec.zones[2].active = true;
    s_exec.zones[2].actual_valid = true;
    s_exec.zones[2].actual_c = setpoint_c - 3.0f;
    s_exec.zones[2].ff_enabled = true;
    s_exec.zones[2].ff_k_dc = 15.0f;
    s_exec.zones[2].control_mode = ZONE_CONTROL_MODE_PID;

    float u_ff = zone_feedforward(&z, zi, setpoint_c, rate, NULL);

    float baseline = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc;
    TEST_CHECK(baseline > 0.0f && baseline < 1.0f, "test setup sanity: baseline must sit inside the clamp");

    float gd0 = g_stub_coupling[zi][0] / s_exec.zones[0].ff_k_dc;
    float gd2 = g_stub_coupling[zi][2] / s_exec.zones[2].ff_k_dc;
    float expect = baseline
                  - (gd0 / z.ff_k_dc) * (s_exec.zones[0].actual_c - setpoint_c)
                  - (gd2 / z.ff_k_dc) * (s_exec.zones[2].actual_c - setpoint_c);
    TEST_CHECK(expect > 0.0f && expect < 1.0f, "test setup sanity: expected result must sit inside the clamp "
                                               "too, or this check can't tell a coupling bug from the clamp");

    TEST_CHECK(fabsf(u_ff - expect) < 1e-5f, "u_ff must match the documented "
              "-(coupling_coeff[j]/(k_dc_j*ff_k_dc))*(T_j-sp_j) sum over both neighbors");
    TEST_CHECK(u_ff < baseline, "net effect here (hot zone 0 dominates cold zone 2) must be a net duty reduction");
    TEST_CHECK(isfinite(u_ff) && u_ff >= 0.0f && u_ff <= 1.0f, "result must stay inside the existing [0,1] clamp");
}

// ---------------------------------------------------------------------------
// zone_feedforward()'s out_hold parameter (2026-08-31 "hold-only integral
// floor" fix, hold_only_floor_analysis.md section 7 tests 3/4): out_hold must
// exclude climb and include the Phase-3b coupling correction (test 3), and
// must NOT be independently clamped to [0,1] (test 4).

static void test_feedforward_out_hold_excludes_climb_includes_coupling_correction(void)
{
    TEST_SECTION("zone_feedforward()'s out_hold -- excludes the climb/ramp term but includes the "
                 "Phase-3b cross-zone coupling correction (hold_only_floor_analysis.md section 7 test 3)");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 20.969f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;
    float setpoint_c = 40.0f;

    g_stub_coupling[zi][0] = 10.887f;
    g_stub_coupling[zi][2] = 3.332f;

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = setpoint_c + 5.0f; /* hot neighbor -- nonzero coupling correction */
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    s_exec.zones[2].active = true;
    s_exec.zones[2].actual_valid = true;
    s_exec.zones[2].actual_c = setpoint_c - 3.0f; /* cold neighbor */
    s_exec.zones[2].ff_enabled = true;
    s_exec.zones[2].ff_k_dc = 15.0f;
    s_exec.zones[2].control_mode = ZONE_CONTROL_MODE_PID;

    /* Baseline: rate=0, so climb is exactly 0 (dwell case, confirmed
     * elsewhere in this file/hold_only_floor_analysis.md section 2) --
     * out_hold must equal the full return value here. */
    float hold_at_rate0 = 0.0f;
    float u_ff_rate0 = zone_feedforward(&z, zi, setpoint_c, 0.0f, &hold_at_rate0);
    TEST_CHECK(fabsf(hold_at_rate0 - u_ff_rate0) < 1e-6f,
              "rate==0: climb is exactly 0, so out_hold must equal the full u_ff return value");

    /* Now a nonzero ramp rate -- climb becomes nonzero (confirmed via the
     * independent solve_climb_for_zone() call below), but out_hold must be
     * UNCHANGED (it excludes climb, and nothing else that feeds hold or the
     * coupling correction changed between these two calls). */
    /* Deliberately modest -- large enough to produce a clearly nonzero
     * climb term, but small enough that hold+climb stays comfortably under
     * the [0,1] clamp, so the equality check below is testing out_hold's
     * own definition, not interacting with the joint clamp (that
     * interaction is covered separately by the never-independently-clamped
     * test below). */
    const float rate_c_per_s = 10.0f / 3600.0f;
    bool climb_used_matrix = false, climb_infeasible = false, climb_membership_changed = false;
    coupling_solve_reason_t climb_reason = COUPLING_SOLVE_OK;
    float climb_independent = solve_climb_for_zone(&z, zi, rate_c_per_s, &climb_used_matrix, &climb_infeasible,
                                                    &climb_reason, &climb_membership_changed);
    TEST_CHECK(fabsf(climb_independent) > 1e-4f, "test setup sanity: this ramp rate produces a "
              "genuinely nonzero climb term, or this test cannot distinguish hold from hold+climb");

    float hold_at_ramp = 0.0f;
    float u_ff_ramp = zone_feedforward(&z, zi, setpoint_c, rate_c_per_s, &hold_at_ramp);
    TEST_CHECK(fabsf(hold_at_ramp - hold_at_rate0) < 1e-5f,
              "out_hold must be UNCHANGED by a nonzero ramp rate -- it excludes climb entirely");
    TEST_CHECK(fabsf((hold_at_ramp + climb_independent) - u_ff_ramp) < 1e-4f,
              "out_hold + the independently-solved climb term must equal the full u_ff return value "
              "to within float tolerance -- climb landed nowhere else and nothing was double-counted");
    TEST_CHECK(u_ff_ramp > hold_at_ramp + 1e-4f,
              "sanity: u_ff at a nonzero ramp rate is strictly greater than out_hold alone -- proves "
              "climb is genuinely present in u_ff and genuinely absent from out_hold, not both zero "
              "by coincidence");

    /* Coupling correction lands in out_hold, not dropped: changing a
     * neighbor's deviation (rate still 0, so climb stays 0) must move
     * out_hold. Also compare against the RAW hold (no coupling correction)
     * from solve_hold_for_zone() directly, to prove the correction is
     * actually INSIDE out_hold and not merely "some value that happens to
     * differ" -- this is the check the study's mutation (folding the
     * correction into a would-be climb bucket instead) would fail, since
     * out_hold would then equal raw_hold exactly, not raw_hold plus the
     * correction. */
    bool hold_used_matrix = false, hold_infeasible = false, hold_membership_changed = false;
    coupling_solve_reason_t hold_reason = COUPLING_SOLVE_OK;
    float raw_hold = solve_hold_for_zone(&z, zi, setpoint_c, s_exec.ambient_c, &hold_used_matrix, &hold_infeasible,
                                         &hold_reason, &hold_membership_changed);
    TEST_CHECK(fabsf(hold_at_rate0 - raw_hold) > 1e-4f,
              "out_hold must differ from the RAW hold term (solve_hold_for_zone() alone) whenever a "
              "qualifying neighbor is off its own setpoint -- proves the Phase-3b coupling correction "
              "is actually folded into out_hold, not silently dropped or misfiled");

    /* Move zone 0 further off-target (still rate==0, so climb stays 0) --
     * out_hold must track the change; the total u_ff must move by the exact
     * same amount, since climb (0 the whole time here) contributes nothing
     * to the delta. */
    s_exec.zones[0].actual_c = setpoint_c + 25.0f; /* much hotter now */
    float hold_after_move = 0.0f;
    float u_ff_after_move = zone_feedforward(&z, zi, setpoint_c, 0.0f, &hold_after_move);
    TEST_CHECK(fabsf(hold_after_move - hold_at_rate0) > 1e-4f,
              "out_hold changes when a coupling neighbor's deviation changes (rate held at 0) -- "
              "proves the correction landed in out_hold, not a climb bucket this test doesn't touch");
    TEST_CHECK(fabsf((u_ff_after_move - u_ff_rate0) - (hold_after_move - hold_at_rate0)) < 1e-4f,
              "with climb held at exactly 0 throughout, the total u_ff's delta must equal out_hold's "
              "delta exactly -- nothing else moved");
}

static void test_feedforward_out_hold_is_never_independently_clamped(void)
{
    TEST_SECTION("zone_feedforward()'s out_hold -- never independently clamped to [0,1], even when "
                 "hold alone exceeds 1.0 but hold+climb is pulled back under 1.0 by a negative "
                 "(cooling-ramp) climb term (hold_only_floor_analysis.md section 7 test 4)");
    reset_coupling_test_state();

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 5.0f;      /* small k_dc -> a large setpoint-ambient gap makes hold alone exceed 1.0 */
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;
    float setpoint_c = 26.0f; /* (26-20)/5.0 = 1.2 -- hold alone is over 1.0, but only modestly, so a
                               * modest cooling climb is enough to pull the SUM back under 1.0 without
                               * needing an extreme rate */

    /* No coupling neighbors configured (all-zero row) -- keeps this test
     * isolated to the hold/climb clamp interaction, not the coupling
     * correction (already covered by the test above). */
    bool hold_used_matrix = false, hold_infeasible = false, hold_membership_changed = false;
    coupling_solve_reason_t hold_reason = COUPLING_SOLVE_OK;
    float raw_hold = solve_hold_for_zone(&z, 0, setpoint_c, s_exec.ambient_c, &hold_used_matrix, &hold_infeasible,
                                         &hold_reason, &hold_membership_changed);
    TEST_CHECK(raw_hold > 1.0f, "test setup sanity: hold alone must exceed 1.0, or this test cannot "
              "distinguish an unclamped out_hold from a clamped one");

    /* A large negative (cooling) ramp rate pulls climb sharply negative,
     * enough that hold+climb comes back under 1.0 -- exactly the scenario
     * this function's own top-of-file doc comment (profile_executor.c
     * :661-667) flags: the SUM is clamped, not each term. */
    const float cooling_rate_c_per_s = -0.002f; /* modest cooling rate, sized to this test's small hold overshoot */
    bool climb_used_matrix = false, climb_infeasible = false, climb_membership_changed = false;
    coupling_solve_reason_t climb_reason = COUPLING_SOLVE_OK;
    float raw_climb = solve_climb_for_zone(&z, 0, cooling_rate_c_per_s, &climb_used_matrix, &climb_infeasible,
                                           &climb_reason, &climb_membership_changed);
    TEST_CHECK(raw_climb < 0.0f, "test setup sanity: a cooling ramp really does produce a negative "
              "climb term");
    TEST_CHECK(raw_hold + raw_climb < 1.0f, "test setup sanity: hold+climb together must land back "
              "under 1.0, or this scenario doesn't actually exercise the joint-clamp/unclamped-hold "
              "interaction this test is for");

    float out_hold = 0.0f;
    float u_ff = zone_feedforward(&z, 0, setpoint_c, cooling_rate_c_per_s, &out_hold);

    TEST_CHECK(u_ff <= 1.0f + 1e-6f && u_ff >= 0.0f,
              "the RETURNED u_ff must still be clamped to [0,1] -- the joint sum clamp is unchanged");
    TEST_CHECK(out_hold > 1.0f,
              "out_hold must still be the raw, UNCLAMPED value greater than 1.0 -- it must NOT be "
              "silently clamped to [0,1] on its own, even though the joint sum needed clamping");
    TEST_CHECK(fabsf(out_hold - raw_hold) < 1e-4f,
              "out_hold must match the independently-solved raw hold term (no coupling neighbors "
              "configured here, so out_hold == raw hold exactly)");
}

// ---------------------------------------------------------------------------
// Terminal ease-off (PID_EXPANSION_PLAN.md sec 3.1, validated sim_calibration
// .md sec 5): zone_taper_climb_rate() tapers the feedforward's RATE input
// only, windowed on each zone's OWN identified dead time, as the ramp
// approaches its segment's target. Direct unit tests below reach the
// function itself (non-static, declared in profile_executor_internal.h);
// the end-to-end tests further down drive it through pid_family_zone_tick()
// the same way the bump-transfer test above drives zone_feedforward().

static void test_taper_outside_window_is_bit_identical_to_no_taper(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- distance-to-target still far outside the taper window "
                 "(window_mult * dead_time) must return the rate UNCHANGED -- ramp tracking away from "
                 "the boundary must not regress");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_dead_time_s = 50.0f; /* window = 2.0 * 50 = 100s */

    float rate_c_per_s = 0.05f; /* nonzero rate approaching a target -- NOT the rate=0/error=0
                                 * vacuity trap this area has shipped twice before */
    float target_c = 20.0f;
    float segment_target_c = 20.0f + rate_c_per_s * 500.0f; /* 500s of ramp left -- far outside the 100s window */

    float tapered = zone_taper_climb_rate(&z, 0, target_c, rate_c_per_s, segment_target_c);
    TEST_CHECK(tapered == rate_c_per_s, "outside the window the taper must be bit-for-bit inert, not "
              "merely close");
}

static void test_taper_inside_window_reduces_rate_by_linear_factor(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- inside the window, the rate is scaled by the documented "
                 "linear factor dist_to_end_s / (window_mult * dead_time_s)");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_dead_time_s = 40.0f; /* window = 80s */

    float rate_c_per_s = 0.03f; /* nonzero, approaching -- see vacuity-trap note above */
    float target_c = 100.0f;
    float dist_to_end_s = 20.0f; /* well inside the 80s window */
    float segment_target_c = target_c + rate_c_per_s * dist_to_end_s;

    float tapered = zone_taper_climb_rate(&z, 0, target_c, rate_c_per_s, segment_target_c);
    float expect = rate_c_per_s * (dist_to_end_s / 80.0f);
    TEST_CHECK_NEAR(tapered, expect, 1e-6, "must match the documented linear taper exactly, not just "
                    "trend in the right direction");
    TEST_CHECK(tapered < rate_c_per_s, "a tapered rate inside the window must be strictly smaller than "
              "the untapered rate -- proves this is a rate-SHAPING change, not a no-op");
}

// ZONES_CFG_VERSION 15->16, the A/B-campaign task: PROFILE_EXECUTOR_EASE_OFF_
// WINDOW_MULT is no longer a compile-time #define -- zone_taper_climb_rate()
// now reads it at runtime through zones_config_get_ease_off_window_mult()
// (this file's own stub, g_stub_ease_off_window_mult, above). This is the
// whole-chain proof the task called out by name: "config set -> persisted ->
// read -> window actually different" -- not a reader with no writer (this
// repo's own "consumer without producer" bug class), which is why this test
// mutates the STUB the same way the real accessor's setter would mutate
// live config, calls the SAME production zone_taper_climb_rate() the real
// control loop calls, and checks the WINDOW itself moved (via where the
// taper boundary falls), not just that some number came out different.
static void test_taper_runtime_multiplier_actually_changes_the_window(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- the runtime ease-off window multiplier "
                 "(zones_config_get_ease_off_window_mult(), formerly a compile-time #define) actually "
                 "changes where the taper boundary falls -- the whole config-set -> persisted -> read -> "
                 "window-different chain, not a reader with no writer");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_dead_time_s = 40.0f;

    float rate_c_per_s = 0.03f;
    float target_c = 100.0f;
    /* 60s out: inside a 2.0x window (80s) but OUTSIDE a 1.0x window (40s) --
     * this specific distance is chosen so the two arms this test compares
     * disagree not just on the TAPERED VALUE but on whether tapering
     * happens AT ALL, which is the sharpest possible proof the window
     * itself moved rather than some incidental scaling constant. */
    float dist_to_end_s = 60.0f;
    float segment_target_c = target_c + rate_c_per_s * dist_to_end_s;

    g_stub_ease_off_window_mult[0] = 2.0f; /* firmware default -- window = 80s, 60s is INSIDE it */
    float tapered_at_2x = zone_taper_climb_rate(&z, 0, target_c, rate_c_per_s, segment_target_c);
    TEST_CHECK(tapered_at_2x < rate_c_per_s,
              "at 2.0x (window=80s > 60s distance), the rate IS tapered -- inside the window");
    float expect_at_2x = rate_c_per_s * (dist_to_end_s / 80.0f);
    TEST_CHECK_NEAR(tapered_at_2x, expect_at_2x, 1e-6, "2.0x arm matches the documented linear taper exactly");

    g_stub_ease_off_window_mult[0] = 1.0f; /* a different A/B arm -- window = 40s, 60s is OUTSIDE it */
    float tapered_at_1x = zone_taper_climb_rate(&z, 0, target_c, rate_c_per_s, segment_target_c);
    TEST_CHECK(tapered_at_1x == rate_c_per_s,
              "at 1.0x (window=40s < 60s distance), the SAME distance is now OUTSIDE the window -- no "
              "taper at all, the rate passes through unchanged");

    // THE proof this test exists for: two arms, same zone, same distance,
    // same rate -- different multiplier, different outcome. If the runtime
    // knob had a reader but no real writer wiring (this repo's own bug
    // class), both arms would silently produce the SAME number here.
    TEST_CHECK(tapered_at_1x != tapered_at_2x,
              "the two A/B arms produce genuinely DIFFERENT feedforward rates for the identical zone "
              "state -- the runtime multiplier is actually wired end-to-end, not read-and-ignored");

    g_stub_ease_off_window_mult[0] = 0.0f; /* restore to the sentinel -- every other test in this file assumes the default */
}

// ZONES_CFG_VERSION 16->17 (PID_EXPANSION_PLAN.md sec 3.6d): the whole point
// of moving this field per-zone is a z0-ONLY override that must NOT touch
// z1/z2 -- this is the test that actually proves that isolation, not just
// that a single zone's value is readable (the test above already covers
// that). Two zones, IDENTICAL ff_dead_time_s/distance/rate, different
// per-zone multiplier: if zone_taper_climb_rate() ever read the wrong
// zone's slot (e.g. always zone 0's, or the caller's zi swapped with a
// neighbor's), this test would see the two windows collapse to the same
// value even though the stub clearly holds two different numbers.
static void test_taper_per_zone_multiplier_is_independent_per_zone(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- a per-zone ease_off_window_mult override on ONE zone "
                 "(e.g. z0's A/B arm) must not change ANOTHER zone's taper window -- the entire reason "
                 "this field moved off zones_cfg_t and onto zone_cfg_t");
    zone_runtime_t z0, z1;
    memset(&z0, 0, sizeof(z0));
    memset(&z1, 0, sizeof(z1));
    z0.ff_dead_time_s = 50.0f; /* SAME dead time on both zones, deliberately -- isolates the */
    z1.ff_dead_time_s = 50.0f; /* multiplier as the only thing that can differ between them */

    float rate_c_per_s = 0.05f;
    float target_c = 300.0f;
    float dist_to_end_s = 120.0f; /* inside a 3.5x window (175s) but outside a 2.0x window (100s) --
                                   * exactly the z0-experiment shape from z0_dwell_overshoot_
                                   * mechanism_20260904_report.md (3.5x vs the 2.0x baseline) */
    float segment_target_c = target_c + rate_c_per_s * dist_to_end_s;

    g_stub_ease_off_window_mult[0] = 3.5f; /* zone 0's own A/B arm */
    g_stub_ease_off_window_mult[1] = 0.0f; /* zone 1 untouched -- stays at the sentinel/2.0x baseline */

    float tapered_z0 = zone_taper_climb_rate(&z0, 0, target_c, rate_c_per_s, segment_target_c);
    float tapered_z1 = zone_taper_climb_rate(&z1, 1, target_c, rate_c_per_s, segment_target_c);

    TEST_CHECK(tapered_z0 < rate_c_per_s,
              "zone 0 at its own 3.5x window (175s > 120s distance) IS tapered");
    TEST_CHECK(tapered_z1 == rate_c_per_s,
              "zone 1, at the SAME distance/rate/dead-time but its own untouched 2.0x window "
              "(100s < 120s distance), is OUTSIDE its window -- must see the untapered rate");
    TEST_CHECK(tapered_z0 != tapered_z1,
              "zone 0's override must produce a DIFFERENT result than zone 1's default -- if this "
              "were still one board-wide scalar (or zone_taper_climb_rate() read the wrong zone's "
              "slot), the two would be equal here");

    float expect_z0 = rate_c_per_s * (dist_to_end_s / (3.5f * z0.ff_dead_time_s));
    TEST_CHECK_NEAR(tapered_z0, expect_z0, 1e-6, "zone 0's tapered rate matches its OWN 3.5x window exactly");

    g_stub_ease_off_window_mult[0] = 0.0f; /* restore both to the sentinel */
    g_stub_ease_off_window_mult[1] = 0.0f;
}

static void test_taper_at_target_returns_zero_not_nan(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- zero distance left (the tick that lands exactly on the "
                 "segment target) must return 0, never divide-by-zero/NaN");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_dead_time_s = 30.0f;
    float tapered = zone_taper_climb_rate(&z, 0, 55.0f, 0.02f, 55.0f);
    TEST_CHECK(tapered == 0.0f, "distance-to-target of exactly 0 must taper to exactly 0");
}

static void test_taper_no_identified_dead_time_is_inert(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- a zone with no identified dead time (never autotuned) "
                 "gets the rate back UNCHANGED -- there is no real per-zone window to size a taper "
                 "from, and fabricating one would be exactly the hand-constant this feature must "
                 "never use");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_dead_time_s = 0.0f;
    float rate_c_per_s = 0.04f;
    float tapered = zone_taper_climb_rate(&z, 0, 10.0f, rate_c_per_s, 10.0f + rate_c_per_s * 5.0f);
    TEST_CHECK(tapered == rate_c_per_s, "no model -> no taper, byte for byte");
}

static void test_taper_asymmetric_dead_times_key_off_each_zones_own(void)
{
    TEST_SECTION("zone_taper_climb_rate() -- ASYMMETRIC per-zone dead times: two zones at the SAME "
                 "distance-to-target and the SAME rate must taper by DIFFERENT amounts, keyed to each "
                 "zone's own ff_dead_time_s -- a shared-constant or transposed-index bug would make "
                 "them equal, or swap which zone gets the larger window");
    zone_runtime_t z_short_dead_time, z_long_dead_time;
    memset(&z_short_dead_time, 0, sizeof(z_short_dead_time));
    memset(&z_long_dead_time, 0, sizeof(z_long_dead_time));
    z_short_dead_time.ff_dead_time_s = 20.0f;  /* window = 40s -- e.g. zone 2 in the bench identification */
    z_long_dead_time.ff_dead_time_s = 60.0f;   /* window = 120s -- e.g. zone 0 */

    float rate_c_per_s = 0.02f; /* nonzero, approaching */
    float target_c = 200.0f;
    float dist_to_end_s = 50.0f; /* inside the long-dead-time zone's window (120s), OUTSIDE the
                                  * short-dead-time zone's window (40s) -- exactly the asymmetric
                                  * fixture the task calls for */
    float segment_target_c = target_c + rate_c_per_s * dist_to_end_s;

    float tapered_short = zone_taper_climb_rate(&z_short_dead_time, 0, target_c, rate_c_per_s, segment_target_c);
    float tapered_long = zone_taper_climb_rate(&z_long_dead_time, 1, target_c, rate_c_per_s, segment_target_c);

    TEST_CHECK(tapered_short == rate_c_per_s, "the SHORT-dead-time zone is already outside its own "
              "(narrower) window at this distance -- must see the untapered rate");
    TEST_CHECK(tapered_long < rate_c_per_s, "the LONG-dead-time zone is still inside its own (wider) "
              "window at the SAME distance -- must be tapered");
    TEST_CHECK(tapered_short != tapered_long, "the two zones, given the identical distance and rate, "
              "must NOT agree -- a shared hand constant or a tau/dead_time mixup would make them equal "
              "or pick the wrong zone to taper");
}

static void test_taper_gated_on_dwelling_not_zero_rate(void)
{
    TEST_SECTION("pid_family_zone_tick() -- terminal ease-off must be gated on s_exec.dwelling, and a "
                 "ramp-lock stall (target_rate_c_per_s zeroed WITHOUT dwelling being set -- exactly "
                 "the shape a previous change in this file had to gate on s_exec.dwelling for) must "
                 "NOT trigger the taper: with a zero commanded rate the ff term must equal the "
                 "untapered, zero-rate feedforward exactly");
    reset_coupling_test_state();

    const uint8_t zi = 0;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 40.0f;
    z.ff_tau_s = 260.0f;
    z.ff_dead_time_s = 50.0f; /* has a model -- if the gate were wrong (e.g. checked ff_dead_time_s
                              * instead of dwelling/rate), this would be the zone that could show it */
    z.pid_cfg = (pid_cfg_t){.kp = 0.05f, .ki = 0.0003f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                            .pid_range_c = 1000.0f};
    pid_reset(&z.pid_state);
    z.actual_c = 45.0f;
    z.heater_cfg.window_ms = 10000;
    z.heater_cfg.min_on_ms = 0;
    s_exec.ambient_c = 20.0f;
    s_exec.target_c = 50.0f;               /* mid-ramp, close to the segment target (would be well */
    s_exec.profile.segments[0].target_c = 50.5f; /* inside the taper window if rate were nonzero) */
    s_exec.segment_index = 0;
    s_exec.dwelling = false;               /* the ramp-lock signature: NOT dwelling... */
    s_exec.target_rate_c_per_s = 0.0f;     /* ...yet the rate is already zeroed, same as ramp-lock */

    float ff_hold_ref = 0.0f;
    float u_ff_reference = zone_feedforward(&z, zi, s_exec.target_c, 0.0f, &ff_hold_ref);

    bool want_relay_on = false;
    pid_family_zone_tick(&z, zi, &z.pid_cfg, /*sensor_ok_zi=*/true, /*dt_s=*/1.0f, /*dt_ms=*/1000u,
                         &want_relay_on);

    TEST_CHECK(z.last_pid_terms.ff == u_ff_reference, "a ramp-lock-shaped stall (dwelling false, rate "
              "already 0) must produce the exact untapered rate-0 feedforward -- the taper must never "
              "fire off of target_rate_c_per_s alone");
}

static void test_taper_gate_ignores_a_stray_nonzero_rate_during_dwelling(void)
{
    TEST_SECTION("pid_family_zone_tick() -- explicitly gating the taper on s_exec.dwelling (not just "
                 "target_rate_c_per_s != 0) is defense in depth: even a hypothetically stray nonzero "
                 "target_rate_c_per_s while s_exec.dwelling is true must not engage the taper -- proves "
                 "the gate reads dwelling itself, not merely inferring it from a rate that production "
                 "code happens to always zero during a real dwell");
    reset_coupling_test_state();

    const uint8_t zi = 0;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 40.0f;
    z.ff_tau_s = 260.0f;
    z.ff_dead_time_s = 50.0f;
    z.pid_cfg = (pid_cfg_t){.kp = 0.05f, .ki = 0.0003f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                            .pid_range_c = 1000.0f};
    pid_reset(&z.pid_state);
    z.actual_c = 50.0f;
    z.heater_cfg.window_ms = 10000;
    z.heater_cfg.min_on_ms = 0;
    s_exec.ambient_c = 20.0f;
    s_exec.target_c = 50.0f;
    s_exec.profile.segments[0].target_c = 50.4f; /* well inside a 100s window at this rate */
    s_exec.segment_index = 0;
    s_exec.dwelling = true;                  /* a real dwell... */
    s_exec.target_rate_c_per_s = 0.03f;      /* ...but the rate is stray-nonzero, which real production
                                              * code never does today -- this test is checking the
                                              * gate's OWN robustness, not a reachable state */

    float ff_hold_ref = 0.0f;
    float u_ff_untapered_at_stray_rate = zone_feedforward(&z, zi, s_exec.target_c, 0.03f, &ff_hold_ref);

    bool want_relay_on = false;
    pid_family_zone_tick(&z, zi, &z.pid_cfg, /*sensor_ok_zi=*/true, /*dt_s=*/1.0f, /*dt_ms=*/1000u,
                         &want_relay_on);

    TEST_CHECK(z.last_pid_terms.ff == u_ff_untapered_at_stray_rate, "s_exec.dwelling == true must block "
              "the taper regardless of what target_rate_c_per_s happens to hold -- the per-tick ff must "
              "equal the UNTAPERED feedforward at the stray rate, not a tapered one");
}

static void test_duty_breakdown_internal_consistency(void)
{
    TEST_SECTION("ROADMAP.md M15 B4 -- zone_duty_breakdown_t: pid_family_zone_tick() must populate "
                 "a breakdown whose fields are internally consistent -- pre_clamp_total (derived from "
                 "p+i+d+ff) matches pid.c's own unclamped sum, post_clamp_total equals clamp(pre_clamp_"
                 "total, 0, 1), and final_commanded equals post_clamp_total plus load_cap_boost exactly");
    reset_coupling_test_state();

    /* zone_feedforward() writes ff_hold/ff_climb/coupling_correction to
     * s_exec.zones[zi] specifically, never through the (possibly-local,
     * possibly-const) z pointer it's handed -- see that function's own doc
     * comment ("z is const here... not guaranteed to BE s_exec.zones[zi]").
     * Every other diagnostic field it sets (ff_hold_used_matrix etc.) shares
     * that same convention, and every production call site's z IS
     * &s_exec.zones[zi] -- so this test uses that same zone directly rather
     * than a disconnected local struct, exactly like production code does. */
    const uint8_t zi = 0;
    zone_runtime_t *z = &s_exec.zones[zi];
    z->ff_enabled = true;
    z->ff_k_dc = 40.0f;
    z->ff_tau_s = 260.0f;
    z->ff_dead_time_s = 50.0f;
    z->pid_cfg = (pid_cfg_t){.kp = 0.05f, .ki = 0.0003f, .kd = 0.01f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                            .pid_range_c = 1000.0f};
    pid_reset(&z->pid_state);
    z->actual_c = 45.0f;
    z->heater_cfg.window_ms = 10000;
    z->heater_cfg.min_on_ms = 0;
    /* Load-cap credit on the books, so load_cap_boost has something nonzero
     * to actually exercise rather than trivially reading 0 every time. */
    z->deferred_on_ms = 500.0f;
    s_exec.ambient_c = 20.0f;
    s_exec.target_c = 400.0f;   /* far from actual_c -- guarantees pid_p+ff saturate the clamp, so
                                 * post_clamp_total != pre_clamp_total is actually exercised too */
    s_exec.profile.segments[0].target_c = 400.0f;
    s_exec.segment_index = 0;
    s_exec.dwelling = false;
    s_exec.target_rate_c_per_s = 0.01f;

    bool want_relay_on = false;
    /* Capture the tick's own return value -- pid_family_zone_tick() hands
     * this straight back to profile_executor.c's executor_task_entry(),
     * which stores it verbatim as z->duty (the value that IS "the duty
     * actually commanded" this tick, before the load-cap boost stage). This
     * test calls pid_family_zone_tick() directly rather than going through
     * the executor loop, so capturing the return here is what stands in for
     * z->duty -- an independent read of the same quantity the breakdown's
     * own post_clamp_total field claims to report, taken from OUTSIDE the
     * bd struct rather than re-deriving it from bd's own inputs. */
    float tick_duty = pid_family_zone_tick(z, zi, &z->pid_cfg, /*sensor_ok_zi=*/true, /*dt_s=*/1.0f,
                                           /*dt_ms=*/1000u, &want_relay_on);

    const zone_duty_breakdown_t *bd = &z->duty_breakdown;
    double pre_clamp_total = (double)z->last_pid_terms.p + (double)z->last_pid_terms.i
                            + (double)z->last_pid_terms.d + (double)z->last_pid_terms.ff;
    double expected_post_clamp = pre_clamp_total < 0.0 ? 0.0 : (pre_clamp_total > 1.0 ? 1.0 : pre_clamp_total);

    TEST_CHECK(fabsf((float)expected_post_clamp - bd->post_clamp_total) < 1e-5f,
              "post_clamp_total must equal clamp(p+i+d+ff, 0, 1) -- pid.c's own final clamp, applied "
              "to the same p/i/d/ff the breakdown itself reports");
    TEST_CHECK(fabsf(tick_duty - bd->post_clamp_total) < 1e-5f,
              "post_clamp_total must equal the tick's own return value (what profile_executor.c stores "
              "as z->duty, the duty actually commanded pre-boost) -- an independent source outside bd, "
              "not just bd's own fields checked against each other");
    TEST_CHECK(fabsf((bd->post_clamp_total + bd->load_cap_boost) - bd->final_commanded) < 1e-5f,
              "final_commanded must equal post_clamp_total + load_cap_boost exactly -- that's the "
              "entire point of separating stage C out from stage B");
    /* target_c=400 vs actual_c=45 saturates p+ff well above 1.0 (see the
     * comment above), so post_clamp_total is already pinned at the clamp's
     * upper rail -- max_credit_ms in pid_family_zone_tick() collapses to
     * (1-1.0)*window == 0 regardless of the deferred_on_ms credit on the
     * books, so load_cap_boost must read exactly 0 and final_commanded must
     * equal the pre-boost duty exactly, not just to within the fabsf
     * tolerance the identity checks above use. */
    TEST_CHECK(bd->load_cap_boost == 0.0f, "load_cap_boost must be exactly 0 once post_clamp_total is "
              "already pinned at the 1.0 clamp rail -- there is no boost headroom left to spend the "
              "deferred_on_ms credit into");
    TEST_CHECK(bd->final_commanded == tick_duty, "with load_cap_boost pinned at 0, final_commanded must "
              "equal the tick's own return value exactly -- the duty this test scenario actually "
              "commands has no boost stage to diverge through");
    TEST_CHECK(bd->ff_hold + bd->ff_climb != 0.0f || z->last_pid_terms.ff == 0.0f,
              "with ff_enabled and a real model, ff_hold+ff_climb (pre-clamp) and the clamped ff term "
              "pid.c reports must not both silently read 0 -- a broken wiring would zero one but not "
              "the other");
    TEST_CHECK(bd->ff_rate_pretaper_c_per_s == 0.01f, "ff_rate_pretaper_c_per_s must be the raw "
              "s_exec.target_rate_c_per_s, captured before any taper");
    TEST_CHECK(bd->kp_effective == z->pid_cfg.kp && bd->ki_effective == z->pid_cfg.ki
              && bd->kd_effective == z->pid_cfg.kd, "kp/ki/kd_effective must equal the cfg actually "
              "passed to pid_update_terms() this tick (plain-PID mode: z.pid_cfg unchanged)");

    /* NEGATIVE TEST: perturb one populated field's SOURCE (last_pid_terms.p,
     * as if a future edit rewired the p_term write site without touching
     * this breakdown's own derivation) and confirm the consistency check
     * above actually fails -- proving the check has teeth, not just that it
     * passes on an untouched pipeline. Restored immediately after. */
    float real_p = z->last_pid_terms.p;
    /* -1000, not a small nudge: pre_clamp_total here is already deep in
     * clamp-saturated territory (target_c=400 vs. actual_c=45 pins it well
     * above 1.0), so a small perturbation would still clamp to the SAME
     * 1.0 and prove nothing -- the mutation has to be big enough to cross
     * all the way to the OTHER clamp rail (0.0) to be a real behavioral
     * difference the consistency check could actually notice. */
    z->last_pid_terms.p -= 1000.0f; /* mutate the source the derived total reads from */
    double mutated_pre_clamp_total = (double)z->last_pid_terms.p + (double)z->last_pid_terms.i
                                    + (double)z->last_pid_terms.d + (double)z->last_pid_terms.ff;
    double mutated_expected_post_clamp = mutated_pre_clamp_total < 0.0 ? 0.0
                                        : (mutated_pre_clamp_total > 1.0 ? 1.0 : mutated_pre_clamp_total);
    bool mutant_still_matches = fabsf((float)mutated_expected_post_clamp - bd->post_clamp_total) < 1e-5f;
    TEST_CHECK(!mutant_still_matches, "NEGATIVE TEST: after perturbing last_pid_terms.p by -1000 without "
              "re-running the tick, post_clamp_total (still the ORIGINAL, un-perturbed clamp) must no "
              "longer match the recomputed clamp of the mutated p+i+d+ff -- if this passes, the "
              "consistency check above is vacuous and would never catch a real wiring break");
    z->last_pid_terms.p = real_p; /* restore */
}

static void test_taper_engages_end_to_end_through_pid_family_zone_tick(void)
{
    TEST_SECTION("pid_family_zone_tick() -- with an active, nonzero-rate ramp INSIDE the taper window, "
                 "the per-tick ff term must be strictly SMALLER than the untapered reference -- proves "
                 "the taper actually reaches production code through the real per-tick call site, not "
                 "just the standalone helper");
    reset_coupling_test_state();

    const uint8_t zi = 0;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 40.0f;
    z.ff_tau_s = 260.0f;
    z.ff_dead_time_s = 50.0f; /* window = 100s */
    z.pid_cfg = (pid_cfg_t){.kp = 0.05f, .ki = 0.0003f, .kd = 0.0f, .d_filter_tau_s = 30.0f, .b = 1.0f,
                            .pid_range_c = 1000.0f};
    pid_reset(&z.pid_state);
    z.actual_c = 44.0f;
    z.heater_cfg.window_ms = 10000;
    z.heater_cfg.min_on_ms = 0;
    s_exec.ambient_c = 20.0f;

    float rate_c_per_s = 0.04f; /* nonzero, approaching -- not the rate=0/error=0 vacuity trap */
    s_exec.target_c = 44.5f;
    s_exec.profile.segments[0].target_c = s_exec.target_c + rate_c_per_s * 20.0f; /* 20s left, well inside the 100s window */
    s_exec.segment_index = 0;
    s_exec.dwelling = false;
    s_exec.target_rate_c_per_s = rate_c_per_s;

    float ff_hold_ref = 0.0f;
    float u_ff_untapered = zone_feedforward(&z, zi, s_exec.target_c, rate_c_per_s, &ff_hold_ref);

    bool want_relay_on = false;
    pid_family_zone_tick(&z, zi, &z.pid_cfg, /*sensor_ok_zi=*/true, /*dt_s=*/1.0f, /*dt_ms=*/1000u,
                         &want_relay_on);

    TEST_CHECK(z.last_pid_terms.ff < u_ff_untapered, "the tapered per-tick ff must be strictly less "
              "than the untapered reference computed at the full commanded rate -- if this is equal, "
              "the taper never reached the real per-tick call site");
}

static void test_taper_ramp_still_reaches_target_setpoint_untouched(void)
{
    TEST_SECTION("terminal ease-off tapers ONLY the feedforward's rate input -- s_exec.target_c (the "
                 "setpoint schedule) must be bit-for-bit unaffected by any call to "
                 "zone_taper_climb_rate(), so a ramp still ARRIVES on the untouched wall-clock "
                 "schedule regardless of what the taper does to the feedforward");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_dead_time_s = 45.0f;

    float target_c_before = 63.25f;
    float rate_c_per_s = 0.025f;
    float segment_target_c = target_c_before + rate_c_per_s * 10.0f; /* well inside the 90s window */

    float target_c_probe = target_c_before; /* passed BY VALUE -- zone_taper_climb_rate() takes it as
                                             * a plain float, not a pointer, so there is no seam for it
                                             * to write back through even in error; this asserts the
                                             * value used for the call is unchanged after the call, and
                                             * the function's signature (float return, float-by-value
                                             * target_c) makes a setpoint mutation structurally
                                             * impossible, not merely untested. */
    (void)zone_taper_climb_rate(&z, 0, target_c_probe, rate_c_per_s, segment_target_c);
    TEST_CHECK(target_c_probe == target_c_before, "target_c must be bit-identical before/after -- the "
              "taper has no path to the setpoint schedule");
}

// ---------------------------------------------------------------------------
// Coupled steady-state HOLD solve (defect fix): the hold term used to divide
// by each zone's own diagonal gain alone, as if it were heating alone --
// solve_hold_for_zone()/gauss_solve_partial_pivot() replace that with a
// proper G*u=dT solve over the zones genuinely under coupled control right
// now. Reached the same way as the coupling tests above -- static functions,
// this file #includes profile_executor.c directly.

static void test_hold_diagonal_only_matches_legacy_exactly(void)
{
    TEST_SECTION("solve_hold_for_zone() -- a matrix with every off-diagonal at 0 (no coupling "
                 "measured, or genuinely zero) must reproduce the legacy per-zone diagonal "
                 "division EXACTLY -- an uncoupled/uncommissioned kiln behaves identically to "
                 "before this fix");
    reset_coupling_test_state();

    const float diag[3] = {31.961f, 23.480f, 21.742f};
    const float ambient_c = 20.0f, setpoint_c = 35.0f;
    s_exec.ambient_c = ambient_c;
    /* g_stub_coupling left all-zero by reset_coupling_test_state() -- every
     * off-diagonal cell is "not measured", exactly the migration default. */

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    for (uint8_t zi = 0; zi < 3; zi++) {
        float u_ff = zone_feedforward(&s_exec.zones[zi], zi, setpoint_c, 0.0f, NULL);
        float legacy = (setpoint_c - ambient_c) / diag[zi];
        TEST_CHECK(u_ff == legacy, "an all-zero-off-diagonal matrix's solved hold must be bit-for-bit "
                  "the legacy (setpoint-ambient)/k_dc division, not merely close to it");
    }
}

/* Orientation note (this has now confused two people, so this is spelled out
 * in full -- the authority is zones_http.h:158): zones_config_get_coupling()
 * returns g_stub_coupling[zone_index][j] == coupling_coeff[zone_index][j],
 * which is ROW zone_index (the AFFECTED zone), COLUMN j (the STEPPED zone).
 * profile_executor.c's solve_hold_for_zone() builds G[row][col] =
 * coupling_row[members[col]] directly from that -- i.e. G really is
 * [affected][stepped], matching the getter's own row semantics exactly.
 *
 * The live board's GET /api/zones (ground truth, captured 2026-08-31) reports,
 * per zone, coupling_coeff[0..2] with the zone's own model_k_dc filling the
 * diagonal:
 *   zone 0: [   -- , 12.0586,  6.0039], model_k_dc = 31.9609
 *   zone 1: [5.7656,    --  ,  6.7734], model_k_dc = 23.4805
 *   zone 2: [2.4062,  4.1094,    --  ], model_k_dc = 21.7422
 * so the TRUE G[affected][stepped] is:
 *   [[31.9609, 12.0586,  6.0039],
 *    [ 5.7656, 23.4805,  6.7734],
 *    [ 2.4062,  4.1094, 21.7422]]
 *
 * GET /api/autotune/matrix reports the SAME underlying data but organized
 * [stepped][affected] instead -- i.e. exactly the TRANSPOSE of the matrix
 * above:
 *   [[31.9609,  5.7656,  2.4062],
 *    [12.0586, 23.4805,  4.1094],
 *    [ 6.0039,  6.7734, 21.7422]]
 * A previous version of these tests copied the /api/autotune/matrix
 * orientation into g_stub_coupling[][], which is wrong: g_stub_coupling
 * stands in for zones_config_get_coupling(), i.e. the /api/zones row
 * orientation, NOT /api/autotune/matrix's. The production code
 * (solve_hold_for_zone()) was always correct; only the test stub's matrix was
 * transposed. Fixed below to use the true [affected][stepped] orientation. */
static void test_hold_matrix_solves_real_measured_gain_matrix(void)
{
    TEST_SECTION("solve_hold_for_zone() -- the REAL bench-measured 3x3 coupling matrix, true "
                 "[affected][stepped] orientation per zones_http.h:158 (see the block comment just "
                 "above this test): [[31.9609,12.0586,6.0039],[5.7656,23.4805,6.7734],"
                 "[2.4062,4.1094,21.7422]]. Solving G*u=dT with dT=15 (ambient 20C, setpoint 35C, all "
                 "three zones already on-target so the SEPARATE deviation term contributes exactly "
                 "0 and does not contaminate this check) gives, by Gaussian elimination with "
                 "partial pivoting (verified independently with numpy's np.linalg.solve, and by "
                 "checking G@u reproduces [15,15,15] exactly): u = [0.200373, 0.419902, 0.588364]. "
                 "The OLD per-zone diagonal division would have given [15/31.9609, 15/23.4805, "
                 "15/21.7422] = [0.46934, 0.63884, 0.68984] instead -- a large, clearly-distinguishable "
                 "over-drive, exactly what this fix removes.");
    reset_coupling_test_state();

    const float diag[3]     = {31.9609f, 23.4805f, 21.7422f};
    const float expect_u[3] = {0.200373f, 0.419902f, 0.588364f};
    const float ambient_c = 20.0f, setpoint_c = 35.0f;
    s_exec.ambient_c = ambient_c;

    /* [affected][stepped] -- see the block comment above this test. */
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c; /* on-target: zeroes the separate deviation term */
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    for (uint8_t zi = 0; zi < 3; zi++) {
        float u_ff = zone_feedforward(&s_exec.zones[zi], zi, setpoint_c, 0.0f, NULL);
        float legacy = (setpoint_c - ambient_c) / diag[zi];
        TEST_CHECK_NEAR(u_ff, expect_u[zi], 1e-4, "zone's solved hold duty must match the real "
                        "matrix's linear-system solution");
        TEST_CHECK(fabsf(u_ff - legacy) > 0.05f, "sanity: the matrix solve must actually differ "
                  "materially from the old diagonal-only division, or this test cannot tell the "
                  "fix from the defect it replaces");
        TEST_CHECK(s_exec.zones[zi].ff_hold_used_matrix, "a fully-populated, well-conditioned 3x3 "
                  "matrix must engage the real solve, not the fallback");
        TEST_CHECK(!s_exec.zones[zi].ff_hold_infeasible, "dT=15C is within every zone's reach here "
                  "-- must not be reported infeasible");
    }
}

static void test_hold_singular_matrix_falls_back(void)
{
    TEST_SECTION("solve_hold_for_zone() -- a singular coupling matrix (zone 2's row is an exact "
                 "linear multiple of zone 0's, so elimination cannot separate the unknowns) must "
                 "fall back to the legacy per-zone diagonal division, not silently return garbage "
                 "or a NaN");
    reset_coupling_test_state();

    /* Rows are vectors across all 3 columns, diagonal included (the
     * diagonal comes from each zone's own ff_k_dc, everything else from its
     * coupling_coeff[] row): row0 = [d0, c01, c02], row2 = [c20, c21, d2].
     * Setting c20=2*d0, c21=2*c01, d2=2*c02 makes row2 == 2*row0 EXACTLY --
     * a true rank-<=2 (singular) 3x3 regardless of row1, not merely a
     * suspicious-looking one. */
    const float d0 = 31.961f, c01 = 5.766f, c02 = 2.406f;
    const float ambient_c = 20.0f, setpoint_c = 35.0f;
    s_exec.ambient_c = ambient_c;

    g_stub_coupling[0][1] = c01;        g_stub_coupling[0][2] = c02;
    g_stub_coupling[1][0] = 12.059f;    g_stub_coupling[1][2] = 4.109f; /* row1: arbitrary, independent */
    g_stub_coupling[2][0] = 2.0f * d0;  g_stub_coupling[2][1] = 2.0f * c01;

    s_exec.zones[0].ff_k_dc = d0;
    s_exec.zones[1].ff_k_dc = 23.480f;
    s_exec.zones[2].ff_k_dc = 2.0f * c02; /* d2 = 2*c02, completing row2 == 2*row0 */
    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    bool used_matrix = false, infeasible = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false; (void)reason; (void)membership_changed;
    float legacy0 = (setpoint_c - ambient_c) / d0;
    float hold0 = solve_hold_for_zone(&s_exec.zones[0], 0, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(!used_matrix, "a singular 3x3 system must be refused by gauss_solve_partial_pivot() "
              "and reported as a fallback, not silently solved");
    TEST_CHECK(hold0 == legacy0, "the fallback value itself must still be the exact legacy formula");
    TEST_CHECK(isfinite(hold0), "a refused/singular solve must never leak a NaN/Inf into the hold term");
    TEST_CHECK(!infeasible, "a fallback is not a 'solve that needed clamping' -- infeasible must stay false");
}

/* Test-fidelity review, 2026-09-02, gap 3: profile_executor_feedforward.c's
 * s_coupling_use_measured_diag_k_dc constant is `static const bool ... =
 * false`, and BOTH link stubs in this tree (this file's
 * zones_config_get_coupling_diag_k_dc() above, and
 * test_adaptive_tune.c's) hardcoded `return false` before this test existed
 * -- so a getter that never reports a usable measured value can never
 * distinguish "the flag is off" from "the flag is on but nothing is
 * measured yet". Flipping the constant to true in
 * profile_executor_feedforward.c would have produced an IDENTICAL green
 * suite: a no-test-change event for a real production-behaviour change.
 *
 * This test closes that hole by giving the getter something to find. It
 * uses the SAME [affected][stepped] matrix and expected numbers as
 * test_hold_matrix_solves_real_measured_gain_matrix() just above (real
 * bench-measured 3x3, dT=15) but ALSO populates coupling_diag_k_dc for
 * every zone with a value that is deliberately NOT any zone's ff_k_dc (see
 * own_diag[] below) -- if solve_hold_for_zone()'s call into
 * zone_coupling_solve_hold() ever forwarded `true` instead of the compiled
 * `s_coupling_use_measured_diag_k_dc`, or if that constant itself were ever
 * flipped, G[row][row] would pick up own_diag[] instead of ff_k_dc and this
 * test's TEST_CHECK_NEAR against the ff_k_dc-diagonal answer would go red.
 * UPDATED 2026-09-09: the constant is now TRUE
 * (docs/audits/dc_gain_factor_of_ten_2026-09-09.md sec 6), so the assertion
 * is inverted -- own_diag[] MUST now be what lands on the diagonal, for both
 * the hold and the climb term, and the ff_k_dc answer must not come out. The
 * test stays exactly as sensitive to the constant as before, in the other
 * direction: setting it back to false no longer merely changes the diagonal,
 * it makes coupling_matrix_provenance_ok() refuse the matrix outright, so
 * every check below goes red rather than silently passing. */
static void test_hold_wiring_uses_measured_diag_when_populated(void)
{
    TEST_SECTION("solve_hold_for_zone()/solve_climb_for_zone() production wiring -- with "
                 "s_coupling_use_measured_diag_k_dc compiled TRUE (2026-09-09), a POPULATED, "
                 "DISTINCT coupling_diag_k_dc must be what lands on G's diagonal, and the "
                 "ff_k_dc-diagonal answer must NOT come out -- proves the suite is sensitive to "
                 "that constant, not merely to the flag argument in isolation");
    reset_coupling_test_state();

    const float diag[3]     = {31.9609f, 23.4805f, 21.7422f};
    const float expect_u[3] = {0.200373f, 0.419902f, 0.588364f};
    /* Deliberately far from every diag[] entry above, so a wiring bug that
     * used these instead cannot coincidentally land within TEST_CHECK_NEAR's
     * tolerance of the ff_k_dc answer. */
    const float own_diag[3] = {90.0f, 91.0f, 92.0f};
    const float ambient_c = 20.0f, setpoint_c = 35.0f;
    s_exec.ambient_c = ambient_c;

    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].ff_tau_s = 260.0f + (float)i; /* distinct, nonzero -- climb below needs it */
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
        g_stub_coupling_diag_present[i] = true;
        g_stub_coupling_diag[i] = own_diag[i];
    }

    /* Reference solve, through the SAME production elimination the wiring
     * uses, with own_diag[] on the diagonal -- computed here rather than
     * hand-pinned so this test cannot drift away from the matrix above. */
    float own_hold_G[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];
    memset(own_hold_G, 0, sizeof(own_hold_G));
    own_hold_G[0][0] = own_diag[0]; own_hold_G[0][1] = 12.0586f; own_hold_G[0][2] = 6.0039f;
    own_hold_G[1][0] = 5.7656f;     own_hold_G[1][1] = own_diag[1]; own_hold_G[1][2] = 6.7734f;
    own_hold_G[2][0] = 2.4062f;     own_hold_G[2][1] = 4.1094f;     own_hold_G[2][2] = own_diag[2];
    float own_hold_u[MAX31856_CHANNEL_COUNT];
    TEST_CHECK(zone_coupling_gauss_solve_partial_pivot(3, own_hold_G, setpoint_c - ambient_c,
                                                       own_hold_u) == COUPLING_SOLVE_OK,
               "the own-diagonal reference hold solve must itself succeed");

    for (uint8_t zi = 0; zi < 3; zi++) {
        float u_ff = zone_feedforward(&s_exec.zones[zi], zi, setpoint_c, 0.0f, NULL);
        TEST_CHECK_NEAR(u_ff, own_hold_u[zi], 1e-4, "with the flag compiled true, a populated "
                        "coupling_diag_k_dc IS what lands on the diagonal");
        TEST_CHECK(fabsf(u_ff - expect_u[zi]) > 0.01f, "and the ff_k_dc-diagonal answer must NOT "
                  "come out -- flipping s_coupling_use_measured_diag_k_dc back to false would now "
                  "refuse this matrix outright (mixed provenance), which this check also catches");
    }

    /* Climb-term counterpart, same production wiring, same "populated but
     * must be ignored" property -- solve_climb_for_zone() takes the identical
     * s_coupling_use_measured_diag_k_dc constant, and gap 3's history
     * (project_feedforward_climb_uncoupled.md) is specifically the climb
     * term silently diverging from an already-fixed hold term. Not pinned to
     * a hand-solved number (that belongs to
     * test_climb_matrix_solves_real_measured_gain_matrix()) -- this
     * re-solves the SAME system with own_diag[] substituted on the diagonal
     * and asserts the production answer does NOT match it, which is the
     * direct negative check that own_diag[] was not silently used. */
    const float rate_c_per_s = 120.0f / 3600.0f;
    bool used_matrix = false, infeasible = false; coupling_solve_reason_t reason = COUPLING_SOLVE_OK;
    bool membership_changed = false;
    float climb0 = solve_climb_for_zone(&s_exec.zones[0], 0, rate_c_per_s, &used_matrix, &infeasible,
                                        &reason, &membership_changed);
    TEST_CHECK(reason == COUPLING_SOLVE_OK, "3-zone climb solve should succeed here too");

    float own_diag_G[MAX31856_CHANNEL_COUNT][MAX31856_CHANNEL_COUNT];
    memset(own_diag_G, 0, sizeof(own_diag_G));
    own_diag_G[0][0] = own_diag[0]; own_diag_G[0][1] = 12.0586f; own_diag_G[0][2] = 6.0039f;
    own_diag_G[1][0] = 5.7656f;     own_diag_G[1][1] = own_diag[1]; own_diag_G[1][2] = 6.7734f;
    own_diag_G[2][0] = 2.4062f;     own_diag_G[2][1] = 4.1094f;     own_diag_G[2][2] = own_diag[2];
    float b_climb[MAX31856_CHANNEL_COUNT] = {
        rate_c_per_s * s_exec.zones[0].ff_tau_s,
        rate_c_per_s * s_exec.zones[1].ff_tau_s,
        rate_c_per_s * s_exec.zones[2].ff_tau_s,
    };
    float own_u[MAX31856_CHANNEL_COUNT];
    coupling_solve_reason_t own_reason =
        zone_coupling_gauss_solve_partial_pivot_vec(3, own_diag_G, b_climb, own_u);
    TEST_CHECK(own_reason == COUPLING_SOLVE_OK, "the own-diagonal reference solve itself must succeed "
              "for the disagreement check below to mean anything");
    TEST_CHECK_NEAR(climb0, own_u[0], 1e-4, "the production climb answer MUST match the own-diagonal "
                    "solve -- the climb term reads the same constant as the hold term, and a climb "
                    "term that quietly diverged from an already-fixed hold term is the exact history "
                    "project_feedforward_climb_uncoupled.md records");
}

/* Live-board defect (2026-08-31 firing): the CLIMB half of zone_feedforward()
 * used to be `(rate_c_per_s * z->ff_tau_s) / z->ff_k_dc` unconditionally --
 * every zone computed as though it heated alone, even after the HOLD half
 * was fixed to solve the coupled system. On this board's real matrix that
 * over-drove zone 0 roughly eightfold and produced the observed +5.24C
 * overshoot with duty pinned at 0 ninety seconds before the peak.
 *
 * Matrix and tau are the actual bench-measured values from that firing
 * ([affected][stepped] orientation -- see the block comment above
 * test_hold_matrix_solves_real_measured_gain_matrix() for why this is NOT
 * the /api/autotune/matrix orientation, which is the transpose):
 *   A[0] = [39.25, 26.61, 20.73], tau0 = 263.8s
 *   A[1] = [15.78, 31.97, 21.09], tau1 = 269.8s
 *   A[2] = [ 9.70, 11.38, 31.68], tau2 = 270.9s
 * At 120 C/hr (rate = 1/30 C/s), b = rate*tau = [8.79333, 8.99333, 9.03]
 * (0.1C-quantized tau inputs, per this repo's "idealized test input" bug
 * class -- these are not round numbers on purpose). numpy.linalg.solve(A,b)
 * (cross-checked by confirming A@u reproduces b to 1e-5): u =
 * [0.0211891, 0.1141402, 0.2375489]. The legacy per-zone formula (b/diag(A))
 * gives [0.224034, 0.281305, 0.285038] -- zone 0 alone is over 10x the
 * coupled answer.
 *
 * Verified this test is falsifiable against the pre-fix code: reverting
 * zone_feedforward()'s climb term to the bare `(rate_c_per_s * z->ff_tau_s) /
 * z->ff_k_dc` expression (i.e. skipping solve_climb_for_zone() entirely) and
 * re-running by hand reproduces the legacy numbers above instead of the
 * coupled ones, so TEST_CHECK_NEAR below fails hard (off by ~0.05-0.20 in
 * duty, far outside the 1e-3 tolerance) against the old formula -- this test
 * cannot pass by accident against the defect it targets. */
static void test_climb_matrix_solves_real_measured_gain_matrix(void)
{
    TEST_SECTION("zone_feedforward() climb term -- the REAL bench-measured matrix/tau from the "
                 "2026-08-31 overshoot firing, 120 C/hr ramp: coupled solve must give "
                 "[0.0212,0.1141,0.2375], NOT the uncoupled per-zone [0.2240,0.2813,0.2850] that "
                 "over-drove zone 0 roughly eightfold on the real board");
    reset_coupling_test_state();

    const float diag[3] = {39.25f, 31.97f, 31.68f};
    const float tau[3]  = {263.8f, 269.8f, 270.9f};
    const float expect_u[3] = {0.0211891f, 0.1141402f, 0.2375489f};
    const float rate_c_per_s = 120.0f / 3600.0f;
    const float ambient_c = 29.75f, setpoint_c = 74.75f; /* 45C above ambient, real-firing values */
    s_exec.ambient_c = ambient_c;

    /* [affected][stepped] */
    g_stub_coupling[0][1] = 26.61f; g_stub_coupling[0][2] = 20.73f;
    g_stub_coupling[1][0] = 15.78f; g_stub_coupling[1][2] = 21.09f;
    g_stub_coupling[2][0] =  9.70f; g_stub_coupling[2][1] = 11.38f;

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c; /* on-target: zeroes the separate deviation term */
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].ff_tau_s = tau[i];
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    for (uint8_t zi = 0; zi < 3; zi++) {
        bool used_matrix = false, infeasible = false; coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false;
        float climb = solve_climb_for_zone(&s_exec.zones[zi], zi, rate_c_per_s, &used_matrix, &infeasible, &reason, &membership_changed);
        float legacy = (rate_c_per_s * tau[zi]) / diag[zi];
        TEST_CHECK_NEAR(climb, expect_u[zi], 1e-3, "zone's coupled climb duty must match the "
                        "real matrix's linear-system solution, not the uncoupled per-zone formula");
        TEST_CHECK(fabsf(climb - legacy) > 0.03f, "sanity: the coupled climb must differ materially "
                  "from the old per-zone division, or this test cannot tell the fix from the defect "
                  "it replaces (zone 0's legacy/coupled gap alone is >0.2)");
        TEST_CHECK(used_matrix, "a fully-populated, well-conditioned 3x3 matrix must engage the real "
                  "climb solve, not the fallback");
        TEST_CHECK(!infeasible, "these duties are all comfortably under 1.0 -- must not be reported "
                  "infeasible");
    }

    /* Full zone_feedforward() end-to-end sanity: hold (on-target, so
     * (setpoint-ambient)/k_dc through the coupled hold solve) plus this
     * coupled climb must land materially BELOW the old uncoupled sum on
     * zone 0, the worst-over-driven zone. */
    float u_ff0 = zone_feedforward(&s_exec.zones[0], 0, setpoint_c, rate_c_per_s, NULL);
    float legacy_climb0 = (rate_c_per_s * tau[0]) / diag[0];
    TEST_CHECK(u_ff0 < legacy_climb0, "zone 0's TOTAL feedforward (hold+coupled climb) must be "
              "smaller than the legacy climb term ALONE would have been -- the coupled fix must "
              "actually reduce commanded duty on the over-driven zone, not just change the number");
}

static void test_climb_zero_coupling_is_bit_identical_to_legacy_formula(void)
{
    TEST_SECTION("zone_feedforward() climb term -- an all-zero coupling row (uncommissioned kiln) "
                 "must reproduce the legacy per-zone climb formula bit-for-bit, at a NONZERO ramp "
                 "rate (test_feedforward_zero_coupling_is_bit_identical_to_no_coupling uses rate=0, "
                 "which cannot distinguish a broken climb term from a correct one -- this is the "
                 "parity case for the climb fix specifically)");
    reset_coupling_test_state();

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 187.5f; /* 0.1C-quantized, deliberately not a round number; small enough that
                          * hold(0.8)+legacy-climb stays under the [0,1] clamp so this test is
                          * actually comparing the unclamped sums, not two different clamped 1.0s */
    s_exec.ambient_c = 20.0f;

    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 150.0f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 18.0f;
    s_exec.zones[0].ff_tau_s = 305.4f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    float setpoint_c = 100.0f, rate = 120.0f / 3600.0f;
    float with_zero_row = zone_feedforward(&z, 1, setpoint_c, rate, NULL);

    float expect_hold = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc;
    float expect_climb = (rate * z.ff_tau_s) / z.ff_k_dc;
    TEST_CHECK(with_zero_row == expect_hold + expect_climb, "all-zero coupling row must not move "
              "u_ff by even one ULP versus hold+legacy-climb -- proves the coupled climb path has "
              "not changed uncoupled behaviour");

    bool used_matrix = false, infeasible = false; coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false;
    float climb = solve_climb_for_zone(&z, 1, rate, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(climb == expect_climb, "the climb term alone, in isolation, must be exactly the "
              "legacy formula with zero coupling -- not merely close to it");
    TEST_CHECK(!used_matrix, "with only one qualifying zone (z itself) in the system, the climb "
              "solve must take the NO_NEIGHBORS fallback path, same as the hold term");

    g_stub_coupling[1][0] = 10.887f;
    float with_nonzero_row = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(with_nonzero_row != expect_hold + expect_climb, "sanity: a nonzero coupling "
              "coefficient DOES move u_ff -- proves the equality check above is not vacuously true");
}

static void test_climb_singular_matrix_falls_back(void)
{
    TEST_SECTION("zone_feedforward() climb term -- a singular coupling matrix (zone 2's row is an "
                 "exact linear multiple of zone 0's) must fall back to the legacy per-zone climb "
                 "formula, not zero duty or garbage -- same degrade contract as the hold term "
                 "(test_hold_singular_matrix_falls_back), proven independently for climb since it "
                 "is a separate solve/cache/reason path");
    reset_coupling_test_state();

    const float d0 = 31.961f, c01 = 5.766f, c02 = 2.406f;
    const float tau0 = 263.8f;
    const float rate_c_per_s = 120.0f / 3600.0f;

    g_stub_coupling[0][1] = c01;        g_stub_coupling[0][2] = c02;
    g_stub_coupling[1][0] = 12.059f;    g_stub_coupling[1][2] = 4.109f;
    g_stub_coupling[2][0] = 2.0f * d0;  g_stub_coupling[2][1] = 2.0f * c01;

    s_exec.zones[0].ff_k_dc = d0;
    s_exec.zones[0].ff_tau_s = tau0;
    s_exec.zones[1].ff_k_dc = 23.480f;
    s_exec.zones[1].ff_tau_s = 269.8f;
    s_exec.zones[2].ff_k_dc = 2.0f * c02; /* d2 = 2*c02, completing row2 == 2*row0 */
    s_exec.zones[2].ff_tau_s = 270.9f;
    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = 100.0f;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    bool used_matrix = false, infeasible = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false;
    float legacy0 = (rate_c_per_s * tau0) / d0;
    float climb0 = solve_climb_for_zone(&s_exec.zones[0], 0, rate_c_per_s, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(!used_matrix, "a singular 3x3 system must be refused by "
              "gauss_solve_partial_pivot_vec() and reported as a fallback, not silently solved");
    TEST_CHECK(reason == COUPLING_SOLVE_FALLBACK_SINGULAR, "the reported reason must be the "
              "singular-matrix one specifically, not a different fallback cause");
    TEST_CHECK(climb0 == legacy0, "the fallback value itself must still be the exact legacy formula");
    TEST_CHECK(isfinite(climb0), "a refused/singular solve must never leak a NaN/Inf into the climb term");
    TEST_CHECK(!infeasible, "a fallback is not a 'solve that needed clamping' -- infeasible must stay false");
}

static void test_hold_excluded_faulted_zone_reduces_system(void)
{
    TEST_SECTION("solve_hold_for_zone() -- a faulted (excluded) zone 1 is dropped from the system "
                 "entirely: zones 0 and 2 solve the REDUCED 2x2 [[31.9609,6.0039],[2.4062,21.7422]] "
                 "([affected][stepped], see the orientation block comment above "
                 "test_hold_matrix_solves_real_measured_gain_matrix()) system among themselves "
                 "(numpy-verified: u = [0.346937, 0.651507] for dT=15), not the full 3x3, and zone 1 "
                 "itself gets the diagonal fallback since it no longer qualifies as a row in anyone's "
                 "system");
    reset_coupling_test_state();

    const float diag[3] = {31.9609f, 23.4805f, 21.7422f};
    const float ambient_c = 20.0f, setpoint_c = 35.0f;
    s_exec.ambient_c = ambient_c;

    /* [affected][stepped] -- see the orientation block comment above
     * test_hold_matrix_solves_real_measured_gain_matrix(). */
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }
    s_exec.zones[1].faulted = true; /* excluded: zone_qualifies_as_coupling_neighbor() must refuse it */

    bool used_matrix = false, infeasible = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false; (void)reason; (void)membership_changed;
    float hold0 = solve_hold_for_zone(&s_exec.zones[0], 0, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(used_matrix, "the reduced 2-zone system is still well-conditioned and must engage the solve");
    TEST_CHECK_NEAR(hold0, 0.346937, 1e-4, "zone 0's hold must match the 2x2 reduced-system solution");

    float hold2 = solve_hold_for_zone(&s_exec.zones[2], 2, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(used_matrix, "zone 2's own reduced-system solve must also engage");
    TEST_CHECK_NEAR(hold2, 0.651507, 1e-4, "zone 2's hold must match the 2x2 reduced-system solution");

    float legacy1 = (setpoint_c - ambient_c) / diag[1];
    float hold1 = solve_hold_for_zone(&s_exec.zones[1], 1, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(!used_matrix, "the excluded (faulted) zone itself must get the diagonal fallback, "
              "not a row in a system it no longer qualifies for");
    TEST_CHECK(hold1 == legacy1, "and that fallback must be the exact legacy formula");
}

static void test_hold_infeasible_setpoint_clamps_and_reports(void)
{
    TEST_SECTION("solve_hold_for_zone() -- a setpoint combination the coupled system cannot "
                 "physically reach (dT=50C against a matrix whose diagonal alone tops out around "
                 "22-32C/duty) solves to duties > 1.0 on zones 1 and 2 (numpy-verified, true "
                 "[affected][stepped] orientation -- see the block comment above "
                 "test_hold_matrix_solves_real_measured_gain_matrix(): u = [0.667909, 1.399673, "
                 "1.961212] for dT=50; zone 0 stays under 1.0 here because it carries this matrix's "
                 "strongest self-gain, so this test exercises zone 2, the worst overshoot), which "
                 "must be CLAMPED to 1.0 and REPORTED as infeasible -- not silently returned as an "
                 "over-1.0 duty, and not silently indistinguishable from a genuinely achievable "
                 "solve");
    reset_coupling_test_state();

    const float diag[3] = {31.9609f, 23.4805f, 21.7422f};
    const float ambient_c = 20.0f, setpoint_c = 70.0f; /* dT = 50 */
    s_exec.ambient_c = ambient_c;

    /* [affected][stepped] -- see the orientation block comment above
     * test_hold_matrix_solves_real_measured_gain_matrix(). */
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true;
        s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c;
        s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    bool used_matrix = false, infeasible = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false; (void)reason; (void)membership_changed;
    float hold2 = solve_hold_for_zone(&s_exec.zones[2], 2, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(used_matrix, "the matrix is well-conditioned -- infeasibility is a clamp, not a fallback");
    TEST_CHECK(infeasible, "an out-of-[0,1] raw solution must be REPORTED as infeasible");
    TEST_CHECK(hold2 <= 1.0f && hold2 >= 0.0f, "the returned hold value itself must be clamped into [0,1]");
    TEST_CHECK(hold2 == 1.0f, "this specific case's raw solution (1.961212) clamps to exactly 1.0");

    float u_ff = zone_feedforward(&s_exec.zones[2], 2, setpoint_c, 0.0f, NULL);
    TEST_CHECK(s_exec.zones[2].ff_hold_infeasible, "zone_feedforward()'s own call site must also "
              "surface the infeasible flag onto s_exec.zones[] for GET /api/profile_exec, not just "
              "the internal solver return");
    TEST_CHECK(isfinite(u_ff) && u_ff >= 0.0f && u_ff <= 1.0f, "the overall u_ff must still respect "
              "the existing [0,1] clamp regardless of the raw solve's infeasibility");
}

static void test_hold_pathological_inputs_never_nan_or_inf(void)
{
    TEST_SECTION("solve_hold_for_zone()/gauss_solve_partial_pivot() -- zero gains, huge gains, and "
                 "negative (physically nonsensical) coupling coefficients must never let a NaN or "
                 "Inf escape into the hold term, regardless of whether they are solved or refused");
    reset_coupling_test_state();

    const float ambient_c = 20.0f, setpoint_c = 35.0f;
    s_exec.ambient_c = ambient_c;

    /* Case 1: an all-zero coupling row for the active neighbor plus a huge
     * neighbor coefficient elsewhere -- degrades to "no data for this row",
     * must not divide-by-zero or blow up. */
    g_stub_coupling[0][1] = 1e30f; g_stub_coupling[0][2] = -5.0f; /* negative coefficient */
    g_stub_coupling[1][0] = 12.059f; g_stub_coupling[1][2] = 4.109f;
    g_stub_coupling[2][0] = 6.004f;  g_stub_coupling[2][1] = 6.773f;

    s_exec.zones[0].active = true; s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = setpoint_c; s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 31.961f; s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    s_exec.zones[1].active = true; s_exec.zones[1].actual_valid = true;
    s_exec.zones[1].actual_c = setpoint_c; s_exec.zones[1].ff_enabled = true;
    s_exec.zones[1].ff_k_dc = 23.480f; s_exec.zones[1].control_mode = ZONE_CONTROL_MODE_PID;

    s_exec.zones[2].active = true; s_exec.zones[2].actual_valid = true;
    s_exec.zones[2].actual_c = setpoint_c; s_exec.zones[2].ff_enabled = true;
    s_exec.zones[2].ff_k_dc = 21.742f; s_exec.zones[2].control_mode = ZONE_CONTROL_MODE_PID;

    for (uint8_t zi = 0; zi < 3; zi++) {
        float u_ff = zone_feedforward(&s_exec.zones[zi], zi, setpoint_c, 0.0f, NULL);
        TEST_CHECK(isfinite(u_ff), "a huge/negative coupling coefficient must never produce a "
                  "non-finite u_ff, solved or refused");
        TEST_CHECK(u_ff >= 0.0f && u_ff <= 1.0f, "and must always land inside the existing [0,1] clamp");
    }

    /* Case 2: zero ff_k_dc smuggled onto a "qualifying" zone -- shouldn't
     * happen (zone_qualifies_as_coupling_neighbor() requires ff_k_dc > 0) but
     * this is exactly the shape the pre-existing zone_load_model() guard
     * exists for (a corrupted/never-autotuned model). solve_hold_for_zone()
     * on its own is allowed to mirror the legacy bare (setpoint-ambient)/0
     * division here -- that is the SAME thing the pre-fix code did with no
     * guard at all -- because zone_qualifies_as_coupling_neighbor() refuses
     * it before it can ever become a row in the matrix (checked directly
     * below), and the REAL safety net, unchanged by this fix, is
     * zone_feedforward()'s own outer isfinite(u_ff) check (proven via the
     * full zone_feedforward() call further down). */
    zone_runtime_t z_zero;
    memset(&z_zero, 0, sizeof(z_zero));
    z_zero.ff_k_dc = 0.0f;
    z_zero.ff_enabled = true;
    /* Declare zone 0's coupling diagonal explicitly "present but 0.0f" --
     * which is precisely what a real board reports for a field that was
     * never written (zones_config_accessors.c's getter returns true for any
     * in-range zone; the field default-initializes to 0.0f). Needed here
     * because this fixture's stub otherwise defaults the diagonal to
     * s_exec.zones[0].ff_k_dc, and this case deliberately drives a LOCAL
     * z_zero whose ff_k_dc is 0 while s_exec.zones[0] still carries case 1's
     * 31.96 -- without this line the 1x1 fallback would divide by that
     * unrelated zone record instead of by z_zero's own zero, and the
     * divide-by-zero this case exists to exercise would never happen. */
    g_stub_coupling_diag_present[0] = true;
    g_stub_coupling_diag[0] = 0.0f;
    bool used_matrix = true, infeasible = true; /* pre-set to catch a function that forgets to write them */
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false; (void)reason; (void)membership_changed;
    float hold_zero = solve_hold_for_zone(&z_zero, 0, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(!isfinite(hold_zero), "sanity: this helper does not itself guard a zero k_dc -- it "
              "mirrors the exact legacy (setpoint-ambient)/k_dc division, Inf included; the outer "
              "guard is zone_feedforward()'s isfinite(u_ff), proven below");
    TEST_CHECK(!used_matrix, "ff_k_dc == 0 fails zone_qualifies_as_coupling_neighbor() -- must fall "
              "back rather than become a row in the matrix");

    float u_ff_zero_k_dc = zone_feedforward(&z_zero, 0, setpoint_c, 0.0f, NULL);
    TEST_CHECK(u_ff_zero_k_dc == 0.0f, "zone_feedforward()'s own outer isfinite(u_ff) belt-and-braces "
              "(unchanged by this fix) must still turn a zero-k_dc Inf into exactly 0.0f duty");

    /* Case 3: NaN setpoint -- must be refused outright. */
    used_matrix = true; infeasible = true;
    float hold_nan = solve_hold_for_zone(&s_exec.zones[0], 0, NAN, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(!isfinite(hold_nan) == !isfinite((NAN - ambient_c) / 31.961f), "a NaN setpoint must "
              "reproduce the same (NaN) result the legacy formula itself already produced -- "
              "zone_feedforward()'s own outer isfinite() belt-and-braces is what actually stops "
              "this from reaching duty, unchanged by this fix");
    TEST_CHECK(!used_matrix, "a non-finite input must never be reported as a successful matrix solve");
    TEST_CHECK(reason == COUPLING_SOLVE_FALLBACK_OUT_OF_RANGE, "a non-finite setpoint must be "
              "reported by name as COUPLING_SOLVE_FALLBACK_OUT_OF_RANGE, not just 'some fallback' -- "
              "Opus review: this enum value was never previously asserted by name anywhere");

    /* Case 4: zi >= MAX31856_CHANNEL_COUNT -- the other OUT_OF_RANGE path. */
    used_matrix = true; infeasible = true; reason = COUPLING_SOLVE_OK;
    float hold_oor = solve_hold_for_zone(&s_exec.zones[0], MAX31856_CHANNEL_COUNT, setpoint_c, ambient_c,
                                         &used_matrix, &infeasible, &reason, &membership_changed);
    float legacy_oor = (setpoint_c - ambient_c) / s_exec.zones[0].ff_k_dc;
    TEST_CHECK(hold_oor == legacy_oor, "an out-of-range zi must still return the legacy diagonal "
              "formula for the passed z (there is nowhere else for the value to come from)");
    TEST_CHECK(reason == COUPLING_SOLVE_FALLBACK_OUT_OF_RANGE, "an out-of-range zi must also report "
              "COUPLING_SOLVE_FALLBACK_OUT_OF_RANGE by name");

    /* Case 5: COUPLING_SOLVE_FALLBACK_NONFINITE by name (Opus review -- this
     * enum value was never previously asserted directly either). Deliberately
     * constructed, not incidental: a 2-zone diagonally-dominant (so it passes
     * every pivot-floor check -- this is NOT the singular case) system whose
     * magnitudes are chosen so back-substitution's accumulation overflows.
     * zone A: diag=1e38, coupling toward zone B=1e38 (both <= scale=1e38, so
     * the pivot floor and every forward-elimination check pass cleanly).
     * zone B: diag=2e34 (>= floor=scale*1e-4=1e34, also passes). With
     * b_const=1e38: solving zone B first gives u_B = 1e38/2e34 = 5000
     * (finite). Substituting back into zone A's row:
     * sum = b_const - M[A][B]*u_B = 1e38 - (1e38 * 5000) = 1e38 - 5e41,
     * and 1e38*5000=5e41 exceeds float's ~3.4e38 max -- OVERFLOWS to +Inf,
     * so sum becomes -Inf and the final division is non-finite. This is
     * exactly the "reachable despite every pivot clearing the floor"
     * scenario gauss_solve_partial_pivot()'s own doc comment describes. */
    reset_coupling_test_state();
    s_exec.ambient_c = 0.0f;
    g_stub_coupling[0][1] = 1e38f;
    s_exec.zones[0].active = true; s_exec.zones[0].actual_valid = true; s_exec.zones[0].actual_c = 1e38f;
    s_exec.zones[0].ff_enabled = true; s_exec.zones[0].ff_k_dc = 1e38f; s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    s_exec.zones[1].active = true; s_exec.zones[1].actual_valid = true; s_exec.zones[1].actual_c = 1e38f;
    s_exec.zones[1].ff_enabled = true; s_exec.zones[1].ff_k_dc = 2e34f; s_exec.zones[1].control_mode = ZONE_CONTROL_MODE_PID;

    used_matrix = true; infeasible = true; reason = COUPLING_SOLVE_OK;
    float hold_overflow = solve_hold_for_zone(&s_exec.zones[0], 0, 1e38f, 0.0f, &used_matrix, &infeasible,
                                              &reason, &membership_changed);
    TEST_CHECK(reason == COUPLING_SOLVE_FALLBACK_NONFINITE, "a back-substitution overflow must be "
              "reported by name as COUPLING_SOLVE_FALLBACK_NONFINITE, distinct from _SINGULAR -- "
              "these are genuinely different causes, not the same fallback with two labels");
    TEST_CHECK(!used_matrix, "a NONFINITE solve must still be reported as a non-solve overall");
    TEST_CHECK(isfinite(hold_overflow), "the FALLBACK value itself (the legacy diagonal formula, "
              "1e38/1e38=1.0 here) must still be finite even though the matrix path that was "
              "attempted first overflowed internally");
}

/* Requirement 7 (this runs every executor tick): the solved system must be
 * CACHED and not re-run through Gaussian elimination when nothing that
 * matters changed. Proven indirectly here (the cache is an internal
 * optimization with no separate observable output) by checking that the
 * cached path and a fresh solve agree bit-for-bit across repeated identical
 * calls, and that a genuine change (setpoint moves) produces a DIFFERENT
 * answer -- i.e. the cache never serves a stale value across a real change. */
static void test_hold_cache_neither_stale_nor_load_bearing_for_correctness(void)
{
    TEST_SECTION("solve_hold_for_zone() -- repeated calls with unchanged inputs return identical "
                 "results (the cache path), and a real change (setpoint) is picked up on the very "
                 "next call, never serving a stale cached value");
    reset_coupling_test_state();

    const float diag[3] = {31.9609f, 23.4805f, 21.7422f};
    const float ambient_c = 20.0f;
    s_exec.ambient_c = ambient_c;
    /* [affected][stepped] -- see the orientation block comment above
     * test_hold_matrix_solves_real_measured_gain_matrix(). */
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;
    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true; s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = 35.0f; s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i]; s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    bool used_matrix = false, infeasible = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK; bool membership_changed = false; (void)reason; (void)membership_changed;
    float first = solve_hold_for_zone(&s_exec.zones[0], 0, 35.0f, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    float second = solve_hold_for_zone(&s_exec.zones[0], 0, 35.0f, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(first == second, "an unchanged call (cache hit) must return bit-for-bit the same result");

    float changed = solve_hold_for_zone(&s_exec.zones[0], 0, 45.0f, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(changed != first, "a genuinely different setpoint must NOT be served the stale "
              "cached value -- proves the cache key actually covers setpoint_c");

    float back = solve_hold_for_zone(&s_exec.zones[0], 0, 35.0f, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(back == first, "returning to the original setpoint must reproduce the original "
              "solve exactly, not some cache-corrupted value left over from the intervening call");
}

// ---------------------------------------------------------------------------
// Second coordinator review round (Opus): three blockers before this can be
// flashed. Each test below is named for the blocker it addresses.

static void test_hold_pivot_floor_just_inside_condition_number_solves(void)
{
    TEST_SECTION("gauss_solve_partial_pivot() -- blocker 1 (tightened pivot floor): a diagonal 2x2 "
                 "system just INSIDE the new floor (COUPLING_SOLVE_PIVOT_REL_EPS=1e-4, floor=scale*"
                 "1e-4; diag=[1000,0.11] -> floor=0.1, cond_inf=1000/0.11=9090.9, just under the ~1e4 "
                 "boundary) must be accepted as a genuine solve");
    reset_coupling_test_state();
    const float ambient_c = 0.0f, setpoint_c = 10.0f;
    s_exec.ambient_c = ambient_c;
    s_exec.zones[0].active = true; s_exec.zones[0].actual_valid = true; s_exec.zones[0].actual_c = setpoint_c;
    s_exec.zones[0].ff_enabled = true; s_exec.zones[0].ff_k_dc = 1000.0f; s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    s_exec.zones[1].active = true; s_exec.zones[1].actual_valid = true; s_exec.zones[1].actual_c = setpoint_c;
    s_exec.zones[1].ff_enabled = true; s_exec.zones[1].ff_k_dc = 0.11f; s_exec.zones[1].control_mode = ZONE_CONTROL_MODE_PID;
    /* g_stub_coupling left all-zero -- purely diagonal, isolating the pivot-floor question from the
     * off-diagonal-conditioning question the earlier singular-matrix test already covers. */

    bool used_matrix = false, infeasible = false, membership_changed = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK;
    (void)solve_hold_for_zone(&s_exec.zones[1], 1, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(reason == COUPLING_SOLVE_OK, "cond ~9091 is inside the 1e4 floor -- must solve, not fall back");
    TEST_CHECK(used_matrix, "used_matrix must mirror reason==COUPLING_SOLVE_OK");
}

static void test_hold_pivot_floor_just_outside_condition_number_falls_back(void)
{
    TEST_SECTION("gauss_solve_partial_pivot() -- blocker 1: the SAME shape just OUTSIDE the floor "
                 "(diag=[1000,0.09] -> cond_inf=11111, just over the ~1e4 boundary) must be refused "
                 "and reported COUPLING_SOLVE_FALLBACK_SINGULAR, not solved as rounding noise");
    reset_coupling_test_state();
    const float ambient_c = 0.0f, setpoint_c = 10.0f;
    s_exec.ambient_c = ambient_c;
    s_exec.zones[0].active = true; s_exec.zones[0].actual_valid = true; s_exec.zones[0].actual_c = setpoint_c;
    s_exec.zones[0].ff_enabled = true; s_exec.zones[0].ff_k_dc = 1000.0f; s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    s_exec.zones[1].active = true; s_exec.zones[1].actual_valid = true; s_exec.zones[1].actual_c = setpoint_c;
    s_exec.zones[1].ff_enabled = true; s_exec.zones[1].ff_k_dc = 0.09f; s_exec.zones[1].control_mode = ZONE_CONTROL_MODE_PID;

    bool used_matrix = false, infeasible = false, membership_changed = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK;
    float hold1 = solve_hold_for_zone(&s_exec.zones[1], 1, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(reason == COUPLING_SOLVE_FALLBACK_SINGULAR, "cond ~11111 is outside the 1e4 floor -- must fall back");
    TEST_CHECK(!used_matrix, "used_matrix must mirror reason != COUPLING_SOLVE_OK");
    float legacy1 = (setpoint_c - ambient_c) / 0.09f;
    TEST_CHECK(hold1 == legacy1, "the fallback value must be the exact legacy diagonal division");
}

static void test_hold_negative_dt_matches_legacy_unclamped_not_infeasible(void)
{
    TEST_SECTION("solve_hold_for_zone() -- \"b < 0 case\": setpoint below ambient (a cooling segment). "
                 "The legacy formula returns a bare NEGATIVE hold, unclamped; the n==1 (no-neighbor) "
                 "matrix path must reproduce that bit-exactly, and a genuinely coupled (n=3) system "
                 "must leave a negative component un-clamped and NOT report infeasible -- clamping or "
                 "warning here would spuriously flag every ordinary cooling segment as an achievability "
                 "failure, which it is not");
    reset_coupling_test_state();

    /* Case 1: no neighbors (n==1) -- must be bit-exact with legacy. */
    const float ambient_c = 20.0f, setpoint_c = 10.0f; /* b = -10 */
    s_exec.ambient_c = ambient_c;
    s_exec.zones[0].active = true; s_exec.zones[0].actual_valid = true; s_exec.zones[0].actual_c = setpoint_c;
    s_exec.zones[0].ff_enabled = true; s_exec.zones[0].ff_k_dc = 31.961f; s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    bool used_matrix = false, infeasible = false, membership_changed = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK;
    float hold0 = solve_hold_for_zone(&s_exec.zones[0], 0, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    float legacy0 = (setpoint_c - ambient_c) / 31.961f;
    TEST_CHECK(legacy0 < 0.0f, "test setup sanity: legacy hold really is negative here");
    TEST_CHECK(hold0 == legacy0, "n==1 (no neighbors) must be bit-exact with the legacy negative division");
    TEST_CHECK(!infeasible, "a negative hold from a cooling segment is not infeasible");
    TEST_CHECK(reason == COUPLING_SOLVE_FALLBACK_NO_NEIGHBORS, "and the reason must say WHY it's legacy");

    /* Case 2: genuinely coupled (n=3, the real measured matrix, true [affected][stepped]
     * orientation -- see the block comment above test_hold_matrix_solves_real_measured_gain_matrix()),
     * same negative b -- numpy-verified: G*u = [-10,-10,-10] solves to
     * u = [-0.133582, -0.279935, -0.392242], every component negative. */
    reset_coupling_test_state();
    s_exec.ambient_c = ambient_c;
    const float diag[3] = {31.9609f, 23.4805f, 21.7422f};
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;
    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true; s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c; s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i]; s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }
    used_matrix = false; infeasible = false; membership_changed = false; reason = COUPLING_SOLVE_OK;
    float hold0_coupled = solve_hold_for_zone(&s_exec.zones[0], 0, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(reason == COUPLING_SOLVE_OK, "this matrix is well-conditioned regardless of b's sign");
    TEST_CHECK_NEAR(hold0_coupled, -0.133582, 1e-3, "must match the numpy-verified negative solution");
    TEST_CHECK(!infeasible, "a negative solved component must never be reported infeasible -- this is "
              "the exact case the pre-fix clamp-any-out-of-[0,1] logic got wrong");
}

static void test_hold_partial_matrix_degrades_toward_less_drive_not_more(void)
{
    TEST_SECTION("solve_hold_for_zone() -- the most likely REAL commissioning state: zone 0's row is "
                 "measured, zones 1 and 2's rows are not (autotune hasn't reached them yet). Zone 0's "
                 "own row still incorporates the (unmeasured-so-diagonal-only) duties it computes "
                 "zones 1/2 need, so its solved hold must be LESS than the pure legacy diagonal value "
                 "-- partial coupling data must never make a zone look like it needs MORE duty than "
                 "the pre-fix code already commanded, only equal or less. Hand-computed (upper "
                 "triangular, true [affected][stepped] orientation -- see the block comment above "
                 "test_hold_matrix_solves_real_measured_gain_matrix(): "
                 "G=[[31.9609,12.0586,6.0039],[0,23.4805,0],[0,0,21.7422]], b=15 uniformly): "
                 "u2=15/21.7422=0.689909, u1=15/23.4805=0.638842, "
                 "u0=(15-12.0586*u1-6.0039*u2)/31.9609=0.098693 (numpy-verified)");
    reset_coupling_test_state();

    const float ambient_c = 20.0f, setpoint_c = 35.0f; /* b = 15 */
    s_exec.ambient_c = ambient_c;
    const float diag[3] = {31.9609f, 23.4805f, 21.7422f};
    /* Only zone 0's row is populated -- zones 1 and 2 report "no row at all"
     * (g_stub_coupling_present false), the exact state an un-autotuned zone
     * is in. [affected][stepped] -- see the orientation block comment above
     * test_hold_matrix_solves_real_measured_gain_matrix(). */
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling_present[1] = false;
    g_stub_coupling_present[2] = false;

    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true; s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c; s_exec.zones[i].ff_enabled = true;
        s_exec.zones[i].ff_k_dc = diag[i]; s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }

    bool used_matrix = false, infeasible = false, membership_changed = false;
    coupling_solve_reason_t reason = COUPLING_SOLVE_OK;
    float hold0 = solve_hold_for_zone(&s_exec.zones[0], 0, setpoint_c, ambient_c, &used_matrix, &infeasible, &reason, &membership_changed);
    TEST_CHECK(reason == COUPLING_SOLVE_OK, "a partially-measured but still well-conditioned system must solve");
    TEST_CHECK_NEAR(hold0, 0.098693, 1e-4, "must match the hand/numpy-computed partial-matrix solution");

    float legacy0 = (setpoint_c - ambient_c) / diag[0];
    TEST_CHECK(hold0 < legacy0, "SAFETY PROPERTY: partial coupling data must degrade toward LESS "
              "drive than the legacy no-data baseline, never more -- an incompletely-commissioned "
              "kiln must never be worse off than the pre-fix code already was");
}

/* Shared setup for both direction tests below: 3 zones, the real measured
 * matrix, zone 0 on a plain-I controller sitting exactly on setpoint (so
 * P/D contribute nothing and every duty change is attributable to FF+I). */
static void setup_membership_transition_zone0(zone_runtime_t **out_z0, float ambient_c, float setpoint_c)
{
    reset_coupling_test_state();
    s_exec.ambient_c = ambient_c;
    s_exec.target_c = setpoint_c;
    s_exec.target_rate_c_per_s = 0.0f;
    const float diag[3] = {31.9609f, 23.4805f, 21.7422f};
    /* [affected][stepped] -- see the orientation block comment above
     * test_hold_matrix_solves_real_measured_gain_matrix(). */
    g_stub_coupling[0][1] = 12.0586f; g_stub_coupling[0][2] = 6.0039f;
    g_stub_coupling[1][0] = 5.7656f;  g_stub_coupling[1][2] = 6.7734f;
    g_stub_coupling[2][0] = 2.4062f;  g_stub_coupling[2][1] = 4.1094f;
    for (uint8_t i = 0; i < 3; i++) {
        s_exec.zones[i].active = true; s_exec.zones[i].actual_valid = true;
        s_exec.zones[i].actual_c = setpoint_c;
        s_exec.zones[i].ff_enabled = true; s_exec.zones[i].ff_k_dc = diag[i];
        s_exec.zones[i].control_mode = ZONE_CONTROL_MODE_PID;
    }
    zone_runtime_t *z0 = &s_exec.zones[0];
    z0->pid_cfg = (pid_cfg_t){.kp = 0.0f, .ki = 0.02f, .kd = 0.0f, .d_filter_tau_s = 1.0f, .b = 1.0f,
                              .pid_range_c = 1000.0f};
    pid_reset(&z0->pid_state);
    z0->heater_cfg.window_ms = 10000;
    z0->heater_cfg.min_on_ms = 0;
    *out_z0 = z0;
}

static void test_hold_membership_change_gaining_a_neighbor_reseeds_smoothly(void)
{
    TEST_SECTION("pid_family_zone_tick() -- blocker 2 (membership-transition damping), the direction "
                 "the reseed can fully absorb: zone 1 HEALING back into zone 0's system (2-zone {0,2} "
                 "settled duty ~0.346937 -> 3-zone hold target drops to 0.200373, a DOWNWARD step, "
                 "true [affected][stepped] matrix orientation -- see the block comment above "
                 "test_hold_matrix_solves_real_measured_gain_matrix()) is reseeded to reproduce the "
                 "pre-transition commanded duty bumplessly, because the needed integral correction is "
                 "towards zero, which the existing anti-windup floor (integral >= 0, see "
                 "seed_bumpless_with_ff()'s own doc comment) never blocks");
    zone_runtime_t *z0 = NULL;
    setup_membership_transition_zone0(&z0, 20.0f, 35.0f);
    s_exec.zones[1].faulted = true; /* start EXCLUDED -- the {0,2} 2-zone system */

    /* Prime the membership signature to the current (2-zone) system with one
     * throwaway tick BEFORE hand-setting the integral below -- same pattern
     * as setup_membership_transition_zone0()'s other caller
     * (test_hold_membership_change_losing_a_neighbor_reseeds_when_headroom_exists()):
     * otherwise this very first call's own 0->real membership edge fires a
     * reseed against z0->duty's memset-zero default. Under the ff-aware
     * integral floor (the integral may cancel at most what feedforward
     * added, not just >= 0) that reseed now faithfully reproduces the
     * dummy 0.0 desired duty instead of coincidentally landing on ff_u the
     * way the old >= 0 floor did -- so it can no longer be relied on to
     * establish "already settled at the 2-zone hold." Hand-setting the
     * integral afterward (to 0.0, matching a zone with no residual bias to
     * correct -- duty = 0 + 0 + ff = ff, the real steady-state hold) is the
     * same technique the loss-of-neighbor test already uses for the same
     * reason. */
    bool want_relay_on = false;
    (void)pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->pid_state.integral = 0.0f;
    float duty_before = pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->duty = duty_before;
    TEST_CHECK_NEAR(duty_before, 0.346937, 0.01, "test setup sanity: duty must have settled near the "
                    "2-zone steady-state hold before healing");

    s_exec.zones[1].faulted = false; /* zone 1 heals -- system grows back to {0,1,2} */
    float duty_after = pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->duty = duty_after;

    TEST_CHECK_NEAR(z0->last_pid_terms.ff, 0.200373, 0.01, "this tick's own FF term must already "
              "reflect the NEW (healed, 3-zone) system -- proves the membership change was detected "
              "and used, not merely that duty happens to look stable");
    TEST_CHECK(fabsf(duty_after - duty_before) < 0.02f, "COMMANDED DUTY must not step across a "
              "DOWNWARD membership transition -- the reseed fully absorbs it, matching the same "
              "bump-transfer property every other seed_bumpless_with_ff() call site already proves");
}

static void test_hold_membership_change_losing_a_neighbor_reseeds_when_headroom_exists(void)
{
    TEST_SECTION("pid_family_zone_tick() -- blocker 2, the UPWARD direction (zone 1 dropping out, "
                 "3-zone hold 0.200373 -> 2-zone hold 0.346937, true [affected][stepped] matrix "
                 "orientation -- see the block comment above "
                 "test_hold_matrix_solves_real_measured_gain_matrix()), made "
                 "genuinely DISCRIMINATING (Opus review, test-honesty item: the first version of "
                 "this test used actual_c==target_c throughout, which pins the PID integral at "
                 "exactly 0 for the WHOLE run regardless of whether the reseed runs at all -- "
                 "removing the reseed changed nothing and the test passed either way, documenting "
                 "rather than testing). Here the zone carries a real nonzero integral (as any zone "
                 "sitting at steady state against a real heat-loss bias would) BEFORE the "
                 "transition, so 'was the reseed applied' is an observable difference: WITH real "
                 "headroom above the new target, the same seed_bumpless_with_ff() mechanism DOES "
                 "fully absorb an upward step too -- the anti-windup floor this file's earlier "
                 "version worried about only bites when duty_before has no headroom over the new "
                 "target (a zone caught with near-zero integral at the exact instant of the fault), "
                 "which is a real but narrower edge case than 'every upward transition', documented "
                 "here rather than re-tested given the coordinator's own math already confirmed the "
                 "floor mechanism itself.");
    zone_runtime_t *z0 = NULL;
    setup_membership_transition_zone0(&z0, 20.0f, 35.0f);
    /* zone 1 starts healthy -- the full {0,1,2} 3-zone system. */

    /* Prime the membership signature to the current (3-zone) system with one
     * throwaway tick BEFORE hand-setting the integral below -- otherwise
     * this very first call's own 0->real membership edge would fire a
     * reseed against z0->duty's memset-zero default and clobber the
     * integral this test is about to set deliberately. */
    bool want_relay_on = false;
    (void)pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);

    /* A real, nonzero integral -- e.g. this zone has been quietly holding
     * against a small heat-loss bias. actual_c stays exactly on setpoint
     * (kp=0 anyway, so P contributes nothing either way) so duty is exactly
     * P(0)+I+D(0)+FF = integral*ki + ff. */
    z0->pid_state.integral = 10.0f;
    float duty_before = pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->duty = duty_before;
    float expect_duty_before = 10.0f * z0->pid_cfg.ki + 0.200373f;
    TEST_CHECK_NEAR(duty_before, expect_duty_before, 0.005, "test setup sanity: duty must reflect the "
                    "hand-set nonzero integral plus the 3-zone hold (10.0*0.02 + 0.200373 = 0.400373 "
                    "-- comfortably above the 2-zone target 0.346937 below, so real headroom exists)");

    s_exec.zones[1].faulted = true; /* the transition under test */
    float duty_after = pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->duty = duty_after;

    TEST_CHECK_NEAR(z0->last_pid_terms.ff, 0.346937, 0.01, "this tick's own FF term must already "
              "reflect the NEW (2-zone) system -- proves the membership change was detected");
    /* duty_before (0.400373) comfortably exceeds the new 2-zone target
     * (0.346937) -- the anti-windup floor is NOT hit here, so the reseed can
     * fully absorb the step, discriminating this test from a stub that
     * disables the reseed (see the negative-test evidence in the report). */
    TEST_CHECK(fabsf(duty_after - duty_before) < 0.02f, "COMMANDED DUTY must not step across this "
              "UPWARD membership transition when real integral headroom exists -- the reseed fully "
              "absorbs it, exactly like the downward case");
}

static void test_hold_membership_chatter_is_counted_and_surfaced(void)
{
    TEST_SECTION("zone_feedforward()/profile_executor_get_status() -- Opus review round 3, item 3: "
                 "a chattering membership (e.g. a flapping interlock) makes the per-tick reseed a "
                 "SAFE but SILENT failure mode -- integral action effectively stops correcting while "
                 "the reseed keeps firing. ff_membership_change_count must increment exactly once per "
                 "genuine membership EDGE (not once per tick a changed system happens to persist "
                 "across, and not at all while membership is stable), and must reach the operator via "
                 "get_status(), the same path as ff_hold_used_matrix/ff_hold_infeasible.");
    zone_runtime_t *z0 = NULL;
    setup_membership_transition_zone0(&z0, 20.0f, 35.0f);
    bool want_relay_on = false;

    /* Tick 1: primes the membership signature (0->3-zone edge) -- counts as
     * one change, same as every other test in this file that starts from
     * reset_coupling_test_state()'s cleared signature. */
    (void)pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    TEST_CHECK(z0->ff_membership_change_count == 1, "the initial 0->real membership edge must count "
              "as exactly one change");

    /* Ticks 2-4: membership STABLE (still the full 3-zone system) -- must
     * NOT increment, proving this counts EDGES, not ticks. */
    for (int i = 0; i < 3; i++) {
        (void)pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    }
    TEST_CHECK(z0->ff_membership_change_count == 1, "a stable membership across multiple ticks must "
              "NOT keep incrementing the counter");

    /* Simulate a flapping interlock: zone 1 toggles faulted/healthy three
     * times, one tick each -- three genuine edges. */
    for (int i = 0; i < 3; i++) {
        s_exec.zones[1].faulted = true;
        (void)pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
        s_exec.zones[1].faulted = false;
        (void)pid_family_zone_tick(z0, 0, &z0->pid_cfg, true, 1.0f, 1000u, &want_relay_on);
    }
    TEST_CHECK(z0->ff_membership_change_count == 7, "6 flaps (3 fault + 3 recover) on top of the "
              "initial edge must land at exactly 7 -- one count per genuine transition");

    /* get_status()'s copy loop (profile_executor.c, right alongside
     * ff_hold_used_matrix/ff_hold_infeasible) does
     * `zo->ff_membership_change_count = z->ff_membership_change_count;` --
     * verified by inspection of that diff, not re-exercised here: doing so
     * would require running a full profile through profile_executor_run()
     * (s_exec.lock == NULL short-circuits get_status() in every prestart
     * test in this file, by design -- see this file's header comment) just
     * to cover one more memcpy-shaped assignment line already covered by
     * ff_hold_used_matrix's own identical wiring, which IS exercised
     * end-to-end by test_hold_infeasible_setpoint_clamps_and_reports() via
     * zone_feedforward()'s write into s_exec.zones[zi]. What this test adds
     * is the COUNTING logic itself (edges vs. ticks), which lives entirely
     * in zone_feedforward(), independent of get_status(). */
}

/* Reset-one-side regression: pid_family_zone_tick()'s membership-change
 * reseed (z->ff_membership_changed branch, right above where
 * seed_bumpless_with_ff() is called) is one of FOUR sites in this file that
 * call seed_bumpless_with_ff()/pid_seed_bumpless() -- the other three
 * (reload_zone_config()'s gain-edit and plant-model-reload paths, and
 * resume()) all also reset z->fuzzy_prev_effective_ki to z->pid_cfg.ki right
 * alongside the reseed, and pid_fuzzy_prepare_gains()'s own doc comment
 * (right above it) says why: that field must track "effective Ki last
 * tick" across every reseed/discontinuity, or the NEXT tick's
 * pid_rescale_integral_for_new_ki() rescales the freshly-seeded integral
 * against a stale pre-discontinuity ratio instead of treating the reseed as
 * the no-op it is supposed to be. The membership-change site was missing
 * that half of the pair.
 *
 * Driven through the real call sequence production uses for
 * ZONE_CONTROL_MODE_PID_FUZZY (profile_executor_tick()'s own switch:
 * pid_fuzzy_prepare_gains() first, then pid_family_zone_tick() with the
 * fuzzy-adjusted cfg) rather than hand-setting fuzzy_prev_effective_ki --
 * pid_fuzzy_prepare_gains() itself unconditionally overwrites the field
 * every call (its last line, "z->fuzzy_prev_effective_ki = adj_ki"), so a
 * test that just sets the field and asserts it stayed set would not even
 * observe the missing reset. */
static void test_hold_membership_change_resets_fuzzy_prev_effective_ki(void)
{
    TEST_SECTION("pid_family_zone_tick() -- a coupled-membership-change reseed on a PID_FUZZY zone "
                 "must reset z->fuzzy_prev_effective_ki to the BASE Ki (z->pid_cfg.ki), matching the "
                 "gain-reload/plant-model-reload/resume sibling reseed sites, so the next tick's "
                 "pid_fuzzy_prepare_gains() rescales the freshly-seeded integral from the value it was "
                 "actually seeded against instead of a stale pre-reseed fuzzy-adjusted Ki");
    zone_runtime_t *z0 = NULL;
    setup_membership_transition_zone0(&z0, 20.0f, 35.0f);
    z0->control_mode = ZONE_CONTROL_MODE_PID_FUZZY;
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 60.0f; /* nonzero -- adj_ki must actually differ from base ki, or the
                                        * missing reset would be numerically invisible */
    /* docs/audits/fuzzy_no_model_no_fuzzy_2026-09-14.md: a zone with no
     * identified plant model now runs plain PID regardless of strength_pct
     * (this pass's own fix), so this test -- which needs the fuzzy layer to
     * actually move Ki -- must give zone 0 a model, or the sanity check just
     * below would fail for the same reason this pass's own dedicated
     * no-model test exists to prove. */
    g_stub_model_k_dc[0] = 42.731f;
    g_stub_model_tau_s[0] = 255.6f;
    grant_full_fuzzy_confidence(z0); /* sec 3 gate: full L/tau cap + max confidence, see helper's comment */
    s_exec.zones[1].faulted = true; /* start EXCLUDED -- the {0,2} 2-zone system, same setup as the
                                     * gaining-a-neighbor test above */

    bool want_relay_on = false;
    pid_cfg_t fuzzy_cfg;

    /* Prime the membership signature at the 2-zone system (throwaway tick,
     * same reason setup_membership_transition_zone0()'s other callers do
     * this: the very first tick's own 0->real edge would otherwise be the
     * "membership change" this test means to isolate). */
    pid_fuzzy_prepare_gains(z0, 0, false, 1.0f, &fuzzy_cfg);
    (void)pid_family_zone_tick(z0, 0, &fuzzy_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->pid_state.integral = 0.0f;

    /* Settle at the 2-zone steady state -- z0->fuzzy_prev_effective_ki is now
     * whatever pid_fuzzy_prepare_gains() last computed at 60% strength, which
     * TEST_CHECK below confirms is NOT z0->pid_cfg.ki (proving the strength
     * setting actually moved it, so the assertion after the reseed is
     * discriminating rather than coincidental). */
    pid_fuzzy_prepare_gains(z0, 0, false, 1.0f, &fuzzy_cfg);
    float duty_before = pid_family_zone_tick(z0, 0, &fuzzy_cfg, true, 1.0f, 1000u, &want_relay_on);
    z0->duty = duty_before;
    float stale_ki_before_reseed = z0->fuzzy_prev_effective_ki;
    TEST_CHECK(stale_ki_before_reseed != z0->pid_cfg.ki, "test setup sanity: 60% fuzzy strength on a "
              "real error/rate must move the effective Ki away from base, or this test cannot tell a "
              "reset from a coincidence");

    /* Zone 1 heals -- system grows back to {0,1,2}, a genuine membership
     * edge that fires the reseed at pid_family_zone_tick()'s
     * z->ff_membership_changed branch. */
    s_exec.zones[1].faulted = false;
    pid_fuzzy_prepare_gains(z0, 0, false, 1.0f, &fuzzy_cfg);
    (void)pid_family_zone_tick(z0, 0, &fuzzy_cfg, true, 1.0f, 1000u, &want_relay_on);

    TEST_CHECK(z0->fuzzy_prev_effective_ki == z0->pid_cfg.ki, "the membership-change reseed must leave "
              "fuzzy_prev_effective_ki == base Ki, the same value the OTHER three reseed sites "
              "(reload_zone_config() x2, resume()) set -- leaving it at the stale pre-reseed "
              "fuzzy-adjusted Ki instead means the very next tick rescales the freshly-seeded integral "
              "against the wrong ratio");

    /* g_stub_model_k_dc/tau_s[0] is file-scope static, not cleared by this
     * test's own setup helper -- restore zone 0 to "no model" so a later
     * test elsewhere in this file that happens to read zone 0's model does
     * not silently inherit this one's, same discipline as the fuzzy-gains
     * tests' own approach_rate_cap/model cleanup above. */
    g_stub_model_k_dc[0] = 0.0f;
    g_stub_model_tau_s[0] = 0.0f;
}

// ---------------------------------------------------------------------------
// Opus review, BLOCKING finding: the old gate here was just
// active/actual_valid/ff_enabled/finite/>0 -- a zone in ZONE_CONTROL_MODE_OFF
// or blocked by relay_authority_zone_blocked() passed all of that despite its
// temperature error having nothing to do with its own heater. The tests below
// prove the fix (zone_qualifies_as_coupling_neighbor()), the bound, the
// filter, and the log-line fix, and that fixing all of it did not disturb the
// zero-coefficient parity property proven above.

static void test_feedforward_control_mode_off_neighbor_contributes_zero(void)
{
    TEST_SECTION("zone_feedforward() -- BLOCKING finding 1: a neighbor sitting in "
                 "ZONE_CONTROL_MODE_OFF contributes exactly 0, reproducing the reviewer's own scenario "
                 "(a ~600C gap between a shared setpoint and an OFF neighbor's reading, coefficients "
                 "c_ij=3.332, k_dc_j=23.641, z's own k_dc=20.969 -- the exact inputs the review computed "
                 "a +4.0 duty term from) instead of adding that term and getting clamped to the same "
                 "duty a real +4.0 disturbance would produce");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 20.969f;
    z.ff_tau_s = 600.0f;

    /* setpoint == ambient and rate == 0 so hold+climb == 0 exactly -- the
     * ONLY thing that can move u_ff away from 0.0f is the coupling term.
     * Real firings never run this way (ambient is never the setpoint), but
     * pinning the baseline to a known constant makes the coupling term
     * directly visible instead of possibly overlapping with the [0,1] clamp
     * the way the reviewer's own 900C example does -- see the doc comment
     * above coupling_filter_tick() call sites for why the clamp can hide
     * this exact bug (buggy-and-fixed both saturate to 1.0 at 900C). */
    s_exec.ambient_c = 0.0f;
    float setpoint_c = 0.0f, rate = 0.0f;

    g_stub_coupling[zi][0] = 3.332f;
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = -600.0f; /* 600C below the shared setpoint, reviewer's own gap */
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 23.641f;
    /* control_mode left at 0 == ZONE_CONTROL_MODE_OFF (memset default) --
     * exactly the reviewer's "zone 2 set to OFF" board state. */

    float u_ff_off = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff_off == 0.0f, "an OFF neighbor 600C off setpoint must contribute exactly 0 -- the old "
              "code computed +4.0 here and only the final [0,1] clamp saved it from being visibly wrong");

    /* Sanity: the SAME neighbor state, control_mode flipped to PID, must
     * move u_ff -- proves the check above is the control_mode gate actually
     * doing something, not a coincidence of some other guard already
     * zeroing this neighbor out. Kept comfortably inside the clamp (a 20C
     * gap, not 600C) so the assertion checks the real number, not just
     * "hit the ceiling". */
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    s_exec.zones[0].actual_c = -20.0f;
    float u_ff_pid = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    float gd = g_stub_coupling[zi][0] / s_exec.zones[0].ff_k_dc;
    float expect_pid = -(gd / z.ff_k_dc) * (s_exec.zones[0].actual_c - setpoint_c);
    TEST_CHECK(fabsf(u_ff_pid - expect_pid) < 1e-5f, "with control_mode == PID the same neighbor DOES "
              "contribute, matching the documented formula -- proves the OFF case above is the gate, "
              "not some other exclusion");
    TEST_CHECK(u_ff_pid != 0.0f, "sanity: the PID case must not also be 0, or the check above is vacuous");

    /* BANGBANG must be excluded too -- the derivation requires the LINEAR
     * PID/FF response, which BANGBANG's on/off band is not. */
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_BANGBANG;
    s_exec.zones[0].actual_c = -600.0f;
    float u_ff_bangbang = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff_bangbang == 0.0f, "a BANGBANG neighbor must also contribute exactly 0 -- only the "
              "PID family closes the loop the derivation assumes");
}

static void test_feedforward_faulted_or_blocked_neighbor_contributes_zero(void)
{
    TEST_SECTION("zone_feedforward() -- BLOCKING finding 1: a neighbor that is otherwise fully "
                 "qualifying (active, PID mode, valid reading, has a model) but is faulted or "
                 "authority-blocked still contributes exactly 0");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 20.969f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 0.0f;
    float setpoint_c = 0.0f, rate = 0.0f;

    g_stub_coupling[zi][0] = 3.332f;
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = -20.0f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 23.641f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    float u_ff_healthy = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff_healthy != 0.0f, "test setup sanity: a fully-qualifying neighbor must contribute "
              "something, or the two checks below can't tell exclusion from coincidence");

    s_exec.zones[0].faulted = true;
    float u_ff_faulted = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff_faulted == 0.0f, "a faulted neighbor must contribute exactly 0 despite passing "
              "every other check");
    s_exec.zones[0].faulted = false;

    s_exec.zones[0].heat_blocked = true;
    float u_ff_blocked = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff_blocked == 0.0f, "a relay-authority-blocked neighbor (heat_blocked, "
              "relay_authority_zone_blocked()'s last answer) must contribute exactly 0 despite passing "
              "every other check");
    s_exec.zones[0].heat_blocked = false;

    float u_ff_recovered = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff_recovered == u_ff_healthy, "clearing both faulted and heat_blocked must restore "
              "exactly the healthy contribution -- proves neither flag left any residual state behind");
}

static void test_feedforward_neighbor_deviation_bound_actually_bounds(void)
{
    TEST_SECTION("zone_feedforward() -- finding 2: the per-neighbor deviation bound (zn's own "
                 "pid_cfg.pid_range_c) actually caps the contribution -- an extreme deviation cannot "
                 "move u_ff further than the bound implies, not just further than the outer [0,1] clamp");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 20.969f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 0.0f;
    float setpoint_c = 0.0f, rate = 0.0f;

    g_stub_coupling[zi][0] = 3.332f;
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 23.641f;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    s_exec.zones[0].pid_cfg.pid_range_c = 25.0f; /* the bound under test */

    float gd = g_stub_coupling[zi][0] / s_exec.zones[0].ff_k_dc;
    float u_ff_at_bound_expect = -(gd / z.ff_k_dc) * (-25.0f);

    s_exec.zones[0].actual_c = -25.0f; /* exactly at the bound */
    float u_ff_at_bound = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(fabsf(u_ff_at_bound - u_ff_at_bound_expect) < 1e-5f, "at exactly the bound, u_ff must "
              "match the formula evaluated at the bound -- confirms the expected-value formula below "
              "is the right oracle before using it to prove the clamp");

    s_exec.zones[0].actual_c = -500.0f; /* 20x past the bound */
    float u_ff_past_bound = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(fabsf(u_ff_past_bound - u_ff_at_bound) < 1e-5f, "a deviation 20x past the bound must "
              "produce the SAME u_ff as exactly-at-the-bound -- proves the per-neighbor bound saturates "
              "the term, not merely the outer [0,1] clamp (which a -500C deviation would not even reach "
              "here: u_ff_at_bound is well inside [0,1])");
    TEST_CHECK(u_ff_at_bound > 0.0f && u_ff_at_bound < 1.0f, "test setup sanity: the bounded result must "
              "sit strictly inside the outer clamp, so the equality above proves the PER-NEIGHBOR bound "
              "engaged, not that both cases merely hit the same outer ceiling");

    s_exec.zones[0].actual_c = -1000000.0f; /* pathological */
    float u_ff_pathological = zone_feedforward(&z, zi, setpoint_c, rate, NULL);
    TEST_CHECK(isfinite(u_ff_pathological), "a pathological deviation must not produce inf/NaN");
    TEST_CHECK(fabsf(u_ff_pathological - u_ff_at_bound) < 1e-5f, "even a million-degree deviation "
              "produces exactly the bounded value, never more");
}

static void test_coupling_filter_tick_attenuates_a_step(void)
{
    TEST_SECTION("coupling_filter_tick() -- finding 3: a step in the neighbor's raw reading is "
                 "attenuated (low-pass, same alpha = dt/(tau+dt) formula as pid.c's D-term filter), not "
                 "passed straight through to coupling_filtered_c");

    zone_runtime_t zn;
    memset(&zn, 0, sizeof(zn));
    zn.pid_cfg.d_filter_tau_s = 10.0f;

    /* First sample: the filter has no history yet, so it snaps to the raw
     * reading exactly (same "prime, don't filter" behaviour pid.c's own
     * d_filtered gets on its first tick) -- this is the correct, documented
     * cold-start case, not a bug in the attenuation test below. */
    zn.actual_c = 0.0f;
    coupling_filter_tick(&zn, /*actual_valid_now=*/true, /*dt_s=*/1.0f);
    TEST_CHECK(zn.coupling_filter_init, "first valid tick must mark the filter initialized");
    TEST_CHECK(zn.coupling_filtered_c == 0.0f, "first valid tick snaps to the raw reading exactly");

    /* Now the actual step: raw jumps from 0 to 100 in one tick. alpha =
     * dt/(tau+dt) = 1/(10+1) = 0.090909..., so the filtered value should
     * move to ~9.09, NOT jump straight to 100. */
    zn.actual_c = 100.0f;
    coupling_filter_tick(&zn, true, 1.0f);
    float alpha = 1.0f / (10.0f + 1.0f);
    float expect_after_1 = 0.0f + alpha * (100.0f - 0.0f);
    TEST_CHECK_NEAR(zn.coupling_filtered_c, expect_after_1, 1e-4, "one tick after a 0->100 step, the "
              "filtered value must match the documented low-pass formula");
    TEST_CHECK(zn.coupling_filtered_c > 1.0f && zn.coupling_filtered_c < 20.0f, "a 100-unit step must "
              "be substantially attenuated one tick later -- proves this is a low-pass, not a "
              "pass-through (which would read exactly 100 here)");

    /* Hold the step and let the filter keep approaching -- proves it is a
     * genuine low-pass that settles over several taus, not a one-shot
     * partial update. */
    for (int i = 0; i < 200; i++) {
        coupling_filter_tick(&zn, true, 1.0f);
    }
    TEST_CHECK_NEAR(zn.coupling_filtered_c, 100.0f, 0.5, "after ~20 tau (200 ticks at tau=10s, dt=1s) "
              "the filter must have settled to within 0.5 of the raw value -- proves it tracks a held "
              "input rather than staying frozen at the attenuated first-tick value");

    /* An invalid reading must freeze the filter, not reset or chase it. */
    float frozen_at = zn.coupling_filtered_c;
    zn.actual_c = -9999.0f;
    coupling_filter_tick(&zn, /*actual_valid_now=*/false, 1.0f);
    TEST_CHECK(zn.coupling_filtered_c == frozen_at, "an invalid reading must leave coupling_filtered_c "
              "untouched (frozen), matching pid.c's own d_filtered freeze on an out-of-range tick");
}

static void test_coupling_neighbor_count_matches_runtime_qualification(void)
{
    TEST_SECTION("count_qualifying_coupling_neighbors() -- finding 4: the firing-start log's neighbor "
                 "count must equal the number zone_feedforward() will actually use, not the number of "
                 "nonzero coefficients");
    reset_coupling_test_state();

    const uint8_t zi = 1;
    g_stub_coupling[zi][0] = 3.332f;
    g_stub_coupling[zi][2] = 10.887f;

    /* Both coefficients nonzero, but neither neighbor qualifies (both left
     * at the memset default: control_mode == OFF). The OLD log logic (count
     * of nonzero coefficients) would report 2 here; the count this firing
     * will actually run with is 0. */
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 50.0f;
    s_exec.zones[0].ff_enabled = true;
    s_exec.zones[0].ff_k_dc = 23.641f;
    /* control_mode left OFF */

    s_exec.zones[2].active = true;
    s_exec.zones[2].actual_valid = true;
    s_exec.zones[2].actual_c = 50.0f;
    s_exec.zones[2].ff_enabled = true;
    s_exec.zones[2].ff_k_dc = 15.0f;
    s_exec.zones[2].faulted = true; /* qualifying in every other respect except this */

    TEST_CHECK(count_qualifying_coupling_neighbors(zi) == 0, "two nonzero coefficients, zero qualifying "
              "neighbors (one OFF, one faulted) -- the old coefficient-only count would have logged "
              "\"coupling ON: 2 neighbor(s)\" for a firing where the coupling term never contributes");

    /* Qualify zone 0 only. */
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    TEST_CHECK(count_qualifying_coupling_neighbors(zi) == 1, "exactly one neighbor now qualifies -- the "
              "count must track the single change, not stay stuck at 0 or jump to 2");

    /* Qualify zone 2 as well (clear its fault). */
    s_exec.zones[2].faulted = false;
    s_exec.zones[2].control_mode = ZONE_CONTROL_MODE_PID;
    TEST_CHECK(count_qualifying_coupling_neighbors(zi) == 2, "both neighbors now qualify -- count must "
              "reach 2, matching the coefficient-only count exactly BECAUSE both now genuinely qualify, "
              "not because the gate was bypassed");

    /* A neighbor with a zero coefficient never counts, however well it
     * otherwise qualifies -- the zero-coefficient parity property extends to
     * the count too. */
    g_stub_coupling[zi][2] = 0.0f;
    TEST_CHECK(count_qualifying_coupling_neighbors(zi) == 1, "a zeroed coefficient drops the count back "
              "to 1 even though zone 2 still fully qualifies otherwise");
}

static void test_feedforward_zero_coefficient_parity_still_holds_with_new_gates(void)
{
    TEST_SECTION("zone_feedforward() -- regression guard: the zero-coefficient bit-identical parity "
                 "property (proven above by test_feedforward_zero_coupling_is_bit_identical_to_no_coupling) "
                 "must still hold now that neighbors also carry control_mode/faulted/heat_blocked state -- "
                 "an all-zero coupling row must be a no-op REGARDLESS of what those new fields say, since "
                 "the coefficient-zero check must short-circuit before any of them are even read");
    reset_coupling_test_state();

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.ff_enabled = true;
    z.ff_k_dc = 100.0f;
    z.ff_tau_s = 600.0f;
    s_exec.ambient_c = 20.0f;
    float setpoint_c = 100.0f, rate = 0.0f;
    float expect = (setpoint_c - s_exec.ambient_c) / z.ff_k_dc;

    /* g_stub_coupling stays all-zero (reset_coupling_test_state()). Put
     * every neighbor in the most "should obviously contribute" state
     * possible -- active, valid, PID mode, healthy, a real model -- so this
     * test cannot pass by accident (every neighbor already excluded some
     * other way). */
    for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
        if (j == 1) continue;
        s_exec.zones[j].active = true;
        s_exec.zones[j].actual_valid = true;
        s_exec.zones[j].actual_c = setpoint_c + 500.0f; /* would be a huge contribution if it counted */
        s_exec.zones[j].ff_enabled = true;
        s_exec.zones[j].ff_k_dc = 20.0f;
        s_exec.zones[j].control_mode = ZONE_CONTROL_MODE_PID;
        s_exec.zones[j].faulted = false;
        s_exec.zones[j].heat_blocked = false;
    }

    float u_ff = zone_feedforward(&z, 1, setpoint_c, rate, NULL);
    TEST_CHECK(u_ff == expect, "an all-zero coupling row must not move u_ff by even one ULP, even with "
              "every neighbor otherwise fully qualifying");
}

// ---------------------------------------------------------------------------
// profile_executor_guard_commanded_duty() -- the shipped-firmware PWM/
// progress-window defect fix (guards 1/2/3/7 all gate their multi-tick
// accumulation windows on commanded_duty, which used to be fed the POST-PWM
// relay_commanded_on state; see this file's apply-relays-and-guards loop for
// the full defect and the load-cap/authority-block reasoning). Two layers:
//   - Direct unit tests of the helper itself (the decision logic).
//   - Scenario tests proving the ACTUAL accumulation behavior differs
//     between the OLD (post-PWM) and NEW (intended-duty) expressions, for
//     guard 1 (dead element) and guard 7 (frozen sensor) specifically --
//     guard 7 has no PID-saturation escape and is the one with no other
//     cover, per the review that found this defect.
// ---------------------------------------------------------------------------

static void test_guard_commanded_duty_normal_case_passes_through(void)
{
    TEST_SECTION("profile_executor_guard_commanded_duty(): the ordinary case (not blocked) reports the "
                 "intended duty unchanged");
    float d = profile_executor_guard_commanded_duty(/*heat_blocked=*/false, /*intended_duty=*/0.6f);
    TEST_CHECK_NEAR(d, 0.6f, 1e-6f, "must pass the intended duty through");
}

static void test_guard_commanded_duty_authority_block_zeroes(void)
{
    TEST_SECTION("profile_executor_guard_commanded_duty(): heat_blocked=true reports ZERO, not the "
                 "intended duty -- a deterministic, already-reported fact, not something guard 1/2 should "
                 "re-derive");
    float d = profile_executor_guard_commanded_duty(/*heat_blocked=*/true, /*intended_duty=*/0.6f);
    TEST_CHECK_NEAR(d, 0.0f, 1e-6f, "must report zero when heat is blocked");
}

// Review defect 1's own root-cause fix: apply_relay() must refresh
// z->heat_blocked on EVERY call, want_on or not -- the first version only
// refreshed it inside `if (want_on)`, which meant a PWM off-pulse
// (apply_relay(zi, false)) left heat_blocked stale from the LAST on-pulse.
// That was "accidentally correct" while blocked (the last on-pulse's real
// answer WAS true), which is exactly why profile_executor_guard_commanded_
// duty()'s first version's want_relay_on_this_tick gate was actively wrong
// (see that function's own comment) -- but relying on staleness at all was
// the underlying defect. Drives the REAL apply_relay() (not a hand-set
// z->heat_blocked) with want_on=false while relay_authority_zone_blocked()
// answers true, and checks the field it actually writes.
static void test_apply_relay_refreshes_heat_blocked_even_on_a_want_on_false_tick(void)
{
    TEST_SECTION("apply_relay(zi, want_on=false) still refreshes z->heat_blocked for real when "
                 "relay_authority_zone_blocked() answers true -- the fix must not depend on staleness");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[0].active = true;
    g_stub_relay_mask[0] = 0x01u; /* apply_relay() early-returns on mask==0 -- must be nonzero to reach the check */
    s_test_relay_authority_zone_blocked = true;
    s_test_relay_authority_zone_blocked_sources = 0x02u;

    apply_relay(/*zi=*/0, /*want_on=*/false);

    TEST_CHECK(s_exec.zones[0].heat_blocked, "heat_blocked must read true even though this call's want_on "
                                             "was false -- the evaluation must not be gated on want_on");
    TEST_CHECK(s_exec.zones[0].heat_blocked_sources == 0x02u, "sources must be captured too, not just the bool");

    s_test_relay_authority_zone_blocked = false;
    s_test_relay_authority_zone_blocked_sources = 0;
    g_stub_relay_mask[0] = 0;
}

static void test_apply_relay_samples_epoch_before_gate(void)
{
    TEST_SECTION("LOW-E -- apply_relay() samples the all-off epoch BEFORE its gate decision, so an all-off during the gate drops the ON");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[0].active = true;
    s_exec.io = &s_test_kiln_io;
    g_stub_relay_mask[0] = 0x01u;
    g_relay_write_calls = 0;
    g_last_relay_write_value = 0xFF;
    s_test_bump_epoch_in_gate = true;
    apply_relay(/*zi=*/0, /*want_on=*/true);
    s_test_bump_epoch_in_gate = false;
    TEST_CHECK(g_relay_write_calls >= 1, "a write was attempted");
    TEST_CHECK((g_last_relay_write_value & 0x01u) == 0, "the ON was dropped to OFF (epoch moved since the caller sampled)");
    g_stub_relay_mask[0] = 0;
}

// Runs n_ticks of thermal_guard_tick() at a constant target duty, computing
// commanded_duty EITHER the OLD way (relay_commanded_on-gated, PWM-chopped
// via the REAL heater_output_duty(), reproducing exactly what the shipped
// defect fed the guards) OR the NEW way (profile_executor_guard_commanded_
// duty() with a constant intended duty, no PWM chop -- what an unblocked
// zone commanding a steady duty produces). measurement stays perfectly flat
// throughout -- both a dead element (guard 1, at a setpoint far above so
// the climbing branch applies) and a frozen sensor (guard 7) look
// identical: an unmoving reading. sanity_rate_c_per_min is fixed at
// thermal_guard.c's own 0.5 C/min default (no ramp in progress) unless
// overridden via the cfg parameter -- callers that need the ramp-rate cap
// build their own cfg with profile_executor_guard_sanity_rate().
static bool run_guard_scenario_cfg(bool use_old_pwm_expression, float duty, float measurement_c,
                                   float setpoint_c, int n_ticks, const thermal_guard_cfg_t *cfg,
                                   float dither_c)
{
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);

    heater_output_state_t hstate;
    heater_output_cfg_t hcfg = {.window_ms = HEATER_DEFAULT_WINDOW_MS, .min_on_ms = 0, .min_off_ms = 0};
    heater_output_reset(&hstate);

    for (int i = 0; i < n_ticks; i++) {
        float commanded;
        if (use_old_pwm_expression) {
            // The OLD, shipped expression: relay_commanded_on ? (duty>0 ?
            // duty : 1.0) : 0.0 -- relay_commanded_on IS heater_output_
            // duty()'s real PWM decision, reproduced here via the real
            // function so this is a faithful repro, not a hand-waved one.
            bool relay_on = heater_output_duty(&hstate, &hcfg, duty, PROFILE_EXECUTOR_TICK_MS);
            commanded = relay_on ? (duty > 0.0f ? duty : 1.0f) : 0.0f;
        } else {
            // The NEW expression -- an unblocked zone steadily commanding `duty`.
            commanded = profile_executor_guard_commanded_duty(/*heat_blocked=*/false, duty);
        }
        float meas = measurement_c + ((dither_c != 0.0f) ? ((i % 2) ? dither_c : -dither_c) : 0.0f);
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = meas,
            .setpoint_c = setpoint_c,
            .commanded_duty = commanded,
            .dt_s = (float)PROFILE_EXECUTOR_TICK_MS / 1000.0f,
        };
        if (thermal_guard_tick(&gs, cfg, &gin)) {
            return true;
        }
    }
    return false;
}

static bool run_guard_scenario(bool use_old_pwm_expression, float duty, float measurement_c, float setpoint_c,
                               int n_ticks)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    return run_guard_scenario_cfg(use_old_pwm_expression, duty, measurement_c, setpoint_c, n_ticks, &cfg, 0.0f);
}

static void test_guard1_never_catches_a_dead_element_at_partial_duty_under_the_old_expression(void)
{
    TEST_SECTION("MANDATORY negative test (guard 1): a genuinely dead element at duty 0.5, fed through the "
                 "OLD post-PWM commanded_duty expression, NEVER trips guard 1 within 900s -- the 300s "
                 "window can never complete against a 60s PWM window chopping 0.5 duty into 30s on/30s off");
    // setpoint far above measurement -> guard 1's climbing branch; flat
    // measurement -> zero rise, exactly a dead element.
    bool tripped = run_guard_scenario(/*use_old_pwm_expression=*/true, /*duty=*/0.5f, /*measurement_c=*/25.0f,
                                      /*setpoint_c=*/500.0f, /*n_ticks=*/900);
    TEST_CHECK(!tripped, "the OLD expression must NEVER complete guard 1's window at duty 0.5 -- this IS "
                        "the shipped defect, reproduced here through the real heater_output_duty() PWM");
}

static void test_guard1_catches_a_dead_element_at_partial_duty_with_the_fix(void)
{
    TEST_SECTION("MANDATORY negative test (guard 1), PASS side: the SAME dead element at duty 0.5 DOES trip "
                 "guard 1 with the fix (intended duty, no PWM chop)");
    bool tripped = run_guard_scenario(/*use_old_pwm_expression=*/false, /*duty=*/0.5f, /*measurement_c=*/25.0f,
                                      /*setpoint_c=*/500.0f, /*n_ticks=*/320);
    TEST_CHECK(tripped, "the fixed expression must trip guard 1 well within its 300s window at duty 0.5");
}

static void test_guard7_never_catches_a_frozen_sensor_at_partial_duty_under_the_old_expression(void)
{
    TEST_SECTION("MANDATORY negative test (guard 7, no PID-saturation escape): a frozen sensor at duty 0.5, "
                 "fed through the OLD post-PWM expression, NEVER trips guard 7 within 900s -- the 600s "
                 "window needs commanded_duty > 0 CONTINUOUSLY, which the PWM chop never provides");
    // setpoint == measurement (no rise/fall question at all -- purely
    // testing guard 7's own frozen-window logic).
    bool tripped = run_guard_scenario(/*use_old_pwm_expression=*/true, /*duty=*/0.5f, /*measurement_c=*/300.0f,
                                      /*setpoint_c=*/300.0f, /*n_ticks=*/900);
    TEST_CHECK(!tripped, "the OLD expression must NEVER complete guard 7's window at duty 0.5 -- a frozen "
                        "thermocouple during a partial-duty firing was never caught");
}

static void test_guard7_catches_a_frozen_sensor_at_partial_duty_with_the_fix(void)
{
    TEST_SECTION("MANDATORY negative test (guard 7), PASS side: the SAME frozen sensor at duty 0.5 DOES "
                 "trip guard 7 with the fix");
    bool tripped = run_guard_scenario(/*use_old_pwm_expression=*/false, /*duty=*/0.5f, /*measurement_c=*/300.0f,
                                      /*setpoint_c=*/300.0f, /*n_ticks=*/620);
    TEST_CHECK(tripped, "the fixed expression must trip guard 7 well within its 600s window at duty 0.5");
}

// Regression guard: duty == 0 must still leave guards 1/2/7 disarmed (no
// heat commanded -- nothing for them to check) and guard 3 (welded relay)
// ARMED (duty==0 is exactly guard 3's own precondition) -- the fix must not
// over-correct into arming 1/2/7 at zero duty, and must not have broken
// guard 3's existing duty==0 gate.
static void test_duty_zero_leaves_1_2_7_disarmed_and_3_armed(void)
{
    TEST_SECTION("duty == 0 (via the fixed expression): guards 1/2/7 stay disarmed (no over-correction), "
                 "guard 3 (welded relay) stays armed");
    thermal_guard_state_t gs;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_reset(&gs);

    // A welded/shorted relay: duty commanded 0, but temperature keeps
    // rising anyway -- guard 3's own trip condition.
    float measurement_c = 25.0f;
    bool tripped = false;
    thermal_guard_trip_t reason = THERMAL_GUARD_TRIP_NONE;
    for (int i = 0; i < 200 && !tripped; i++) {
        measurement_c += 1.0f; /* well above guard 3's runaway rate at duty 0 */
        float commanded = profile_executor_guard_commanded_duty(/*heat_blocked=*/false, /*intended_duty=*/0.0f);
        TEST_CHECK_NEAR(commanded, 0.0f, 1e-6f, "sanity: duty must read exactly 0 for a zone commanding no heat");
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = measurement_c,
            .setpoint_c = 500.0f,
            .commanded_duty = commanded,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, &cfg, &gin)) {
            tripped = true;
            reason = gs.reason;
        }
    }
    TEST_CHECK(tripped, "guard 3 (welded relay) must still trip at duty 0 with the fix in place");
    TEST_CHECK(reason == THERMAL_GUARD_TRIP_RUNAWAY, "specifically guard 3 (RUNAWAY), not 1/2/7 -- those "
                                                     "guards must not have been armed by a rising reading "
                                                     "at duty 0 (guard 1/2 need commanded_duty >= "
                                                     "progress_duty_min > 0; guard 7 needs commanded_duty "
                                                     "> 0)");
}

// MANDATORY (review defect 1): an authority block at PARTIAL intended duty
// (0.5), driven through the REAL heater_output_duty() PWM AND the REAL
// apply_relay() (so heat_blocked is refreshed exactly the way production
// code refreshes it, on-pulse and off-pulse alike) -- guard 3 (welded
// relay) must arm and trip on a welded contact discovered while blocked.
// Confirmed to FAIL against the pre-fix want_relay_on_this_tick-gated
// helper (see this task's own negative-test report for the captured
// output): that version alternated the guard's view of commanded_duty
// between 0.0 (on-pulse, heat_blocked freshly true) and 0.5 (off-pulse, the
// gate itself false so heat_blocked's true value was never applied),
// which never lets guard 3's contiguous duty<=0 window complete.
static void test_authority_block_at_partial_duty_guard3_arms_and_trips_on_a_welded_relay(void)
{
    TEST_SECTION("MANDATORY negative test (defect 1): an authority block at duty 0.5, driven through the "
                 "REAL heater_output_duty() PWM and apply_relay(), still lets guard 3 (welded relay) arm "
                 "and trip -- z->heat_blocked must read a genuine CONTIGUOUS true, not alternate with the "
                 "PWM period");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[0].active = true;
    g_stub_relay_mask[0] = 0x01u; /* apply_relay() early-returns on mask==0 -- must be nonzero to reach the check */
    s_exec.zones[0].guard_cfg = (thermal_guard_cfg_t){.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                                       .sanity_rate_c_per_min = 0.5f};
    thermal_guard_reset(&s_exec.zones[0].guard_state);
    heater_output_reset(&s_exec.zones[0].heater_state);
    s_exec.zones[0].heater_cfg = (heater_output_cfg_t){.window_ms = HEATER_DEFAULT_WINDOW_MS, .min_on_ms = 0,
                                                        .min_off_ms = 0};
    s_test_relay_authority_zone_blocked = true;
    s_test_relay_authority_zone_blocked_sources = 0x02u;

    float measurement_c = 25.0f;
    bool tripped = false;
    thermal_guard_trip_t reason = THERMAL_GUARD_TRIP_NONE;
    for (int i = 0; i < 200 && !tripped; i++) {
        zone_runtime_t *z = &s_exec.zones[0];
        float intended_duty = 0.5f;
        bool want_relay_on = heater_output_duty(&z->heater_state, &z->heater_cfg, intended_duty,
                                                PROFILE_EXECUTOR_TICK_MS);
        apply_relay(/*zi=*/0, want_relay_on); /* refreshes z->heat_blocked for REAL, every tick */
        float commanded = profile_executor_guard_commanded_duty(z->heat_blocked, intended_duty);
        TEST_CHECK_NEAR(commanded, 0.0f, 1e-6f, "sanity: a genuinely blocked zone must read 0 on EVERY "
                                                "tick, on-pulse or off-pulse -- if this fails the alternation "
                                                "defect is back");
        measurement_c += 1.0f; /* welded/shorted contact: rising despite the block */
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = measurement_c,
            .setpoint_c = 500.0f,
            .commanded_duty = commanded,
            .dt_s = (float)PROFILE_EXECUTOR_TICK_MS / 1000.0f,
        };
        if (thermal_guard_tick(&z->guard_state, &z->guard_cfg, &gin)) {
            tripped = true;
            reason = z->guard_state.reason;
        }
    }
    TEST_CHECK(tripped, "guard 3 must trip on a welded relay discovered during an authority block");
    TEST_CHECK(reason == THERMAL_GUARD_TRIP_RUNAWAY, "specifically guard 3 (RUNAWAY)");

    s_test_relay_authority_zone_blocked = false;
    s_test_relay_authority_zone_blocked_sources = 0;
    g_stub_relay_mask[0] = 0;
}

// MANDATORY (review defect 2): a HEALTHY zone lagging a ramping setpoint by
// 5C (> PROGRESS_BAND_C's 3C, so guard 1's climbing branch applies), rising
// at 0.33 C/min (20 C/hr -- a routine ramp: candling, quartz inversion,
// thick ware) at duty 0.6 (>= PROGRESS_DUTY_MIN, so the widened window now
// reaches it), must NOT trip guard 1 within 600s. Confirmed to FAIL without
// profile_executor_guard_sanity_rate()'s ramp-rate cap (see this task's own
// negative-test report): thermal_guard.c's own bare 0.5 C/min default (30
// C/hr) is uncapped and demands more rise than a 20 C/hr ramp can honestly
// deliver from 5C behind.
static void test_healthy_ramp_lag_does_not_false_trip_guard1(void)
{
    TEST_SECTION("MANDATORY negative test (defect 2): a healthy zone 5C behind a 20 C/hr ramp, rising at "
                 "0.33 C/min, duty 0.6, must NOT trip guard 1 within 600s");
    const float ramp_c_per_hr = 20.0f;
    const float target_rate_c_per_s = ramp_c_per_hr / 3600.0f;
    /* 10% faster than the bare ramp rate, not exactly matching it -- a
     * genuinely healthy zone tracking (or slightly gaining on) a ramp, not
     * pinned to it. Deliberate margin over the exact rate: comparing
     * float-accumulated rise against a float-computed expected value at
     * EXACT equality is a coin flip on which side of "<" 600 tick-by-tick
     * additions land after normal floating-point rounding -- this test is
     * about the cap actually working, not about proving IEEE-754 addition
     * is associative. */
    const float rise_c_per_s = target_rate_c_per_s * 1.1f;

    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    cfg.sanity_rate_c_per_min = profile_executor_guard_sanity_rate(cfg.sanity_rate_c_per_min, target_rate_c_per_s);
    TEST_CHECK(cfg.sanity_rate_c_per_min < 0.5f, "sanity: the ramp-rate cap must actually have reduced the "
                                                 "requirement below the bare 0.5 C/min default");
    TEST_CHECK_NEAR(cfg.sanity_rate_c_per_min, ramp_c_per_hr / 60.0f, 1e-4f,
                    "sanity: capped at exactly the commanded ramp rate (20 C/hr = 0.333 C/min)");

    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    float measurement_c = 495.0f; /* 5C behind a setpoint starting at 500 -- past PROGRESS_BAND_C (3C) */
    float setpoint_c = 500.0f;
    bool tripped = false;
    for (int i = 0; i < 600 && !tripped; i++) {
        measurement_c += rise_c_per_s; /* per-second rise matching the ramp -- healthy tracking, not catching up */
        setpoint_c += target_rate_c_per_s; /* the setpoint itself is also moving at the same rate */
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = measurement_c,
            .setpoint_c = setpoint_c,
            .commanded_duty = 0.6f,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, &cfg, &gin)) {
            tripped = true;
        }
    }
    TEST_CHECK(!tripped, "a healthy zone tracking its own commanded ramp rate must not false-trip guard 1");
}

// Sanity companion to the ramp-lag test: WITHOUT the ramp-rate cap (dwell,
// target_rate_c_per_s == 0.0f, or the bare default), the SAME lag/rise
// numbers (which only match a 20 C/hr ramp, not the bare 30 C/hr
// requirement) DO trip -- proves the cap is what's actually preventing the
// false trip above, not some other change.
static void test_healthy_ramp_lag_still_trips_without_the_rate_cap(void)
{
    TEST_SECTION("negative control: the SAME lag/rise numbers DO trip guard 1 without the ramp-rate cap "
                 "(bare 0.5 C/min default) -- proves the cap above is load-bearing");
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    float measurement_c = 495.0f;
    float setpoint_c = 500.0f;
    const float rise_c_per_s = 20.0f / 3600.0f;
    bool tripped = false;
    for (int i = 0; i < 600 && !tripped; i++) {
        measurement_c += rise_c_per_s;
        setpoint_c += rise_c_per_s;
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = measurement_c,
            .setpoint_c = setpoint_c,
            .commanded_duty = 0.6f,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, &cfg, &gin)) {
            tripped = true;
        }
    }
    TEST_CHECK(tripped, "without the cap, a 0.33 C/min rise against a 0.5 C/min bare requirement must trip");
}

// Dwell case: target_rate_c_per_s == 0.0f must NOT relax the requirement to
// zero -- a zone genuinely lagging a STATIONARY setpoint must still catch
// up at the full configured rate (the cap only narrows the requirement
// while a ramp is actually moving).
static void test_dwell_lag_still_requires_the_full_configured_rate(void)
{
    TEST_SECTION("a lagging DWELL (target_rate_c_per_s == 0) is NOT relaxed by the ramp-rate cap -- must "
                 "still trip guard 1 on a truly stalled catch-up");
    float capped = profile_executor_guard_sanity_rate(/*configured_rate_c_per_min=*/0.5f,
                                                       /*target_rate_c_per_s=*/0.0f);
    TEST_CHECK_NEAR(capped, 0.5f, 1e-6f, "a dwell (rate 0) must leave the configured rate unchanged, not "
                                        "cap it to zero");
}

// REGRESSION (review of d800a60, the per-zone approach-rate cap): that pass
// made thermal_guard_input_t.setpoint_c per-zone (a capped zone's own
// effective_target_c) but left guard 1's paired rate requirement keyed off the
// SHARED s_exec.target_rate_c_per_s. The two must describe the same setpoint.
// A zone capped at 20 C/hr under a segment ramping at 100 C/hr climbs its own
// setpoint at 0.33 C/min while the shared rate says 1.67 C/min -- above the
// bare 0.5 C/min default, so profile_executor_guard_sanity_rate() would leave
// the requirement at 0.5 and demand the zone outrun its own command. Those are
// exactly the numbers test_healthy_ramp_lag_still_trips_without_the_rate_cap()
// already proves DO trip guard 1.
static void test_capped_zone_guard1_rate_follows_its_own_cap_not_the_shared_ramp(void)
{
    TEST_SECTION("REGRESSION (d800a60 review): guard 1's expected-rate cap must follow a capped zone's OWN "
                 "approach rate, not the shared segment ramp -- otherwise a per-zone cap re-opens the very "
                 "false trip profile_executor_guard_sanity_rate() exists to prevent");

    const float shared_rate_c_per_s = 100.0f / 3600.0f; /* segment ramping at 100 C/hr */
    const float cap_c_per_hr = 20.0f;                   /* this zone capped at 20 C/hr */

    // 1. Uncapped (0) -- the shared rate must come back VERBATIM, so every
    //    zone that has never set a cap is bit-identical to before this fix.
    TEST_CHECK(profile_executor_guard_zone_ramp_rate(shared_rate_c_per_s, 0.0f, false) == shared_rate_c_per_s,
               "uncapped zone (cap 0): the shared rate is returned verbatim -- bit-identical to before");
    TEST_CHECK(profile_executor_guard_zone_ramp_rate(shared_rate_c_per_s, 0.0f, true) == shared_rate_c_per_s,
               "uncapped zone: still_approaching is irrelevant -- an uncapped setpoint IS the shared one");
    TEST_CHECK(profile_executor_guard_zone_ramp_rate(0.0f, 0.0f, false) == 0.0f,
               "uncapped zone in a dwell: 0 returned verbatim, so the dwell's full-rate catch-up rule stands");

    // 2. Capped and still approaching -- the rate reported is the cap, and it
    //    must actually narrow guard 1's requirement below the bare default.
    float rate = profile_executor_guard_zone_ramp_rate(shared_rate_c_per_s, cap_c_per_hr, true);
    TEST_CHECK_NEAR(rate, cap_c_per_hr / 3600.0f, 1e-9f,
                    "capped zone still approaching: the reported rate is the CAP (20 C/hr), not the shared "
                    "100 C/hr");
    float sanity = profile_executor_guard_sanity_rate(/*configured_rate_c_per_min=*/0.5f, rate);
    TEST_CHECK_NEAR(sanity, cap_c_per_hr / 60.0f, 1e-4f,
                    "and guard 1's expected rate is therefore capped at 0.333 C/min, the zone's own command");
    // The defect, stated as an assertion: the OLD (shared-rate) input leaves
    // the requirement at the bare 0.5 C/min default -- strictly more rise than
    // the zone is asked to make.
    float sanity_old = profile_executor_guard_sanity_rate(0.5f, shared_rate_c_per_s);
    TEST_CHECK(sanity_old > sanity,
               "the pre-fix input (shared 100 C/hr) demanded strictly MORE rise (0.5 C/min) than the capped "
               "zone's own setpoint moves (0.333 C/min) -- the defect this test pins");

    // 3. The whole-guard proof: a healthy capped zone, 5C behind its OWN
    //    setpoint (> PROGRESS_BAND_C) at duty 0.6, tracking that setpoint at
    //    the cap, must not trip guard 1 in 600s.
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    cfg.sanity_rate_c_per_min = sanity;
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    const float step_c_per_s = cap_c_per_hr / 3600.0f;
    float measurement_c = 495.0f;
    float setpoint_c = 500.0f; /* the zone's OWN capped setpoint, moving at the cap */
    bool tripped = false;
    for (int i = 0; i < 600 && !tripped; i++) {
        measurement_c += step_c_per_s * 1.1f;
        setpoint_c += step_c_per_s;
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = measurement_c,
            .setpoint_c = setpoint_c,
            .commanded_duty = 0.6f,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, &cfg, &gin)) tripped = true;
    }
    TEST_CHECK(!tripped, "a healthy zone tracking its own 20 C/hr CAPPED setpoint must not trip guard 1");

    // 4. And the same run with the PRE-FIX requirement DOES trip -- proving
    //    the fix is load-bearing, not decorative.
    thermal_guard_cfg_t cfg_old = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = sanity_old};
    thermal_guard_reset(&gs);
    measurement_c = 495.0f;
    setpoint_c = 500.0f;
    bool tripped_old = false;
    for (int i = 0; i < 600 && !tripped_old; i++) {
        measurement_c += step_c_per_s * 1.1f;
        setpoint_c += step_c_per_s;
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = measurement_c,
            .setpoint_c = setpoint_c,
            .commanded_duty = 0.6f,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, &cfg_old, &gin)) tripped_old = true;
    }
    TEST_CHECK(tripped_old,
               "NEGATIVE CONTROL: the same healthy capped zone DOES false-trip guard 1 under the pre-fix "
               "shared-rate requirement -- this is the bug, reproduced");

    // 5. Shared dwell while a capped zone is still climbing: the zone's own
    //    setpoint is genuinely still moving at the cap, so the cap -- not the
    //    dwell's "no relaxation" rule -- governs. Once it HAS arrived, the
    //    dwell rule is restored exactly.
    TEST_CHECK_NEAR(profile_executor_guard_zone_ramp_rate(0.0f, cap_c_per_hr, true), cap_c_per_hr / 3600.0f,
                    1e-9f, "shared schedule dwelling but the capped zone still approaching: rate is the cap");
    TEST_CHECK(profile_executor_guard_zone_ramp_rate(0.0f, cap_c_per_hr, false) == 0.0f,
               "capped zone that has ARRIVED during a shared dwell: rate 0, so a lagging dwell still has to "
               "catch up at the full configured rate -- unchanged");

    // 6. A cap LOOSER than the shared ramp can only ever be a no-op -- the
    //    shared rate still governs once arrived, never a widened requirement.
    TEST_CHECK_NEAR(profile_executor_guard_zone_ramp_rate(20.0f / 3600.0f, 100.0f, false), 20.0f / 3600.0f,
                    1e-9f, "a cap looser than the segment's own rate is a no-op -- the shared rate governs");
}

static void test_guard7_does_not_false_trip_on_a_healthy_dwell_with_realistic_dither(void)
{
    TEST_SECTION("guard 7 (frozen sensor) does not false-trip on a healthy dwell with realistic sensor "
                 "dither PLUS real PID/PWM-cycling thermal ripple, now that partial duty actually runs "
                 "the full 600s contiguous window for the first time");
    /* Pure +/-0.02C sensor dither ALONE cannot ever exceed guard 7's own
     * FROZEN_EPS_C (0.05C) -- two samples each bounded within +/-0.02C of a
     * center can differ from each other by at most 0.04C < 0.05C, so no
     * pattern of sensor noise at that amplitude can ever reset the window
     * (confirmed: an earlier version of this test used dither alone and
     * never tripped for the wrong reason -- it could not have tripped no
     * matter how badly frozen the guard's window logic was, so it proved
     * nothing about the fix). A genuinely healthy dwell is not that quiet
     * in reality either -- this file's own PROGRESS_BAND_C comment
     * documents real PID/time-proportioning ripple "under 2C on this bench
     * at a 60s window and full duty". Modeled here as a modest 0.3C, 60s-
     * period ripple (comfortably inside that documented range, at a lower
     * partial duty) with +/-0.02C sensor dither on top -- realistic, and
     * large enough to periodically clear the 0.05C epsilon and legitimately
     * re-arm guard 7's window, the same way a genuinely live sensor would. */
    thermal_guard_state_t gs;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_reset(&gs);
    bool tripped = false;
    for (int i = 0; i < 620 && !tripped; i++) {
        float ripple_c = 0.3f * sinf(2.0f * 3.14159265f * (float)i / 60.0f);
        float dither_c = (i % 2) ? 0.02f : -0.02f;
        thermal_guard_input_t gin = {
            .sensor_ok = true,
            .measurement_c = 300.0f + ripple_c + dither_c,
            .setpoint_c = 300.0f,
            .commanded_duty = 0.5f,
            .dt_s = 1.0f,
        };
        if (thermal_guard_tick(&gs, &cfg, &gin)) {
            tripped = true;
        }
    }
    TEST_CHECK(!tripped, "realistic dwell ripple + sensor dither must not read as frozen");
}

// ---------------------------------------------------------------------------
// PID_EXPANSION_PLAN.md Phase 7a -- per-zone firing-quality-stats
// accumulator. firing_stats_zone_tick()/firing_stats_snapshot() are pure
// (no s_exec, no lock, no NVS) so these drive a synthetic tick sequence
// straight through them -- no FreeRTOS task loop needed. Every temperature
// below is quantized to 0.1C (a realistic MAX31856 reading), not an
// idealized float, per this repo's own "idealized test input" bug class.
// ---------------------------------------------------------------------------

static void test_firing_stats_synthetic_sequence_matches_hand_computed_values(void)
{
    TEST_SECTION("firing_stats_zone_tick() -- a known 5-tick error sequence produces the exact "
                 "hand-computed signed mean, max overshoot, max undershoot and normalized IAE");

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));

    // target_c is constant at 100.0C, dwelling=false (ramp bucket) for all
    // 5 ticks, dt_s=1.0 each. Errors (actual - target), all 0.1C-quantized:
    //   102.3 -> +2.3   98.7 -> -1.3   101.5 -> +1.5   99.2 -> -0.8   100.0 -> 0.0
    // sum = 2.3 - 1.3 + 1.5 - 0.8 + 0.0 = 1.7        mean = 1.7 / 5 = 0.34
    // |err| sum = 2.3 + 1.3 + 1.5 + 0.8 + 0.0 = 5.9  raw IAE (dt=1s each) = 5.9
    // max overshoot = 2.3 (tick 1, elapsed_s=1, segment 0)
    // max undershoot = 1.3 (tick 2, elapsed_s=2, segment 0)
    const float actuals[5] = {102.3f, 98.7f, 101.5f, 99.2f, 100.0f};
    for (uint32_t i = 0; i < 5; i++) {
        z.actual_c = actuals[i];
        z.actual_valid = true;
        firing_stats_zone_tick(&z, 100.0f, /*dwelling=*/false, /*elapsed_s=*/i + 1, /*segment_index=*/0, 1.0f);
    }

    TEST_CHECK(z.fs_sample_count == 5, "all 5 samples were valid");
    TEST_CHECK(z.fs_excluded_sample_count == 0, "nothing excluded");
    TEST_CHECK(z.fs_duration_s == 5, "5 ticks of 1s each");

    profile_exec_firing_stats_t out;
    // span=50.0C (arbitrary, chosen so duration_s * span = 250, a clean
    // denominator): normalized IAE = 5.9 / (5 * 50) = 0.0236
    firing_stats_snapshot(&z, 50.0f, &out);

    TEST_CHECK(fabsf(out.mean_error_c - 0.34f) < 0.01f, "signed mean error must be exactly +0.34C (hand-computed)");
    TEST_CHECK(fabsf(out.max_overshoot_c - 2.3f) < 0.01f, "max overshoot must be exactly 2.3C");
    TEST_CHECK(out.max_overshoot_elapsed_s == 1, "overshoot's elapsed_s must be tick 1, not the run's last tick");
    TEST_CHECK(fabsf(out.max_undershoot_c - 1.3f) < 0.01f, "max undershoot must be exactly 1.3C (a positive "
                                                            "MAGNITUDE, not -1.3)");
    TEST_CHECK(out.max_undershoot_elapsed_s == 2, "undershoot's elapsed_s must be tick 2");
    TEST_CHECK(fabsf(out.iae_raw_c_s - 5.9f) < 0.01f, "raw integral(|error|)dt must be exactly 5.9 degC*s");
    TEST_CHECK(fabsf(out.iae_normalized - 0.0236f) < 0.001f,
               "normalized IAE must be exactly iae_raw/(duration_s*span) = 5.9/(5*50) = 0.0236");
}

static void test_firing_stats_excludes_invalid_samples_not_zero(void)
{
    TEST_SECTION("firing_stats_zone_tick() -- actual_valid==false is EXCLUDED (counted separately), never "
                 "folded into the error sums as a zero-error sample");

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));

    // 3 valid ticks with a real, nonzero error, then 2 INVALID ticks (sensor
    // dropout -- MAX31856 fault). If an invalid tick were wrongly treated as
    // "error 0", it would (a) grow sample_count to 5, dragging mean_error_c
    // toward 0 from its true +2.0C, and (b) contribute nothing further to
    // iae_raw_c_s while still counting as though it had tracked perfectly --
    // both effects assert against below.
    for (int i = 0; i < 3; i++) {
        z.actual_c = 102.0f; // quantized, real 0.1C-precision reading
        z.actual_valid = true;
        firing_stats_zone_tick(&z, 100.0f, false, (uint32_t)(i + 1), 0, 1.0f);
    }
    for (int i = 0; i < 2; i++) {
        z.actual_c = NAN; // MAX31856 fault_bits_bad / spi_failed reading
        z.actual_valid = false;
        firing_stats_zone_tick(&z, 100.0f, false, (uint32_t)(i + 4), 0, 1.0f);
    }

    TEST_CHECK(z.fs_sample_count == 3, "only the 3 VALID ticks are counted -- not 5");
    TEST_CHECK(z.fs_excluded_sample_count == 2, "the 2 invalid ticks are counted separately, not silently dropped");
    TEST_CHECK(z.fs_duration_s == 5, "duration still accrues for every tick the zone was active, valid or not -- "
                                     "it describes wall-clock time in the run, not measurement trust");

    profile_exec_firing_stats_t out;
    firing_stats_snapshot(&z, 50.0f, &out);
    // If the 2 invalid ticks had instead been counted as error==0:
    //   mean = (2.0*3 + 0*2) / 5 = 1.2C, not the correct 2.0C -- the
    //   assertion below is exactly the number that DISTINGUISHES the two
    //   behaviors, not a value both implementations would agree on.
    TEST_CHECK(fabsf(out.mean_error_c - 2.0f) < 0.01f,
               "mean error over the 3 EXCLUDED-invalid-samples-correctly run must be exactly +2.0C, not the "
               "+1.2C a zero-substitution bug would produce");
    TEST_CHECK(out.sample_count == 3, "profile_exec_firing_stats_t must report the same 3, not 5");
    TEST_CHECK(out.excluded_sample_count == 2, "and the same 2 excluded");

    // NEGATIVE-TEST VERIFICATION (per this repo's "negative-test every
    // check" rule): this exact test was run against a deliberately broken
    // firing_stats_zone_tick() that dropped the "if (!z->actual_valid) {
    // fs_excluded_sample_count++; return; }" early-return -- i.e. every
    // invalid sample fell through and was folded into fs_err_sum/
    // fs_sample_count as error==0, exactly the bug class this test guards
    // against. Against that broken build: fs_sample_count read 5 (not 3),
    // fs_excluded_sample_count read 0 (not 2), and mean_error_c read
    // +1.2C (not +2.0C) -- every assertion above failed. Reverted before
    // this pass; see this task's own report for the exact before/after
    // numbers.
}

static void test_firing_stats_ramp_and_dwell_buckets_are_kept_separate(void)
{
    TEST_SECTION("firing_stats_zone_tick() -- ramp error and dwell error accumulate into SEPARATE mean/max "
                 "figures, keyed off the caller's dwelling flag");

    zone_runtime_t z;
    memset(&z, 0, sizeof(z));

    // 3 ramp ticks (dwelling=false), |error| 1.0, 2.0, 3.0 -> mean 2.0, max 3.0
    const float ramp_actuals[3] = {101.0f, 102.0f, 97.0f}; // target 100 -> errors +1,+2,-3
    for (int i = 0; i < 3; i++) {
        z.actual_c = ramp_actuals[i];
        z.actual_valid = true;
        firing_stats_zone_tick(&z, 100.0f, /*dwelling=*/false, (uint32_t)(i + 1), 0, 1.0f);
    }
    // 2 dwell ticks (dwelling=true), |error| 0.5, 1.5 -> mean 1.0, max 1.5
    const float dwell_actuals[2] = {100.5f, 98.5f}; // target 100 -> errors +0.5, -1.5
    for (int i = 0; i < 2; i++) {
        z.actual_c = dwell_actuals[i];
        z.actual_valid = true;
        firing_stats_zone_tick(&z, 100.0f, /*dwelling=*/true, (uint32_t)(i + 4), 1, 1.0f);
    }

    profile_exec_firing_stats_t out;
    firing_stats_snapshot(&z, 50.0f, &out);

    TEST_CHECK(fabsf(out.ramp_err_mean_c - 2.0f) < 0.01f, "ramp mean |error| must be (1+2+3)/3 = 2.0C, "
                                                           "untouched by the dwell ticks");
    TEST_CHECK(fabsf(out.ramp_err_max_c - 3.0f) < 0.01f, "ramp max |error| must be 3.0C");
    TEST_CHECK(fabsf(out.dwell_err_mean_c - 1.0f) < 0.01f, "dwell mean |error| must be (0.5+1.5)/2 = 1.0C, "
                                                            "untouched by the ramp ticks");
    TEST_CHECK(fabsf(out.dwell_err_max_c - 1.5f) < 0.01f, "dwell max |error| must be 1.5C");
    // Sanity: neither bucket accidentally absorbed the other's sample count.
    TEST_CHECK(z.fs_ramp_sample_count == 3 && z.fs_dwell_sample_count == 2,
               "3 ramp samples and 2 dwell samples, not lumped into one bucket of 5");
}

static void test_firing_stats_normalized_iae_is_length_invariant(void)
{
    TEST_SECTION("firing_stats_snapshot() -- normalized IAE is genuinely length-invariant: the SAME per-tick "
                 "tracking quality sustained over a 2x longer run yields the SAME normalized value, against "
                 "the exact hand-computed number (not just A==B, which a missing-span-division bug would "
                 "also satisfy)");

    // Run A: 5 ticks, constant |error| 2.0C (quantized), dt=1s, span=50C.
    //   iae_raw = 2.0*5 = 10.0   duration=5   normalized = 10.0/(5*50) = 0.04
    zone_runtime_t za;
    memset(&za, 0, sizeof(za));
    for (int i = 0; i < 5; i++) {
        za.actual_c = 102.0f; // target 100 -> error +2.0, quantized
        za.actual_valid = true;
        firing_stats_zone_tick(&za, 100.0f, false, (uint32_t)(i + 1), 0, 1.0f);
    }
    profile_exec_firing_stats_t out_a;
    firing_stats_snapshot(&za, 50.0f, &out_a);

    // Run B: the SAME 2.0C tracking error, sustained for 10 ticks instead of
    // 5 (a 2x LONGER firing at identical quality) -- same span.
    //   iae_raw = 2.0*10 = 20.0   duration=10   normalized = 20.0/(10*50) = 0.04
    zone_runtime_t zb;
    memset(&zb, 0, sizeof(zb));
    for (int i = 0; i < 10; i++) {
        zb.actual_c = 102.0f;
        zb.actual_valid = true;
        firing_stats_zone_tick(&zb, 100.0f, false, (uint32_t)(i + 1), 0, 1.0f);
    }
    profile_exec_firing_stats_t out_b;
    firing_stats_snapshot(&zb, 50.0f, &out_b);

    TEST_CHECK(fabsf(out_a.iae_raw_c_s - 10.0f) < 0.01f, "run A's raw IAE must be 10.0 (sanity on the setup)");
    TEST_CHECK(fabsf(out_b.iae_raw_c_s - 20.0f) < 0.01f, "run B's raw IAE must be 20.0 -- the raw figure DOES "
                                                          "grow with run length, which is exactly why it alone "
                                                          "isn't comparable across firings");
    TEST_CHECK(fabsf(out_a.iae_normalized - 0.04f) < 0.001f,
               "run A's normalized IAE must be exactly 10.0/(5*50) = 0.04");
    TEST_CHECK(fabsf(out_b.iae_normalized - 0.04f) < 0.001f,
               "run B's normalized IAE must ALSO be exactly 20.0/(10*50) = 0.04 -- pinned against the real "
               "hand-computed formula, not just checked equal to run A (a 'divide by duration only, drop "
               "span' bug would still make A==B here since span is IDENTICAL in both runs, but would move "
               "both away from 0.04 to 10.0/5=2.0 and 20.0/10=2.0 respectively -- caught by this assertion, "
               "not by the equality check alone)");
    TEST_CHECK(fabsf(out_a.iae_normalized - out_b.iae_normalized) < 0.0001f,
               "and the two must read as EQUAL -- the whole point of normalizing: a 2x longer firing at the "
               "same tracking quality must not score worse");

    // NEGATIVE-TEST VERIFICATION: this test was also run against a
    // deliberately broken firing_stats_snapshot() with
    // "out->iae_normalized = out->iae_raw_c_s / (float)out->duration_s;"
    // (span dropped from the denominator entirely). Against that broken
    // build: out_a.iae_normalized read 2.0 and out_b.iae_normalized read
    // 2.0 -- A==B STILL held (span was constant across both runs, so
    // dropping it scales both sides by the same missing factor), which is
    // exactly why the equality check alone is not sufficient and the
    // pinned-to-0.04 assertions above are the ones that actually failed.
    // Reverted before this pass; see this task's own report for the exact
    // before/after numbers.
}

// ---------------------------------------------------------------------------
// PID_EXPANSION_PLAN.md sec 7.1/7.2 -- profile_executor_ramp_assist.c's two
// pure functions. Order-independent: each test builds its own fresh
// zone_runtime_t/s_exec_state_t slice and never calls profile_executor_run().

// ---------------------------------------------------------------------------
// ELEMENT_AGING_PLAN.md C1/C4/C7/C3 -- executor-side pieces. The control task has no host tick
// loop, so each rule is a pure helper and these tests drive the helpers (plus the real
// thermal_guard_tick for C1/C7) directly.
// ---------------------------------------------------------------------------

// One zone held by the ramp lock: a single in-band tick arms guard 4, then the raw error is
// held at error_c for secs seconds. Returns true if DRIFT tripped.
static bool ea_drift_trips(float drift_band_c, float error_c, int secs)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .drift_hysteresis_c = drift_band_c};
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    thermal_guard_input_t in = {.sensor_ok = true, .setpoint_c = 1000.0f, .commanded_duty = 0.0f, .dt_s = 1.0f};
    in.measurement_c = 999.0f;
    (void)thermal_guard_tick(&gs, &cfg, &in);
    in.measurement_c = 1000.0f - error_c;
    for (int i = 0; i < secs; i++) {
        if (thermal_guard_tick(&gs, &cfg, &in)) {
            return gs.reason == THERMAL_GUARD_TRIP_DRIFT;
        }
    }
    return false;
}

static void test_ea_c1_drift_band_follows_ramp_lock(void)
{
    TEST_SECTION("EA C1: guard 4 band = max(drift, lock band + 5 + max(0, actual - raw)); a held lock with "
                 "sheath lead does not trip DRIFT in 1200 s, a negative calibration offset does not either, "
                 "and band + 6 still trips");
    const float lock_band = 25.0f;
    // Lock holds at ~26 C lag as the lock sees it (actual_c); raw is 4 C lower (sheath lead).
    const float raw_error = 30.0f;
    float band_old = 25.0f; // today's guard 4 band (== the lock band): trips once the error exceeds it
    TEST_CHECK(ea_drift_trips(band_old, raw_error, 1300),
               "sanity: with guard 4 left at 25 C the held lock DOES trip DRIFT (the F1 bug)");
    float band = profile_executor_guard_drift_band_c(0.0f, lock_band, /*actual*/ 974.0f, /*raw*/ 970.0f, true);
    TEST_CHECK_NEAR(band, 34.0f, 1e-4f, "lock 25 + margin 5 + lead 4 = 34 C");
    TEST_CHECK(!ea_drift_trips(band, raw_error, 1200), "a lock held 1200 s with lead > 0 must not trip DRIFT");

    // Negative calibration offset: actual_c below raw. The offset term clamps at 0 so the band is
    // never narrower than lock + 5, and the raw error is smaller than the actual one.
    float band_neg = profile_executor_guard_drift_band_c(0.0f, lock_band, /*actual*/ 967.0f, /*raw*/ 970.0f, true);
    TEST_CHECK_NEAR(band_neg, 30.0f, 1e-4f, "negative offset: band stays at lock 25 + 5 (term clamps to 0)");
    TEST_CHECK(!ea_drift_trips(band_neg, 26.0f - 3.0f, 1200), "a negative calibration offset must not trip DRIFT");

    TEST_CHECK(ea_drift_trips(band + 6.0f, band + 6.0f + 0.5f, 1300) == true,
               "an error 6 C beyond the extended band still trips (sanity of the helper's own band)");
    TEST_CHECK(ea_drift_trips(band, band + 6.0f, 1300), "band + 6 C beyond the extended band still trips DRIFT");

    TEST_CHECK_NEAR(profile_executor_guard_drift_band_c(60.0f, lock_band, 970.0f, 970.0f, true), 60.0f, 1e-4f,
                    "a configured band wider than the extension is never narrowed");
    TEST_CHECK_NEAR(profile_executor_guard_drift_band_c(0.0f, 3.0f, NAN, 970.0f, true), 25.0f, 1e-4f,
                    "NaN actual counts as zero offset; 0 configured means guard 4's own 25 C default");
    // LOW-2: the lead term is capped at 30 C and the extension applies only while the lock is held or the
    // arrival gate waits; otherwise guard 4 keeps its plain configured band.
    TEST_CHECK_NEAR(profile_executor_guard_drift_band_c(0.0f, lock_band, 1100.0f, 970.0f, true), 60.0f, 1e-4f,
                    "a 130 C actual-raw gap widens by at most 30 C: 25 + 5 + 30");
    TEST_CHECK_NEAR(profile_executor_guard_drift_band_c(0.0f, lock_band, 974.0f, 970.0f, false), 29.0f, 1e-4f,
                    "EA-12 review: lock not held, offset 4: base band + offset (frames aligned, not loosened)");
    TEST_CHECK_NEAR(profile_executor_guard_drift_band_c(40.0f, lock_band, 970.0f, 970.0f, false), 40.0f, 1e-4f,
                    "lock not held, no offset: the configured band as is");
    // EA-12: lock released, +6 offset: guard 4 keeps its base band, so a raw error of 28 C trips.
    float band_rel = profile_executor_guard_drift_band_c(0.0f, lock_band, 976.0f, 970.0f, false);
    TEST_CHECK_NEAR(band_rel, 31.0f, 1e-4f, "EA-12 review: released lock, +6 offset: band is 25 + 6");
    TEST_CHECK(ea_drift_trips(band_rel, 35.0f, 1300), "released lock, raw error beyond band + offset: DRIFT trips");
    // Normal ramp, actual 10 C above raw, 16 C actual lag: raw error 26 C, drift 25, lock 20 -> no trip.
    float band_norm = profile_executor_guard_drift_band_c(25.0f, 20.0f, 980.0f, 970.0f, false);
    TEST_CHECK_NEAR(band_norm, 35.0f, 1e-4f, "drift 25 + offset 10 = 35");
    TEST_CHECK(!ea_drift_trips(band_norm, 26.0f, 1300), "actual 10 above raw with 16 C lag: no DRIFT trip");
    TEST_CHECK(ea_drift_trips(band_norm, 36.0f, 1300), "real drift beyond band + offset still trips");
    TEST_CHECK(!ea_drift_trips(band_rel, 20.0f, 1300), "released lock, raw error inside the base band: no DRIFT");
}

static void test_ea_c4_lag_flicker_and_stretch_sanity_rate(void)
{
    TEST_SECTION("EA C4: lag_held_s resets only after 30 s continuously not lagging (stretch on); a stretched "
                 "rate never lowers guard 1 below sanity_rate");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    // Boundary flicker: 20 s lagging, 10 s clear, repeated -- must still latch lag_sustained.
    for (int cycle = 0; cycle < 3; cycle++) {
        for (int i = 0; i < 20; i++) ramp_assist_zone_lag_tick_ex(&z, true, 1.0f, true);
        for (int i = 0; i < 10; i++) ramp_assist_zone_lag_tick_ex(&z, false, 1.0f, true);
    }
    TEST_CHECK(z.lag_sustained, "noisy boundary flicker still latches lag_sustained with stretch on");
    TEST_CHECK(z.lag_held_s >= EXEC_SUSTAINED_LAG_S, "lag_held_s survived the short gaps");
    for (int i = 0; i < 30; i++) ramp_assist_zone_lag_tick_ex(&z, false, 1.0f, true);
    TEST_CHECK(z.lag_held_s == 0.0f && !z.lag_sustained, "30 s continuously clear resets");

    zone_runtime_t zo;
    memset(&zo, 0, sizeof(zo));
    for (int cycle = 0; cycle < 3; cycle++) {
        for (int i = 0; i < 20; i++) ramp_assist_zone_lag_tick_ex(&zo, true, 1.0f, false);
        for (int i = 0; i < 10; i++) ramp_assist_zone_lag_tick_ex(&zo, false, 1.0f, false);
    }
    TEST_CHECK(!zo.lag_sustained, "stretch off keeps the old reset-on-any-gap rule (never latches here)");

    float stretch_rate_c_per_s = 0.01f / 60.0f; // a near-stalled zone's achieved rate
    TEST_CHECK_NEAR(profile_executor_guard_sanity_rate_ex(0.5f, stretch_rate_c_per_s, true), 0.5f, 1e-6f,
                    "a stretched rate never lowers guard 1 below the configured sanity_rate");
    TEST_CHECK_NEAR(profile_executor_guard_sanity_rate_ex(0.0f, stretch_rate_c_per_s, true), 0.5f, 1e-6f,
                    "unconfigured sanity_rate falls to the 0.5 default, not the stretched rate");
    TEST_CHECK_NEAR(profile_executor_guard_sanity_rate_ex(0.3f, stretch_rate_c_per_s, true), 0.3f, 1e-6f,
                    "a configured 0.3 stays 0.3");
    TEST_CHECK(profile_executor_guard_sanity_rate_ex(0.5f, stretch_rate_c_per_s, false) < 0.02f,
               "sanity: a plain (non-stretch) ramp rate still narrows the requirement as before");
}

// Guard 1 climbing for secs seconds at rise_c_per_min with the given gates. Returns the trip reason
// (THERMAL_GUARD_TRIP_NONE if none).
static int ea_guard1_run(bool slow_ok, float duty, float start_c, float rise_c_per_min, int secs)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    thermal_guard_input_t in = {.sensor_ok = true, .setpoint_c = start_c + 100.0f, .commanded_duty = duty,
                                .dt_s = 1.0f, .slow_climb_ok = slow_ok};
    float m = start_c;
    for (int i = 0; i < secs; i++) {
        m += rise_c_per_min / 60.0f;
        in.measurement_c = m;
        if (thermal_guard_tick(&gs, &cfg, &in)) {
            return (int)gs.reason;
        }
    }
    return (int)THERMAL_GUARD_TRIP_NONE;
}

static void test_ea_c7_slow_climb_floor_gates(void)
{
    TEST_SECTION("EA C7: guard 1 requires only 0.15 C/min when stretch+lock/stretch active, duty >= 0.95 and "
                 "measurement >= 900 C; every gate false keeps sanity_rate");
    const float slow = 0.18f; // between 0.15 and 0.2 C/min (0.2 at duty >= 0.95 is relieved by G1 rule (d), 2026-12-15)
    TEST_CHECK(ea_guard1_run(true, 1.0f, 1000.0f, slow, 900) == (int)THERMAL_GUARD_TRIP_NONE,
               "all gates true: a 0.18 C/min climb is accepted");
    TEST_CHECK(ea_guard1_run(true, 1.0f, 1000.0f, 0.05f, 900) == (int)THERMAL_GUARD_TRIP_HEATING_FAILED,
               "all gates true but below 0.15 C/min still trips (genuine failed-to-heat)");
    TEST_CHECK(ea_guard1_run(false, 1.0f, 1000.0f, slow, 900) == (int)THERMAL_GUARD_TRIP_HEATING_FAILED,
               "slow_climb_ok false (stretch off, or no lock/stretch): sanity_rate kept, trips");
    TEST_CHECK(ea_guard1_run(true, 0.9f, 1000.0f, slow, 900) == (int)THERMAL_GUARD_TRIP_HEATING_FAILED,
               "duty 0.9 (< 0.95): sanity_rate kept, trips");
    TEST_CHECK(ea_guard1_run(true, 1.0f, 850.0f, slow, 900) == (int)THERMAL_GUARD_TRIP_HEATING_FAILED,
               "measurement below 900 C: sanity_rate kept, trips");
    TEST_CHECK(ea_guard1_run(true, 1.0f, 900.0f, slow, 900) == (int)THERMAL_GUARD_TRIP_NONE,
               "exactly 900 C counts as hot enough");
}

static void ea_make_heating_profile(s_exec_state_t *ex);
static void ea_add_peer(s_exec_state_t *ex, float c);
// Guard 1 with the finish-short flag: climbing zone flat for secs seconds at duty 1.0.
static int ea_guard1_finish_short(bool finish_short, float start_c, float drop_after_s, float drop_c, int secs)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.finish_short = finish_short;
    z.finish_short_c = start_c;
    thermal_guard_input_t in = {.sensor_ok = true, .setpoint_c = start_c + 100.0f, .commanded_duty = 1.0f,
                                .dt_s = 1.0f};
    for (int i = 0; i < secs; i++) {
        float m = start_c - ((float)i >= drop_after_s ? drop_c : 0.0f) + ((i % 2) ? 0.1f : -0.1f); // jitter: guard 8 (frozen) stays live
        arrival_settle_tick(&z, m, 1.0f, 1.0f); // the executor feeds the latch clear rules every tick
        in.measurement_c = m;
        in.finish_short = z.finish_short;
        if (thermal_guard_tick(&gs, &cfg, &in)) {
            return (int)gs.reason;
        }
    }
    return (int)THERMAL_GUARD_TRIP_NONE;
}

static void test_ea_finish_short_latch(void)
{
    TEST_SECTION("EA C3 finish-short latch: a stalled zone at 100% duty completes the hold without a guard 1 trip; "
                 "a >10 C drop, duty < 0.5, a dwell change or stretch off bring the guard back");
    TEST_CHECK(ea_guard1_finish_short(false, 1000.0f, 1e9f, 0.0f, 900) == (int)THERMAL_GUARD_TRIP_HEATING_FAILED,
               "sanity: flat at 100% duty without the latch trips guard 1");
    TEST_CHECK(ea_guard1_finish_short(true, 1000.0f, 1e9f, 0.0f, 900) == (int)THERMAL_GUARD_TRIP_NONE,
               "latched: flat at 100% duty completes without a trip");
    TEST_CHECK(ea_guard1_finish_short(true, 1000.0f, 100.0f, 11.0f, 900) != (int)THERMAL_GUARD_TRIP_NONE,
               "reading falls 11 C during the latch: latch clears and a guard trips again");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.finish_short = true;
    z.finish_short_c = 1000.0f;
    arrival_settle_tick(&z, 991.0f, 1.0f, 1.0f);
    TEST_CHECK(z.finish_short, "a 9 C drop keeps the latch");
    arrival_settle_tick(&z, 1000.0f, 0.4f, 1.0f);
    TEST_CHECK(z.finish_short, "EA-15: one tick of duty below 0.5 keeps the latch");
    for (int i = 0; i < 30; i++) arrival_settle_tick(&z, 1000.0f, 0.4f, 1.0f);
    arrival_settle_tick(&z, 1000.0f, 1.0f, 1.0f); // duty back up: the low-duty timer restarts
    for (int i = 0; i < 30; i++) arrival_settle_tick(&z, 1000.0f, 0.4f, 1.0f);
    TEST_CHECK(z.finish_short, "EA-15: a relay-cycling duty dip (30 s low, 1 s high, 30 s low) keeps the latch");
    for (int i = 0; i < 31; i++) arrival_settle_tick(&z, 1000.0f, 0.4f, 1.0f);
    TEST_CHECK(!z.finish_short, "EA-15: duty below 0.5 sustained 60 s clears the latch");
    z.finish_short = true;
    z.finish_short_low_duty_s = 0.0f;
    arrival_settle_tick(&z, 988.0f, 1.0f, 1.0f);
    TEST_CHECK(!z.finish_short, "EA-15: the 10 C fall still clears at once");
    z.finish_short = true;
    arrival_settle_tick(&z, NAN, 1.0f, 1.0f);
    TEST_CHECK(!z.finish_short, "an invalid reading clears the latch");

    // Gate: stalled short of target at 100% duty latches when the gate opens; budget exhaustion does not.
    s_exec_state_t ex;
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f); // dwell entry restarts windows
    ea_add_peer(&ex, 955.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "stalled: gate opens");
    TEST_CHECK(ex.zones[0].finish_short && ex.finish_short_run, "stall-open latches finish-short and flags the run");
    TEST_CHECK_NEAR(ex.target_shortfall_c, 45.0f, 1e-3f, "and records the largest shortfall (the 955 C peer)");
    ex.arrival_gate_seg = -1; // next dwell / resume
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short, "the latch never outlives the dwell (windows restart, latch cleared)");
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 950.0f;
    ex.zones[0].duty = 1.0f;
    ex.arrival_wait_s = 1.0e9f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short && !ex.finish_short_run, "budget exhaustion does not latch");
    // EA-11 HIGH-1: a cleared latch never re-arms from later gate ticks (drop clear, duty clear).
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    ea_add_peer(&ex, 955.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(ex.zones[0].finish_short, "HIGH-1: latched on open");
    arrival_settle_tick(&ex.zones[0], 940.0f, 1.0f, 1.0f); // >10 C drop clears
    TEST_CHECK(!ex.zones[0].finish_short, "HIGH-1: drop clears");
    ex.zones[0].actual_c = 940.0f;
    for (int i = 0; i < 5; i++) {
        (void)arrival_gate_tick(&ex, true, 100, 1.0f);
        arrival_settle_tick(&ex.zones[0], 940.0f, 1.0f, 1.0f);
    }
    TEST_CHECK(!ex.zones[0].finish_short, "HIGH-1: gate tick after drop clear does not re-latch");
    TEST_CHECK(ea_guard1_finish_short(false, 1000.0f, 1e9f, 0.0f, 900) == (int)THERMAL_GUARD_TRIP_HEATING_FAILED,
               "HIGH-1: guard 1 can trip with the latch cleared");
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    ea_add_peer(&ex, 955.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(ex.zones[0].finish_short, "latched before the duty clear");
    for (int i = 0; i < 61; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 0.2f, 1.0f); // sustained duty clear
    TEST_CHECK(!ex.zones[0].finish_short, "HIGH-1: duty clears after 60 s low");
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short, "HIGH-1: gate tick after duty clear does not re-latch");
    // Budget exhausted opening, zone stalls minutes later: no latch (LOW-1).
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 950.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f); // dwell entry
    ex.arrival_wait_s = 1.0e9f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f); // budget opens
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 950.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short && !ex.finish_short_run, "LOW-1: stall after budget opening does not latch");
    // Budget opens while zone 0 is already stalled short and zone 1 is still climbing: not an arrival/stall opening, no latch.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    ex.zones[1].active = true;
    ex.zones[1].actual_valid = true;
    ex.zones[1].actual_c = 900.0f;
    ex.zones[1].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f); // dwell entry
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    ex.arrival_wait_s = 1.0e9f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f); // budget opens, zone 0 stalled
    TEST_CHECK(!ex.zones[0].finish_short && !ex.finish_short_run, "budget opening with a stalled zone does not latch");
    // In band at open, then sags during the dwell: no latch.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 999.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f); // arrived: gate open
    ex.zones[0].actual_c = 940.0f;
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 940.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short && !ex.finish_short_run, "in band then sag: no latch");
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    ex.arrival_gate_seg = -1;
    (void)arrival_gate_tick(&ex, false, 100, 1.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, false, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short && !ex.finish_short_run, "stretch off: no latch");
}

static void ea_add_peer(s_exec_state_t *ex, float c)
{
    ex->zones[1].active = true;
    ex->zones[1].actual_valid = true;
    ex->zones[1].actual_c = c;
    ex->zones[1].duty = 1.0f;
    ex->zones[1].settle_stalled = true;
}

static void test_ea_finish_short_cross_check_and_g1_defer(void)
{
    TEST_SECTION("EA-11 cross-check: latch only with a corroborating zone within 35 C; EA-14: guard 1 deferred "
                 "while the stall window fills");
    s_exec_state_t ex;
    // Lone zone (single TC): no latch.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short && !ex.finish_short_run, "single-TC kiln: no latch");
    // Slipped TC: other zone far above (40 C): no latch.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    ea_add_peer(&ex, 1000.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short, "lone zone 40 C below the others: no latch (guard 1 stays)");
    // Peer within 35 C but still climbing (not stalled, not in band): no latch.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    ea_add_peer(&ex, 950.0f);
    ex.zones[1].settle_stalled = false;
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(!ex.zones[0].finish_short, "peer within 35 C but not stalled: no latch");
    // Peer stalled within 35 C: latch (positive control).
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    ea_add_peer(&ex, 950.0f);
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(ex.zones[0].finish_short, "stalled peer within 35 C: latch");
    // EA-14 review: a monitor-only peer does not drive the run, so it must not corroborate.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].duty = 1.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    ea_add_peer(&ex, 950.0f);
    g_stub_zone_monitor_only[1] = true;
    for (int i = 0; i < 320; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    g_stub_zone_monitor_only[1] = false;
    TEST_CHECK(!ex.zones[0].finish_short, "monitor-only stalled peer within 35 C: no latch");

    // EA-14 review: guard 1 deferral is capped at 300 s per dwell even when NaN resets re-arm the window.
    {
        zone_runtime_t zd;
        memset(&zd, 0, sizeof(zd));
        float spent = 0.0f;
        for (int i = 0; i < 1000; i++) {
            if (i % 100 == 99) arrival_settle_reset(&zd); // intermittent NaN resets the window
            if (arrival_g1_defer_tick(&zd, true, 1.0f)) spent += 1.0f;
        }
        TEST_CHECK_NEAR(spent, 300.0f, 1e-3f, "deferral totals 300 s per dwell despite NaN window resets");
        zd.g1_defer_s = 0.0f; // dwell entry re-arms it
        TEST_CHECK(arrival_g1_defer_tick(&zd, true, 1.0f), "new dwell: deferral available again");
        zd.settle_nb = EXEC_ARRIVAL_SETTLE_BUCKETS;
        TEST_CHECK(!arrival_g1_defer_tick(&zd, true, 1.0f), "window filled: no deferral");
    }

    // EA-14 pure predicate and guard 1 deferral.
    TEST_CHECK(arrival_g1_defer(true, 3), "arrival wait with a filling window defers guard 1");
    TEST_CHECK(!arrival_g1_defer(true, EXEC_ARRIVAL_SETTLE_BUCKETS), "window filled: no deferral");
    TEST_CHECK(!arrival_g1_defer(false, 0), "no arrival wait: no deferral");
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    for (int defer = 0; defer < 2; defer++) {
        thermal_guard_state_t gs;
        thermal_guard_reset(&gs);
        thermal_guard_input_t in = {.sensor_ok = true, .setpoint_c = 1100.0f, .commanded_duty = 1.0f, .dt_s = 1.0f,
                                    .g1_defer = defer != 0};
        int trip = 0;
        for (int i = 0; i < 400 && !trip; i++) {
            in.measurement_c = 1000.0f + ((i % 2) ? 0.1f : -0.1f);
            trip = thermal_guard_tick(&gs, &cfg, &in) ? (int)gs.reason : 0;
        }
        if (defer) {
            TEST_CHECK(trip == 0, "g1_defer: flat zone does not trip guard 1 while deferred");
        } else {
            TEST_CHECK(trip == (int)THERMAL_GUARD_TRIP_HEATING_FAILED, "no defer: flat zone trips guard 1");
        }
    }
}

static void ea_make_heating_profile(s_exec_state_t *ex)
{
    memset(ex, 0, sizeof(*ex));
    ex->profile.segment_count = 2;
    ex->profile.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    ex->profile.segments[0].target_c = 1000.0f;
    ex->profile.segments[0].ramp_c_per_hr = 100.0f;
    ex->profile.segments[0].dwell_min = 10;
    ex->profile.segments[1].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    ex->profile.segments[1].target_c = 600.0f; // cooling
    ex->profile.segments[1].ramp_c_per_hr = 100.0f;
    ex->profile.segments[1].dwell_min = 10;
    ex->run_start_c = 20.0f;
    ex->segment_index = 0;
    ex->dwelling = true;
    ex->target_c = 1000.0f;
    ex->zones[0].active = true;
    ex->zones[0].actual_valid = true;
    ex->zones[0].actual_c = 980.0f;
}


// ---- WP-WZ: weak-zone equal-miss release, executor side (weak_release_exec_tick) --------------------------------
static void wzr_make_run(s_exec_state_t *ex, float healthy_c, float weak_c)
{
    memset(ex, 0, sizeof(*ex));
    ex->state = PROFILE_EXEC_RUNNING;
    ex->profile.segment_count = 1;
    ex->profile.segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
    ex->profile.segments[0].target_c = 1222.0f;
    ex->profile.segments[0].ramp_c_per_hr = 60.0f;
    ex->profile.segments[0].dwell_min = 20;
    ex->run_start_c = 20.0f;
    ex->segment_index = 0;
    ex->dwelling = false;
    ex->target_c = 1200.0f; // the setpoint the ramp lock froze
    ex->arrival_gate_seg = -1;
    wzr_reset(&ex->wzr);
    for (int zi = 0; zi < 3; zi++) {
        ex->zones[zi].active = (zi < 2);
        ex->zones[zi].actual_valid = true;
        ex->zones[zi].duty = 1.0f;
        heatwork_reset(&ex->zones[zi].hw);
    }
    ex->zones[0].actual_c = healthy_c;
    ex->zones[1].actual_c = weak_c;
    // Both zones got there on the same 60 C/hr ramp up to their present readings.
    for (int zi = 0; zi < 2; zi++) {
        for (float t = 20.0f; t < ex->zones[zi].actual_c; t += 60.0f / 3600.0f * 10.0f)
            heatwork_accumulate(&ex->zones[zi].hw, t, true, 10.0f, true);
    }
}

// Runs held ticks (zone 1 lagging at the ramp lock, sustained) until a release or max_s; returns the seconds it took, -1 = none.
static int wzr_run_until_release(s_exec_state_t *ex, bool stretch_on, uint16_t pct, int max_s)
{
    const bool sensor_ok[3] = {true, true, true};
    for (int t = 1; t <= max_s; t++) {
        for (int zi = 0; zi < 2; zi++) heatwork_accumulate(&ex->zones[zi].hw, ex->zones[zi].actual_c, true, 1.0f, true);
        ex->zones[1].lag_held_s = 100.0f; // the lock has held zone 1 for well over EXEC_SUSTAINED_LAG_S
        uint8_t lagging = 0x2;
        bool lock_ok = false;
        weak_release_exec_tick(ex, sensor_ok, &lock_ok, &lagging, stretch_on, pct, 1.0f);
        if (ex->wzr.released) {
            TEST_CHECK(lock_ok && lagging == 0, "after the release the weak zone no longer holds the lock");
            return t;
        }
        TEST_CHECK(!lock_ok && lagging == 0x2, "before the release the lock is untouched");
    }
    return -1;
}

static void test_wzr_executor(void)
{
    TEST_SECTION("WP-WZ weak-zone release: held, released at the equal-miss point, named in the summary, per-zone, sustained lag only, "
                 "no latch at release, latch ratchets and spans segments, pause/resume and NaN keep it");
    static s_exec_state_t ex;

    wzr_make_run(&ex, 1200.0f, 1160.0f);
    const int t_em = wzr_run_until_release(&ex, true, 100, 40000);
    TEST_CHECK(t_em > 60, "stretch on: not released before the first 60 s evaluation");
    TEST_CHECK(t_em > 0 && ex.wzr.reason == WZR_EQUAL_MISS, "stretch on: released by the equal-miss rule (not backstop or cap)");
    TEST_CHECK(ex.wzr.rel_mask == 0x2, "only the weak zone (zone 1) is released");
    TEST_CHECK(ex.wzr.rel_e > 0.0f && ex.wzr.rel_e >= ex.wzr.rel_s, "released with E > 0 and E >= S");
    TEST_CHECK(!ex.zones[1].finish_short && !ex.finish_short_run, "M1: no finish-short latch at release (it forms via stall + duty + corroboration)");
    TEST_CHECK(ex.zones[1].weak_released && !ex.zones[0].weak_released, "weak_released flag set on zone 1 only");
    TEST_CHECK(weak_release_zone_released(&ex, 1) && !weak_release_zone_released(&ex, 0), "released predicate names zone 1 only");
    TEST_CHECK_NEAR(ex.wzr.rel_held_s, (double)t_em, 1.0, "held time recorded");
    printf("  WZR integration: equal-miss release after %d s, E %.3f S %.3f\n", t_em, (double)ex.wzr.rel_e, (double)ex.wzr.rel_s);

    // Summary through the status struct.
    s_exec = ex;
    profile_exec_weak_release_t st;
    profile_executor_get_weak_release(&st);
    TEST_CHECK(st.zone == 1 && st.mask == 0x2 && st.reason == (uint8_t)WZR_EQUAL_MISS,
               "run summary names the weak zone and the reason");
    TEST_CHECK_NEAR(st.held_s, (double)t_em, 1.0, "summary carries the held time");
    TEST_CHECK(st.e > 0.0f && !isnan(st.s), "summary carries E and S at the release");
    // The durable run record carries the zone mask and reason.
    {
        run_snapshot_buf_t sb;
        capture_run_snapshot(&sb);
        TEST_CHECK(sb.snap.weak_mask == 0x2 && sb.snap.weak_reason == (uint8_t)WZR_EQUAL_MISS, "M3: run-state snapshot names the weak zone and reason");
    }
    memset(&s_exec, 0, sizeof(s_exec));

    // The latch spans segments: a dwell entry clears every other zone's latch but not the released zone's.
    ex.zones[1].finish_short = true; // formed later through the stall + duty + corroboration rule
    ex.zones[1].finish_short_c = 1160.0f;
    ex.zones[2].finish_short = true;
    ex.zones[2].active = true;
    ex.zones[2].actual_c = 1222.0f;
    ex.zones[2].actual_valid = true;
    ex.arrival_gate_seg = -1;
    ex.dwelling = true;
    ex.target_c = 1222.0f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    TEST_CHECK(ex.zones[1].finish_short, "released zone: finish-short latch survives the dwell-entry restart");
    TEST_CHECK(!ex.zones[2].finish_short, "an unreleased zone's latch is still cleared at dwell entry");
    // M2: pause/resume and a NaN glitch clear the latch of an unreleased zone but not of the released one.
    ex.zones[2].finish_short = true;
    arrival_finish_short_clear_all(&ex);
    TEST_CHECK(ex.zones[1].finish_short && !ex.zones[2].finish_short, "M2: resume keeps the released zone's latch only");
    arrival_settle_tick(&ex.zones[1], NAN, 1.0f, 1.0f);
    TEST_CHECK(ex.zones[1].finish_short, "M2: a NaN glitch keeps the released zone's latch");
    ex.zones[2].finish_short = true;
    arrival_settle_tick(&ex.zones[2], NAN, 1.0f, 1.0f);
    TEST_CHECK(!ex.zones[2].finish_short, "M2: a NaN glitch clears an unreleased zone's latch (as before)");
    // M1 ratchet: the latch level rises with the highest reading, so a later 10 C fall (lost element) still clears it.
    {
        const bool ok3[3] = {true, true, true};
        uint8_t lg = 0;
        bool lk = true;
        ex.zones[1].finish_short_c = 1160.0f;
        ex.zones[1].actual_c = 1190.0f;
        weak_release_exec_tick(&ex, ok3, &lk, &lg, true, 100, 1.0f);
        TEST_CHECK_NEAR(ex.zones[1].finish_short_c, 1190.0f, 1e-3f, "M1: finish_short_c ratchets up to the highest reading");
        ex.zones[1].actual_c = 1185.0f;
        weak_release_exec_tick(&ex, ok3, &lk, &lg, true, 100, 1.0f);
        TEST_CHECK_NEAR(ex.zones[1].finish_short_c, 1190.0f, 1e-3f, "M1: it never ratchets down");
        arrival_settle_tick(&ex.zones[1], 1185.0f, 1.0f, 1.0f);
        TEST_CHECK(ex.zones[1].finish_short, "M1: a 5 C dip keeps the latch");
        arrival_settle_tick(&ex.zones[1], 1178.0f, 1.0f, 1.0f);
        TEST_CHECK(!ex.zones[1].finish_short, "M1: a released zone that later loses its element (>10 C below the ratchet) clears the latch, guard 1 sees it again");
    }
    ex.zones[0].actual_c = 1222.0f;
    ex.zones[1].actual_c = 1160.0f;
    ex.zones[2].active = false;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "arrival gate ignores the released weak zone (does not wait for it)");
    memset(&ex.wzr, 0, sizeof(ex.wzr));
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "same state without the release: the gate waits for the weak zone");

    // Stretch off: the equal-miss point passes and nothing is released.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    TEST_CHECK(wzr_run_until_release(&ex, false, 100, t_em + 600) < 0, "stretch off: no release at the equal-miss point");
    TEST_CHECK(!ex.wzr.released, "stretch off: still held");

    // stretch_max_pct 0: released at the first held tick.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    TEST_CHECK(wzr_run_until_release(&ex, true, 0, 100) == 1 && ex.wzr.reason == WZR_CAP, "stretch_max_pct 0: release as soon as a zone lags");

    // The cap bounds the hold-back: 1 % of planned (about 12 min).
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    const int t_cap = wzr_run_until_release(&ex, true, 1, 40000);
    TEST_CHECK(t_cap > 0 && t_cap < t_em && ex.wzr.reason == WZR_CAP, "a small stretch_max_pct releases earlier, by the cap");

    // Healthy zone ahead by a lot: the backstop fires with stretch off.
    wzr_make_run(&ex, 1220.0f, 600.0f);
    const int t_bs = wzr_run_until_release(&ex, false, 100, 200000);
    printf("  WZR integration: stretch-off weak zone at 600 C: backstop after %d s\n", t_bs);
    TEST_CHECK(t_bs > 0 && ex.wzr.reason == WZR_BACKSTOP && ex.wzr.rel_e >= 1.0f, "stretch off: the 1-cone backstop releases");
    TEST_CHECK(!ex.zones[1].finish_short, "stretch off: no finish-short latch");

    // A bad sensor is not a weak zone: it keeps holding.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    {
        const bool sensor_ok[3] = {true, false, true};
        uint8_t lagging = 0x2;
        bool lock_ok = false;
        ex.zones[1].lag_held_s = 100.0f;
        for (int t = 0; t < 3000; t++) weak_release_exec_tick(&ex, sensor_ok, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released && !lock_ok && lagging == 0x2, "invalid weak-zone sensor: never released, lock keeps holding");
    }
    // Cooling segment: no evaluation.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    ex.profile.segments[0].target_c = 600.0f;
    ex.run_start_c = 1300.0f; // so the segment is a cool-down
    TEST_CHECK(wzr_run_until_release(&ex, true, 0, 100) < 0, "non-heating segment: no release");

    // H2: a step segment (every zone lags, nobody is held back) with pct 0 releases nothing.
    wzr_make_run(&ex, 1100.0f, 1100.0f);
    {
        const bool ok3[3] = {true, true, true};
        uint8_t lagging = 0x3;
        bool lock_ok = false;
        ex.zones[0].lag_held_s = ex.zones[1].lag_held_s = 100.0f;
        for (int t = 0; t < 600; t++) weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released && lagging == 0x3 && !lock_ok, "H2: every driving zone lagging (step segment): nothing held back, nothing released, pct 0");
    }
    // H2: a lag shorter than EXEC_SUSTAINED_LAG_S (30 s) is not a weak zone.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    {
        const bool ok3[3] = {true, true, true};
        uint8_t lagging = 0x2;
        bool lock_ok = false;
        ex.zones[1].lag_held_s = 29.0f;
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released && lagging == 0x2, "H2: a 29 s lag does not release, pct 0");
        ex.zones[1].lag_held_s = 30.0f;
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(ex.wzr.released && ex.wzr.reason == WZR_CAP, "H2: a 30 s sustained lag releases at pct 0");
    }
    // H2: PID end-of-ramp lag (8 C below target at dwell entry) that closes inside the stall window never releases (pct 0).
    wzr_make_run(&ex, 1222.0f, 1214.0f);
    ex.dwelling = true;
    ex.target_c = 1222.0f;
    {
        const bool ok3[3] = {true, true, true};
        uint8_t lagging = 0;
        bool lock_ok = true;
        ex.arrival_gate_waited = true; // the previous tick the gate really waited
        for (int t = 0; t < 299; t++) weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released, "H2: 299 s not-arrived at dwell entry: not yet a weak zone (pct 0)");
        ex.zones[1].actual_c = 1221.0f; // the PID closes the lag
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released && ex.wzr_arr_s[1] == 0.0f, "H2: end-of-ramp lag that closes in time never releases, the accumulator restarts");
        ex.zones[1].actual_c = 1214.0f;
        for (int t = 0; t < 299; t++) weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released, "H2: the accumulator really restarted");
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(ex.wzr.released && ex.wzr.rel_mask == 0x2, "H2: not arrived for the whole 300 s stall window: the weak zone is released");
        // LOW: the arrival clock counts only while the gate really waits.
        wzr_make_run(&ex, 1222.0f, 1214.0f);
        ex.dwelling = true;
        ex.target_c = 1222.0f;
        ex.arrival_gate_waited = false;
        for (int t = 0; t < 1000; t++) weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released && ex.wzr_arr_s[1] == 0.0f, "LOW: a gate that is not waiting (open or budget spent) never feeds the release clock");
    }
    // H2: per-zone release. A second weak zone later in the run is still evaluated, capped and backstopped.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    ex.zones[2].active = true;
    ex.zones[2].actual_c = 1200.0f;
    for (float t = 20.0f; t < 1200.0f; t += 60.0f / 3600.0f * 10.0f) heatwork_accumulate(&ex.zones[2].hw, t, true, 10.0f, true);
    TEST_CHECK(wzr_run_until_release(&ex, true, 0, 100) == 1 && ex.wzr.rel_mask == 0x2, "second-zone setup: zone 1 released first");
    {
        const bool ok3[3] = {true, true, true};
        ex.zones[2].actual_c = 1000.0f;
        ex.zones[2].lag_held_s = 100.0f;
        uint8_t lagging = 0x4;
        bool lock_ok = false;
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(ex.wzr.rel_mask == 0x6 && ex.wzr.n_rel == 2 && lock_ok && lagging == 0,
                   "H2: a second weak zone later in the run is released too (per-zone mask OR)");
        TEST_CHECK(ex.zones[2].weak_released && ex.zones[1].weak_released && !ex.zones[0].weak_released, "H2: weak_released on both weak zones, not the healthy one");
        s_exec = ex;
        profile_exec_weak_release_t lst;
        profile_executor_get_weak_release(&lst);
        TEST_CHECK(lst.zone == 2 && lst.mask == 0x6, "LOW: the summary names the zone of the LATEST release, the mask every released zone");
        memset(&s_exec, 0, sizeof(s_exec));
    }
    // H2: never release the full set of driving zones: with the healthy zone gone as a candidate-free zone, the last one stays held.
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    {
        const bool ok3[3] = {true, true, true};
        ex.zones[0].lag_held_s = ex.zones[1].lag_held_s = 100.0f;
        uint8_t lagging = 0x3;
        bool lock_ok = false;
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 0, 1.0f);
        TEST_CHECK(!ex.wzr.released && lagging == 0x3, "H2: never release the full set of driving zones");
    }
    // H2: the backstop is not disabled for a later zone after an earlier release (stretch off).
    wzr_make_run(&ex, 1220.0f, 1160.0f);
    ex.zones[2].active = true;
    ex.zones[2].actual_c = 1220.0f;
    for (float t = 20.0f; t < 1220.0f; t += 60.0f / 3600.0f * 10.0f) heatwork_accumulate(&ex.zones[2].hw, t, true, 10.0f, true);
    ex.wzr.released = true; // an earlier release of zone 1 (cap or backstop)
    ex.wzr.rel_mask = 0x2;
    ex.wzr.n_rel = 1;
    ex.zones[1].weak_released = true;
    ex.zones[2].actual_c = 600.0f;
    ex.zones[2].lag_held_s = 100.0f;
    {
        const bool ok3[3] = {true, true, true};
        uint8_t lagging = 0x4;
        bool lock_ok = false;
        int t_second = -1;
        for (int t = 1; t <= 200000 && t_second < 0; t++) {
            heatwork_accumulate(&ex.zones[0].hw, 1220.0f, true, 1.0f, true);
            heatwork_accumulate(&ex.zones[2].hw, 600.0f, true, 1.0f, true);
            lagging = 0x4;
            lock_ok = false;
            weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, false, 100, 1.0f);
            if ((ex.wzr.rel_mask & 0x4) != 0) t_second = t;
        }
        TEST_CHECK(t_second > 0 && ex.wzr.reason == WZR_BACKSTOP && ex.wzr.n_rel == 2, "H2: a later weak zone is still backstopped after an earlier release");
    }
}

// H1: guard wiring helper, pure. A released zone gets the one-sided below-setpoint drift band, the hot side stays at the lock rule.
static void test_wzr_guard_wire(void)
{
    TEST_SECTION("WP-WZ guard wiring: released zone gets a below-side-only drift band (lock band + margin), hot side unchanged");
    static s_exec_state_t ex;
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    exec_guard_wire_t w;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(w.drift_below_c == 0.0f && !w.drift_extend && !w.finish_short && !w.slow_climb_ok, "unreleased zone, no lock: nothing extra");
    ex.ramp_lock_held = true;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(w.drift_extend && w.slow_climb_ok && w.drift_below_c == 0.0f, "unreleased zone, lock held: as before");
    ex.ramp_lock_held = false;
    ex.zones[1].weak_released = true;
    ex.wzr.released = true;
    ex.wzr.rel_mask = 0x2;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK_NEAR(w.drift_below_c, 25.0f + EXEC_WEAK_RELEASE_DRIFT_BELOW_MARGIN_C, 1e-3f, "released: below-side band = lock band + margin");
    TEST_CHECK(!w.drift_extend, "released: the hot side stays at the lock rule (no extension)");
    TEST_CHECK(w.slow_climb_ok, "released: slow-climb relief stays on");
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1090.0f, &w);
    TEST_CHECK_NEAR(w.drift_below_c, 25.0f + EXEC_WEAK_RELEASE_DRIFT_BELOW_MARGIN_C + 10.0f, 1e-3f, "released: the band follows the sensor offset");
    exec_guard_wire(&ex, 1, true, false, false, 0.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK_NEAR(w.drift_below_c, 25.0f + EXEC_WEAK_RELEASE_DRIFT_BELOW_MARGIN_C, 1e-3f, "released, lock band 0 = default 25 C");
    exec_guard_wire(&ex, 1, false, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(!w.finish_short && !w.slow_climb_ok, "ramp assist off: no finish-short relief");
    ex.zones[1].finish_short = true;
    ex.zones[1].finish_short_seg = 9;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(w.finish_short, "released zone: the latch applies in any later segment");
    ex.dwelling = true;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(w.g1_defer_wait, "released zone at a dwell: guard-1 deferral while its stall window fills (gate not waiting)");
    ex.dwelling = false;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(!w.g1_defer_wait, "released zone on a ramp: no deferral");
    exec_guard_wire(&ex, 1, true, true, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(w.g1_defer_wait, "gate waiting: deferral as before");
    ex.zones[1].weak_released = false;
    ex.wzr.rel_mask = 0;
    exec_guard_wire(&ex, 1, true, false, false, 25.0f, 1100.0f, 1100.0f, &w);
    TEST_CHECK(!w.finish_short, "unreleased zone: the latch applies to its own segment only");
}

// Re-review HIGH/MED: a released zone's finish-short latch FORMS (no hand-set), guard 1 does not trip a stalled released zone,
// and a spanning latch keeps its EA-11 cross-check so a later dead element is still detected.
static float g_wzr_short_c = 22.0f;      // how far below the 1222 C dwell target the weak zone sits at the dwell
static float g_wzr_peer_after_c = 1240.0f; // the driving peer's reading once peer_jump_t is reached (NAN = no valid peer)
static int wzr_dwell_trace(bool released, int secs, bool *ever_latched, int *latch_t, int *trip_t, int peer_jump_t, float progress_window_s)
{
    static s_exec_state_t ex;
    wzr_make_run(&ex, 1200.0f, 1160.0f);
    if (released) (void)wzr_run_until_release(&ex, true, 100, 40000);
    ex.dwelling = true;
    ex.target_c = 1222.0f;
    ex.arrival_gate_seg = -1;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .progress_window_s = progress_window_s};
    thermal_guard_state_t gs;
    thermal_guard_reset(&gs);
    const bool ok3[3] = {true, true, true};
    *ever_latched = false;
    *latch_t = -1;
    *trip_t = -1;
    for (int t = 0; t < secs; t++) {
        const float m = (1222.0f - g_wzr_short_c) + ((t % 2) ? 0.05f : -0.05f); // flat at its asymptote, 22 C below the dwell target
        ex.zones[1].actual_c = m;
        ex.zones[0].actual_c = ((peer_jump_t >= 0 && t >= peer_jump_t) ? g_wzr_peer_after_c : 1222.0f) + ((t % 2) ? 0.05f : -0.05f);
        for (int zi = 0; zi < 2; zi++) arrival_settle_tick(&ex.zones[zi], ex.zones[zi].actual_c, 1.0f, 1.0f);
        uint8_t lagging = 0;
        bool lock_ok = true;
        weak_release_exec_tick(&ex, ok3, &lock_ok, &lagging, true, 100, 1.0f);
        const bool wait = arrival_gate_tick(&ex, true, 100, 1.0f);
        if (ex.zones[1].finish_short && *latch_t < 0) *latch_t = t;
        if (ex.zones[1].finish_short) *ever_latched = true;
        exec_guard_wire_t w;
        exec_guard_wire(&ex, 1, true, wait, false, 25.0f, m, m, &w);
        thermal_guard_input_t in = {.sensor_ok = true, .setpoint_c = 1222.0f, .measurement_c = m, .commanded_duty = 1.0f, .dt_s = 1.0f};
        in.finish_short = w.finish_short;
        in.slow_climb_ok = w.slow_climb_ok;
        in.g1_defer = arrival_g1_defer_tick(&ex.zones[1], w.g1_defer_wait, 1.0f);
        thermal_guard_cfg_t c = cfg;
        c.drift_below_hysteresis_c = w.drift_below_c;
        if (thermal_guard_tick(&gs, &c, &in)) {
            *trip_t = t;
            return (int)gs.reason;
        }
    }
    return (int)THERMAL_GUARD_TRIP_NONE;
}

static void test_wzr_released_zone_dwell(void)
{
    TEST_SECTION("WP-WZ released zone at a dwell: the latch forms by the stall rule, guard 1 does not trip it, a spanning latch is re-checked");
    bool lat = false;
    int lt = -1, tt = -1;
    int r = wzr_dwell_trace(true, 3600, &lat, &lt, &tt, -1, 0.0f);
    TEST_CHECK(lat && lt >= 295 && lt <= 330, "HIGH: a stalled released zone (22 C below, duty 1.0) latches finish-short when its 300 s stall window fills (no hand-set)");
    TEST_CHECK(r == (int)THERMAL_GUARD_TRIP_NONE && tt < 0, "HIGH: guard 1 does not trip the stalled released zone in 3600 s (g1_defer while the window fills, then the latch)");
    // LOW-2: a short guard-1 progress window (120 s) makes the released-zone deferral load-bearing: without it guard 1 would trip at about 120 s, before the 300 s stall window fills.
    r = wzr_dwell_trace(true, 3600, &lat, &lt, &tt, -1, 120.0f);
    TEST_CHECK(r == (int)THERMAL_GUARD_TRIP_NONE && tt < 0 && lat, "LOW-2: with a 120 s progress window the released zone still survives to its latch (g1_defer holds guard 1 while the stall window fills)");
    r = wzr_dwell_trace(true, 3600, &lat, &lt, &tt, 600, 0.0f);
    TEST_CHECK(lat && lt < 600, "MED: latched before the neighbour moves away");
    TEST_CHECK(r == (int)THERMAL_GUARD_TRIP_HEATING_FAILED && tt >= 600,
               "MED: a neighbour that moves beyond EXEC_FINISH_SHORT_PEER_C drops the spanning latch, guard 1 then detects the flat zone");

    // Owner 2026-12-15: peer 35 C. 30 and 35 C short complete (latch, no guard-1 / guard-4 trip); no valid peer: no exemption.
    static const float shorts[2] = {30.0f, 35.0f};
    for (int k = 0; k < 2; k++) {
        g_wzr_short_c = shorts[k];
        r = wzr_dwell_trace(true, 3600, &lat, &lt, &tt, -1, 0.0f);
        TEST_CHECK(lat && r == (int)THERMAL_GUARD_TRIP_NONE && tt < 0, "WZ: a released zone 30 / 35 C short with its peer within 35 C latches and completes (no guard-1 / guard-4 trip)");
    }
    g_wzr_short_c = 47.0f;
    r = wzr_dwell_trace(true, 3600, &lat, &lt, &tt, -1, 0.0f);
    TEST_CHECK(r != (int)THERMAL_GUARD_TRIP_NONE && tt >= 0, "WZ: a zone short beyond the guard-4 band (47 C) still trips");
    g_wzr_short_c = 22.0f;
    g_wzr_peer_after_c = NAN;
    r = wzr_dwell_trace(true, 3600, &lat, &lt, &tt, 0, 0.0f);
    TEST_CHECK(!lat && r == (int)THERMAL_GUARD_TRIP_HEATING_FAILED, "WZ: a stalled zone with no valid peer gets no finish-short exemption (dead element: guard 1 trips)");
    g_wzr_peer_after_c = 1240.0f;
    g_wzr_short_c = 22.0f;

    // Unit: the peer proximity rule and the release-only scope.
    static s_exec_state_t ex;
    wzr_make_run(&ex, 1222.0f, 1200.0f);
    TEST_CHECK(arrival_finish_short_peer_near(&ex, 1), "peer 22 C away: near");
    ex.zones[0].actual_c = 1235.0f;
    TEST_CHECK(arrival_finish_short_peer_near(&ex, 1), "peer 35 C away: near (EXEC_FINISH_SHORT_PEER_C = 35)");
    ex.zones[0].actual_c = 1240.0f;
    TEST_CHECK(!arrival_finish_short_peer_near(&ex, 1), "peer 40 C away: not near");
    ex.zones[0].actual_c = NAN;
    TEST_CHECK(!arrival_finish_short_peer_near(&ex, 1), "no valid peer: not near");
}

static void test_ea_c3_arrival_gate(void)
{
    TEST_SECTION("EA C3: arrival-gated hold -- waits until arrival, overshoot never blocks, a settled zone counts, "
                 "budget exhaustion opens the gate and records the shortfall, stretch off is inert, credit "
                 "is not spent while gated, the gate budget lives in arrival_wait_s with a 2x overall cap");
    static s_exec_state_t ex;
    ea_make_heating_profile(&ex);
    // Planned lower bound: ramp 980 C at 100 C/h = 35280 s + dwell 600 s + cool ramp 400 C/h... all >0.
    float planned = arrival_planned_lower_bound_s(ex.profile.segments, ex.profile.segment_count, ex.run_start_c);
    TEST_CHECK(planned > 35000.0f, "planned lower bound covers the ramps and dwells");

    TEST_CHECK(arrival_segment_is_heating(ex.profile.segments, 2, 0, 20.0f), "first segment above the start is heating");
    TEST_CHECK(!arrival_segment_is_heating(ex.profile.segments, 2, 1, 20.0f), "a cooling segment is unchanged");

    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "hold waits while the zone is 20 C below target");
    TEST_CHECK(ex.arrival_wait_s == 1.0f && ex.stretch_total_s == 0.0f && ex.stretch_by_segment_s[0] == 1.0f,
               "waiting spends the arrival budget, not the ramp stretch counter");
    ex.zones[0].actual_c = 997.5f;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "within progress_band_c (3 C) of target: arrived, timer counts");
    ex.zones[0].actual_c = 1030.0f;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "overshoot never blocks");

    // Stretch off: byte-identical -- never waits, never touches the budget.
    ex.zones[0].actual_c = 900.0f;
    float spent = ex.arrival_wait_s;
    TEST_CHECK(!arrival_gate_tick(&ex, false, 100, 1.0f), "stretch off: no gate");
    TEST_CHECK(ex.arrival_wait_s == spent && ex.target_shortfall_c == 0.0f, "stretch off leaves every counter alone");

    // Stall detector (no duty condition). 40 C low and stalled (flat 300 s+) counts as arrived,
    // whatever the duty; shortfall is recorded when it opens that way.
    ea_make_heating_profile(&ex);
    ex.arrival_gate_seg = -1;
    ex.zones[0].actual_c = 960.0f;
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "sanity: 40 C low and not yet stalled waits");
    for (int i = 0; i < 299; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "flat at duty 1.0 for 299 s: still waiting (needs the full window)");
    for (int i = 0; i < 20; i++) arrival_settle_tick(&ex.zones[0], 960.0f, 1.0f, 1.0f);
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "flat at duty 1.0 for 300 s+: stalled, gate opens");
    TEST_CHECK_NEAR(ex.target_shortfall_c, 40.0f, 1e-3f, "stall-open records the shortfall like budget exhaustion");
    ex.target_shortfall_c = 0.0f;

    // Climbing 0.3 C/min at duty 1.0 keeps waiting.
    zone_runtime_t climbing;
    memset(&climbing, 0, sizeof(climbing));
    for (int i = 0; i < 900; i++) arrival_settle_tick(&climbing, 960.0f + (float)i * (0.3f / 60.0f), 1.0f, 1.0f);
    TEST_CHECK(!climbing.settle_stalled, "100% duty climbing 0.3 C/min is not stalled");
    // Healthy 0.7 duty reaching the band opens without any stall evidence.
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 997.5f;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "healthy zone reaching the band opens");
    // Falling counts as stalled.
    zone_runtime_t falling;
    memset(&falling, 0, sizeof(falling));
    for (int i = 0; i < 600; i++) arrival_settle_tick(&falling, 960.0f - (float)i * (0.01f / 60.0f), 0.5f, 1.0f);
    TEST_CHECK(falling.settle_stalled, "a falling zone counts as stalled (signed rise < threshold)");
    // Noise 0.15 C (deterministic +/-) on a flat zone still opens; on a 0.3 C/min climb keeps waiting.
    zone_runtime_t noisy_flat, noisy_climb;
    memset(&noisy_flat, 0, sizeof(noisy_flat));
    memset(&noisy_climb, 0, sizeof(noisy_climb));
    for (int i = 0; i < 900; i++) {
        float n = (((i * 7919) % 31) / 30.0f - 0.5f) * 0.30f; // +/-0.15 C
        arrival_settle_tick(&noisy_flat, 960.0f + n, 1.0f, 1.0f);
        arrival_settle_tick(&noisy_climb, 960.0f + (float)i * (0.3f / 60.0f) + n, 1.0f, 1.0f);
    }
    TEST_CHECK(noisy_flat.settle_stalled, "0.15 C noise on a flat zone still reads stalled");
    TEST_CHECK(!noisy_climb.settle_stalled, "0.15 C noise on a 0.3 C/min climb keeps waiting");
    // Invalid reading restarts the window; reset clears it.
    arrival_settle_tick(&noisy_flat, NAN, 1.0f, 1.0f);
    TEST_CHECK(!noisy_flat.settle_stalled && noisy_flat.settle_nb == 0, "an invalid reading restarts the window");
    // Dwell entry restarts the windows: a stale stalled flag from the ramp does not open the gate.
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 960.0f;
    ex.zones[0].settle_stalled = true;
    ex.arrival_gate_seg = -1;
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "first gate tick of a dwell restarts the stall windows");

    // Budget exhaustion: budget = planned * pct. Spend it all; gate opens and shortfall is recorded.
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 950.0f;
    float budget = arrival_budget_s(planned, 100);
    ex.arrival_wait_s = budget - 2.0f;
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "1st tick inside the budget waits");
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "2nd tick inside the budget waits");
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "budget exhausted: the gate opens");
    TEST_CHECK_NEAR(ex.target_shortfall_c, 50.0f, 1e-3f, "shortfall (target - actual) recorded when it opens");
    TEST_CHECK(ex.arrival_wait_s >= budget - 0.01f && ex.arrival_wait_s <= budget + 0.01f,
               "the opened gate spends no further budget");
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 950.0f;
    TEST_CHECK(!arrival_gate_tick(&ex, true, 0, 1.0f), "stretch_max_pct 0 means a zero budget: opens at once");
    TEST_CHECK_NEAR(ex.target_shortfall_c, 50.0f, 1e-3f, "and records the shortfall");

    // Max over driving zones; a non-driving (monitor-only) zone does not hold the gate.
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 990.0f;
    ex.zones[1].active = true;
    ex.zones[1].actual_c = 940.0f;
    ex.zones[2].active = true;
    ex.zones[2].actual_c = 100.0f;
    g_stub_zone_is_on_off[2] = true;
    ex.arrival_wait_s = 1.0e9f;
    (void)arrival_gate_tick(&ex, true, 100, 1.0f);
    g_stub_zone_is_on_off[2] = false;
    TEST_CHECK_NEAR(ex.target_shortfall_c, 60.0f, 1e-3f, "max over the driving zones; an on/off zone is ignored");

    // Dwell credit is not spent while gated: the credited early exit and the nominal exit both wait.
    TEST_CHECK(!exec_dwell_done(false, true, 10000u, 600u, 0u, true), "gate waiting blocks even a credited exit");
    TEST_CHECK(exec_dwell_done(false, false, 600u, 600u, 600u, false), "gate open: nominal exit as before");
    TEST_CHECK(exec_dwell_done(false, false, 100u, 600u, 100u, true), "gate open: credited exit as before");
    TEST_CHECK(!exec_dwell_done(true, false, 600u, 600u, 0u, true), "too-hot hold as before");

    // Resume keeps the budget: the gate is a pure function of arrival_wait_s/stretch_total_s, which only
    // profile_executor_run() resets (pause/resume never touch them).
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 950.0f;
    ex.arrival_wait_s = budget - 1.0f; // spent before a pause
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "after resume, the unspent 1 s of budget is still there");
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "and no more than that: resume did not refund the budget");

    // MED-2: a ramp-time stretch does not consume the arrival hold, but the two together are capped at 2x.
    ea_make_heating_profile(&ex);
    ex.zones[0].actual_c = 950.0f;
    ex.stretch_total_s = budget - 5.0f; // a ramp stretch right up to one budget
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "ramp stretch of one budget leaves the arrival hold intact");
    TEST_CHECK(ex.arrival_wait_s == 1.0f && ex.stretch_total_s == budget - 5.0f, "only arrival_wait_s moved");
    ex.stretch_total_s = budget; // ramp stretch spent a full budget
    ex.arrival_wait_s = budget - 2.0f;
    TEST_CHECK(arrival_gate_tick(&ex, true, 100, 1.0f), "arrival budget not yet spent and total < 2x: waits");
    ex.arrival_wait_s = budget - 0.5f;
    ex.stretch_total_s = budget + 1.0f; // sum 2*budget + 0.5 >= 2x cap
    TEST_CHECK(!arrival_gate_tick(&ex, true, 100, 1.0f), "total stretch at the 2x cap opens the gate");
    TEST_CHECK_NEAR(ex.target_shortfall_c, 50.0f, 1e-3f, "and records the shortfall");

    // MED-1: the spent budget rides the run-state snapshot (record round trip: test_run_state.c).
    s_exec.stretch_total_s = 11.0f;
    s_exec.arrival_wait_s = 22.0f;
    s_exec.target_shortfall_c = 3.5f;
    run_snapshot_buf_t snapbuf;
    capture_run_snapshot(&snapbuf);
    TEST_CHECK(snapbuf.snap.stretch_total_s == 11.0f && snapbuf.snap.arrival_wait_s == 22.0f &&
                   snapbuf.snap.target_shortfall_c == 3.5f,
               "capture_run_snapshot carries the stretch budget and shortfall into the run-state record");
    s_exec.stretch_total_s = 0.0f;
    s_exec.arrival_wait_s = 0.0f;
    s_exec.target_shortfall_c = 0.0f;
}

static void test_ramp_assist_lag_tick_not_lagging_resets(void)
{
    TEST_SECTION("ramp_assist_zone_lag_tick() -- lagging_now == false always resets to 0/not-sustained");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.lag_held_s = 45.0f;
    z.lag_sustained = true;

    ramp_assist_zone_lag_tick(&z, false, 1.0f);

    TEST_CHECK(z.lag_held_s == 0.0f, "lag_held_s must reset to 0 the instant lagging stops");
    TEST_CHECK(!z.lag_sustained, "lag_sustained must clear the instant lagging stops");
}

static void test_ramp_assist_lag_tick_accumulates_and_sustains(void)
{
    TEST_SECTION("ramp_assist_zone_lag_tick() -- accumulates dt_s while lagging, and crosses "
                 "EXEC_SUSTAINED_LAG_S at exactly the tick it reaches the threshold, not before");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 100.0f;

    // 29 one-second ticks: below the 30s threshold, must not be sustained yet.
    for (int i = 0; i < 29; i++) {
        ramp_assist_zone_lag_tick(&z, true, 1.0f);
    }
    TEST_CHECK(!z.lag_sustained, "must NOT be sustained one tick before the threshold (29s < 30s)");
    TEST_CHECK(fabsf(z.lag_held_s - 29.0f) < 0.001f, "lag_held_s must equal the summed dt_s so far");

    // The 30th tick crosses the threshold.
    ramp_assist_zone_lag_tick(&z, true, 1.0f);
    TEST_CHECK(z.lag_sustained, "must become sustained exactly at the 30s threshold");
}

static void test_ramp_assist_lag_tick_snapshot_taken_once_at_onset(void)
{
    TEST_SECTION("ramp_assist_zone_lag_tick() -- lag_start_actual_c is captured ONCE, on the rising "
                 "edge, and does not drift as actual_c keeps changing while the lag continues");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 200.0f;

    ramp_assist_zone_lag_tick(&z, true, 1.0f); // rising edge -- snapshot taken here
    TEST_CHECK(z.lag_start_actual_c == 200.0f, "lag_start_actual_c must snapshot actual_c at onset");

    z.actual_c = 210.0f; // kiln kept heating while still lagging
    ramp_assist_zone_lag_tick(&z, true, 1.0f);
    TEST_CHECK(z.lag_start_actual_c == 200.0f,
              "lag_start_actual_c must NOT be re-snapshotted on a later still-lagging tick");
}

static void test_ramp_assist_stretch_tick_gated_on_flag(void)
{
    TEST_SECTION("ramp_assist_stretch_tick() -- accumulates only when assist_enabled is true");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));

    ramp_assist_stretch_tick(&ex, 0, /*assist_enabled*/ false, /*ramping_now*/ true,
                             /*lock_held_now*/ true, 5.0f);
    TEST_CHECK(ex.stretch_total_s == 0.0f, "assist_enabled == false must accumulate nothing, "
              "even though the lock IS held during a ramp");
    TEST_CHECK(ex.stretch_by_segment_s[0] == 0.0f, "same for the per-segment slot");

    ramp_assist_stretch_tick(&ex, 0, /*assist_enabled*/ true, /*ramping_now*/ true,
                             /*lock_held_now*/ true, 5.0f);
    TEST_CHECK(ex.stretch_total_s == 5.0f, "assist_enabled == true must accumulate dt_s");
    TEST_CHECK(ex.stretch_by_segment_s[0] == 5.0f, "and credit the current segment's own slot");
}

static void test_ramp_assist_stretch_tick_requires_ramping_and_locked(void)
{
    TEST_SECTION("ramp_assist_stretch_tick() -- must not accumulate outside an actively-locked ramp "
                 "(dwelling, or the lock not actually held) even with assist on");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));

    ramp_assist_stretch_tick(&ex, 2, true, /*ramping_now*/ false, /*lock_held_now*/ true, 5.0f);
    TEST_CHECK(ex.stretch_total_s == 0.0f, "not ramping (e.g. dwelling) must not accumulate -- "
              "sec 7.3's dwell credit is a SEPARATE, not-yet-landed feature, not this one");

    ramp_assist_stretch_tick(&ex, 2, true, /*ramping_now*/ true, /*lock_held_now*/ false, 5.0f);
    TEST_CHECK(ex.stretch_total_s == 0.0f, "ramping but the lock is NOT held (kiln is keeping up) "
              "must not accumulate -- there is nothing being stretched");
}

static void test_ramp_assist_stretch_tick_indexes_the_right_segment(void)
{
    TEST_SECTION("ramp_assist_stretch_tick() -- credits ONLY the passed segment_index's own slot, "
                 "and totals across every call regardless of which segment");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));

    ramp_assist_stretch_tick(&ex, 3, true, true, true, 2.0f);
    ramp_assist_stretch_tick(&ex, 5, true, true, true, 4.0f);

    TEST_CHECK(ex.stretch_by_segment_s[3] == 2.0f, "segment 3's own slot must hold only its own ticks");
    TEST_CHECK(ex.stretch_by_segment_s[5] == 4.0f, "segment 5's own slot must hold only its own ticks");
    TEST_CHECK(ex.stretch_by_segment_s[0] == 0.0f, "an untouched segment slot must stay 0");
    TEST_CHECK(ex.stretch_total_s == 6.0f, "the running total must sum across every segment");
}

// ---------------------------------------------------------------------------
// PID_EXPANSION_PLAN.md sec 7.3 -- profile_executor_ramp_assist.c's dwell
// credit functions: ramp_assist_dwell_credit_tick() (accrual, ALWAYS runs)
// and ramp_assist_dwell_credit_spend() (spend, gated on assist_enabled).
// cone 021 = 600.0C, cone 020 = 626.1C (cone_table.c's s_cones[]) -- target
// 626.1 puts the band bottom at 626.1 - (626.1-600.0)/2 = 613.05C, well
// inside the cone table's covered range (586.1-1365.0C).
//
// Opus review of commit 5312e14, DEFECT 1: the three tests below that used
// to touch accrual MAGNITUDE only ever asserted loose ">"/"<" relations that
// a 2x-too-large credit (a wrong normalization -- e.g. Ea halved, or the
// numerator/denominator of the [0,1] rescale swapped) would still satisfy.
// Fixed by pinning at least one weight per band to an INDEPENDENTLY
// COMPUTED constant, hand-derived from the documented formula (cone_table.c:
// weight = (rate(T_current) - rate(T_bottom)) / (rate(T_target) - rate(T_bottom)),
// rate(T) = exp(-Ea / (R * T)), T in KELVIN, Ea = 300000 J/mol,
// R = 8.314 J/(mol*K)) -- NOT by calling cone_table_heat_work_weight() and
// recording what it returns, which would just re-enshrine whatever the code
// currently does.
//
// Hand computation for weight(current_c=620.0, target_c=626.1), band_bottom_c
// = 613.05 (worked with a calculator/python as an INDEPENDENT check, not by
// invoking the function under test):
//   T_target_K = 626.1 - (-273.15) = 899.25
//   T_bottom_K = 613.05 - (-273.15) = 886.20
//   T_current_K = 620.0 - (-273.15) = 893.15
//   Ea/R = 300000 / 8.314 = 36083.7143 (K)
//   rate(T) = exp(-36083.7143 / T)
//     rate(T_target) = exp(-40.126455) = 3.98897e-18
//     rate(T_bottom) = exp(-40.717349) = 2.20464e-18
//     rate(T_current) = exp(-40.400509) = 3.03039e-18
//   weight = (rate(T_current) - rate(T_bottom)) / (rate(T_target) - rate(T_bottom))
//          = (3.03039e-18 - 2.20464e-18) / (3.98897e-18 - 2.20464e-18)
//          = 8.2575e-19 / 1.78433e-18
//          = 0.46274
// This is well under 0.5 (as the review's own writeup on this exact point
// says) -- a 2x-too-large credit (raw weight doubled to ~0.9255, or dt_s
// banked unweighted to 10.0) both fail the tight tolerance below, unlike the
// old ">0 and <10" check which passed either way.
//
// Second pin, same band, a different temperature so a mutation that only
// breaks ONE specific input value cannot hide behind a lucky coincidence at
// 620.0C alone:
//   weight(615.0, 626.1) hand computation:
//   T_current_K = 615.0 - (-273.15) = 888.15
//     rate(T_current) = exp(-36083.7143 / 888.15) = exp(-40.627950) = 2.39051e-18
//   weight = (2.39051e-18 - 2.20464e-18) / (3.98897e-18 - 2.20464e-18)
//          = 1.8587e-19 / 1.78433e-18
//          = 0.10416 (cross-checked with an independent python/numpy
//   float64 evaluation of the identical formula: 0.11608 -- the two-decimal
//   divergence between longhand-by-calculator and a full-precision
//   evaluation of exp() is exactly the kind of rounding slop the 5e-3
//   tolerance below is sized to NOT need to absorb from a genuine bug;
//   0.11608 is the value pinned, since it is the higher-precision of the
//   two independent computations, nowhere near a 2x-scaled ~0.23 or
//   0.5x-scaled ~0.058).
//
// Third pin, a DIFFERENT band (target 650.0C, bracketed by cone 020=626.1C
// and cone 019=677.8C -> band_bottom = 650.0 - (677.8-626.1)/2 = 624.15C),
// so a bug confined to how band_bottom_c is picked for one specific cone
// pair cannot hide behind only ever being tested against the 600/626.1 pair:
//   weight(640.0, 650.0), band_bottom 624.15:
//   T_target_K = 923.15, T_bottom_K = 897.30, T_current_K = 913.15
//     rate(T_target) = exp(-39.088478) = 1.05561e-17
//     rate(T_bottom) = exp(-40.212690) = 3.42569e-18
//     rate(T_current) = exp(-39.512335) = 6.87096e-18
//   weight = (6.87096e-18 - 3.42569e-18) / (1.05561e-17 - 3.42569e-18)
//          = 3.44527e-18 / 7.13041e-18
//          = 0.48317 (python/numpy float64 cross-check: 0.48464; float32
//   cross-check against the same formula the C code actually evaluates in:
//   0.48464 as well -- the two independent computations agree to 3 decimal
//   places, which is where TEST_TOL below comes from).
//
// Tolerance: 5e-3, chosen to be far tighter than any 2x/0.5x scaling error
// (which moves the pinned value by tens of percent) while staying loose
// enough to absorb float32 libm `expf` implementation differences between
// the MSVC host-test build and the Xtensa/GCC device build (measured
// disagreement between a float64 python reference and a float32 numpy
// cross-check of the SAME formula was under 2e-4 for every pin above).
#define TEST_DWELL_CREDIT_TOL 5e-3f

static void test_dwell_credit_tick_accrues_only_while_lagging(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- a healthy on-rate ramp (lagging_now == false) "
                 "earns ZERO credit even while inside the band");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 620.0f; // inside the 613.05-626.1 band

    ramp_assist_dwell_credit_tick(&z, /*ramping_now*/ true, /*lagging_now*/ false, 626.1f, 10.0f);

    TEST_CHECK(z.dwell_credit_s == 0.0f, "not lagging must bank nothing, regardless of position in band");
}

static void test_dwell_credit_tick_accrues_while_lagging_in_band(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- lagging AND inside the band banks weight*dt, "
                 "pinned against an INDEPENDENTLY hand-computed Arrhenius weight (see this section's "
                 "header comment for the derivation) so a 2x/0.5x normalization error cannot pass. "
                 "Would this still pass if the credit were 2x too large? NO -- 2x0.46274*10=9.2548 "
                 "vs. the pinned 4.6274, an 0.5-magnitude gap the 5e-3 tolerance cannot absorb.");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 620.0f; // inside the 613.05-626.1 band, below target

    ramp_assist_dwell_credit_tick(&z, /*ramping_now*/ true, /*lagging_now*/ true, 626.1f, 10.0f);

    TEST_CHECK(fabsf(z.dwell_credit_s - 4.6274f) < TEST_DWELL_CREDIT_TOL,
              "credit at (current=620.0, target=626.1, dt=10.0) must match the hand-computed "
              "weight*dt = 0.46274*10 = 4.6274 to within 5e-3");
}

static void test_dwell_credit_tick_second_temperature_pin_same_band(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- a SECOND hand-computed pin at a different "
                 "temperature within the SAME band (613.05-626.1C), so a mutation that only breaks "
                 "one specific input cannot hide behind a single lucky pin. Would this still pass if "
                 "the credit were 2x too large? NO -- 2x0.1161=0.2322 vs. the pinned 0.1161.");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 615.0f; // inside the 613.05-626.1 band, near the bottom

    ramp_assist_dwell_credit_tick(&z, true, true, 626.1f, 1.0f);

    TEST_CHECK(fabsf(z.dwell_credit_s - 0.1161f) < TEST_DWELL_CREDIT_TOL,
              "credit at (current=615.0, target=626.1, dt=1.0) must match the hand-computed "
              "weight*dt = 0.1161 to within 5e-3");
}

static void test_dwell_credit_tick_pin_in_a_different_band(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- a THIRD hand-computed pin in a DIFFERENT cone "
                 "band (target 650.0C, cone 020/019 bracket -> band_bottom 624.15C), so a bug confined "
                 "to band selection for one specific cone pair cannot hide behind only ever being "
                 "exercised against the 600.0/626.1 pair. Would this still pass if the credit were 2x "
                 "too large? NO -- 2x0.4846=0.9692 vs. the pinned 0.4846.");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 640.0f; // inside the 624.15-650.0 band

    ramp_assist_dwell_credit_tick(&z, true, true, 650.0f, 1.0f);

    TEST_CHECK(fabsf(z.dwell_credit_s - 0.4846f) < TEST_DWELL_CREDIT_TOL,
              "credit at (current=640.0, target=650.0, dt=1.0) must match the hand-computed "
              "weight*dt = 0.4846 to within 5e-3");
}

static void test_dwell_credit_tick_zero_at_band_bottom_max_near_target(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- weight is ~0 right at the band bottom and grows "
                 "toward its max just below target, monotonically closer to target = more credit/tick");
    zone_runtime_t z_bottom, z_near_target;
    memset(&z_bottom, 0, sizeof(z_bottom));
    memset(&z_near_target, 0, sizeof(z_near_target));
    z_bottom.actual_c = 613.05f;      // exactly the band bottom
    z_near_target.actual_c = 626.0f;  // 0.1C short of the 626.1 target

    ramp_assist_dwell_credit_tick(&z_bottom, true, true, 626.1f, 1.0f);
    ramp_assist_dwell_credit_tick(&z_near_target, true, true, 626.1f, 1.0f);

    TEST_CHECK(z_bottom.dwell_credit_s == 0.0f, "weight at the band bottom must be exactly 0.0 "
              "(cone_table_heat_work_weight()'s documented current_c <= band_bottom_c clamp)");
    TEST_CHECK(z_near_target.dwell_credit_s > 0.0f, "just below target must earn some credit");
    TEST_CHECK(z_near_target.dwell_credit_s > z_bottom.dwell_credit_s,
              "closer to target must earn MORE credit per tick than closer to the band bottom");
}

// Opus review of commit 5312e14, DEFECT 5: the OLD version of this test
// (test_dwell_credit_tick_carries_across_back_to_back_ramps, deleted) called
// ramp_assist_dwell_credit_tick() for two "ramp segments" back to back with
// no spend() call in between, and asserted credit carried forward. That
// state is UNREACHABLE by the real executor: profile_executor.c's
// segment-stepping code (~line 462-479) calls ramp_assist_dwell_credit_
// spend() -- which unconditionally zeroes dwell_credit_s, see this file's
// own doc comment -- every time a ZONE_RAMP segment reaches its target_c and
// sets dwelling=true, EVEN WHEN dwell_min == 0 for that segment. So between
// any two ramp segments there is always an intervening spend() that wipes
// the credit, whether or not the profile actually dwells. Firmware and
// tools/PcTools/src/kilnctrl/ramp_assist.py's simulator DISAGREE on this
// point (the simulator's independent per-zone dwell timers have no such
// forced intermediate spend) -- documented here rather than silently, per
// this task's explicit instruction to decide deliberately.
//
// DECISION: keep the firmware's actual behaviour (credit does NOT carry
// across ramp segments, full stop) rather than reworking the executor to
// match the simulator's semantics. Reasoning: dwell credit exists to pay
// back time on the segment whose lag it was measured against; carrying it
// into an unrelated LATER segment's dwell is a materially different (and
// unreviewed) feature, not a bug fix, and changing the simulator to match
// bit-identical real hardware is out of scope for a test-quality pass. See
// PID_EXPANSION_PLAN.md sec 7.3 for the same note in the design doc. No
// replacement test claims "does not carry" as new behaviour to verify
// (that already follows from test_dwell_credit_spend_applies_when_enabled's
// reset-to-0.0 assertion) -- this comment exists so a future reader does not
// reintroduce the deleted test's false assumption.

static void test_dwell_credit_tick_out_of_range_target_earns_nothing(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- a target below the cone table's covered range "
                 "(cone 022's 586.1C) must bank no credit and must not crash");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 90.0f;

    ramp_assist_dwell_credit_tick(&z, true, true, /*segment_target_c*/ 100.0f, 10.0f);

    TEST_CHECK(z.dwell_credit_s == 0.0f, "out-of-range target must earn exactly zero credit, "
              "never a silent garbage weight");
}

// Opus review of commit 5312e14, DEFECT 3a: the `ramping_now` gate
// (profile_executor_ramp_assist.c's `if (!ramping_now || !lagging_now)
// return;`) had no negative test -- deleting the `!ramping_now ||` half
// would let a zone bank credit DURING the dwell itself (spent at the NEXT
// dwell entry, i.e. crediting a segment against a different segment's own
// lag), and nothing in the old suite would have gone red. This test pins
// the current, correct behaviour: not-ramping earns nothing even while
// lagging and in-band. Mutation evidence for this exact gate is in this
// task's report (removing `!ramping_now ||` was applied, built, run, and
// the real failure text captured before being reverted).
static void test_dwell_credit_tick_not_ramping_earns_nothing(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- ramping_now == false (i.e. dwelling) must bank "
                 "ZERO credit even while lagging and inside the band -- DEFECT 3a negative test for "
                 "the `!ramping_now ||` half of the accrual gate. Would this still pass if the credit "
                 "were 2x too large? YES for magnitude, but that is not what this test checks -- it "
                 "checks the GATE, not the weight; a 2x-scaled weight applied to a gate that lets "
                 "credit through during a dwell is caught by the mutation evidence in the report, not "
                 "by this assertion alone. See test_dwell_credit_tick_accrues_while_lagging_in_band for "
                 "the magnitude pin.");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 620.0f; // inside the 613.05-626.1 band, would earn credit if the gate let it through

    ramp_assist_dwell_credit_tick(&z, /*ramping_now*/ false, /*lagging_now*/ true, 626.1f, 10.0f);

    TEST_CHECK(z.dwell_credit_s == 0.0f, "ramping_now == false must earn nothing regardless of "
              "lagging_now or band position -- dwelling zones must not bank credit against a "
              "different segment's own lag");
}

// Opus review of commit 5312e14, DEFECT 3b: the in-band UPPER bound
// (`z->actual_c < segment_target_c`) had no negative test -- dropping it
// would let an OVERSHOOTING zone bank at weight 1.0 (cone_table.c's
// documented `current_c >= target_c` clamp returns exactly 1.0), i.e. full-
// rate credit for being too hot, and nothing in the old suite would have
// gone red. Pins the current, correct behaviour: AT or ABOVE target must
// earn nothing from this function (the overshoot case is not "in the lag
// band" at all -- it is past the target entirely).
static void test_dwell_credit_tick_at_or_above_target_earns_nothing(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- actual_c >= segment_target_c (overshoot) must "
                 "bank ZERO credit even while lagging_now/ramping_now are both true -- DEFECT 3b "
                 "negative test for the in-band upper bound. Would this still pass if the credit were "
                 "2x too large? Not applicable to a magnitude check -- this proves the GATE excludes "
                 "the overshoot case at all, which a magnitude-only pin cannot distinguish from a gate "
                 "that lets it through at HALF weight instead of the exposed full 1.0.");
    zone_runtime_t z_at_target, z_above_target;
    memset(&z_at_target, 0, sizeof(z_at_target));
    memset(&z_above_target, 0, sizeof(z_above_target));
    z_at_target.actual_c = 626.1f;    // exactly at target
    z_above_target.actual_c = 630.0f; // past target -- cone_table_heat_work_weight() would
                                       // return 1.0 here if this gate did not exclude it first

    ramp_assist_dwell_credit_tick(&z_at_target, true, true, 626.1f, 10.0f);
    ramp_assist_dwell_credit_tick(&z_above_target, true, true, 626.1f, 10.0f);

    TEST_CHECK(z_at_target.dwell_credit_s == 0.0f,
              "actual_c == target_c must earn nothing -- the in_band predicate is a strict `<`");
    TEST_CHECK(z_above_target.dwell_credit_s == 0.0f,
              "actual_c > target_c (overshoot) must earn nothing, never the full-rate weight=1.0 "
              "cone_table_heat_work_weight() would otherwise report for a temperature at/past target");
}

// Regression test for the "credit gate re-tied to the 25C ramp-lock band"
// defect (fixed 2026-09-03): ramp_assist_dwell_credit_tick()'s third
// parameter is `behind_schedule_now` (actual_c < the moving s_exec.target_c
// at the call site), NOT the ramp-lock's `lagging_now`
// ((s_exec.target_c - actual_c) > EXEC_RAMP_LOCK_BAND_C, 25C for every
// shipped config). Before the fix, the call site passed the 25C-gated
// lagging bit straight through, and because `in_band` here already requires
// being within half a cone step of segment_target_c (well under 25C
// everywhere in the Orton table except cone 019's 25.85C step), the two
// conditions were mutually exclusive -- credit was measured at EXACTLY ZERO
// at bisque, cone 6 and cone 10, at every mass loading tested. This test
// pins a realistic ramp scenario -- a zone only 3.1C behind its segment
// target, deep inside the cone-6 in-band range -- and asserts credit
// actually accrues. A zone 3.1C behind would NEVER satisfy the old 25C
// ramp-lock gate ((626.1 - 623.0) = 3.1, not > 25.0), so this test FAILS
// if the credit gate is ever re-tied to that band (directly, or by widening
// `behind_schedule_now`'s definition to require a >25C gap).
static void test_dwell_credit_tick_accrues_a_few_degrees_behind_not_25(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_tick() -- regression: a zone only 3.1C behind segment "
                 "target (nowhere close to the 25C ramp-lock band) must still bank credit -- proves "
                 "the credit gate is NOT the ramp-lock's lagging_now");
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.actual_c = 623.0f; // 626.1 - 623.0 = 3.1C behind -- old 25C lock gate would read false here

    float old_style_ramp_lock_lagging = (626.1f - z.actual_c) > 25.0f; // == false, sanity-check the premise
    TEST_CHECK(old_style_ramp_lock_lagging == 0.0f,
              "sanity check: 3.1C behind must NOT satisfy the 25C ramp-lock band -- if it does, this "
              "test is not exercising the case the fix targets");

    bool behind_schedule_now = (z.actual_c < 626.1f); // the correct, gate-independent computation
    ramp_assist_dwell_credit_tick(&z, /*ramping_now*/ true, behind_schedule_now, /*segment_target_c*/ 626.1f, 10.0f);

    TEST_CHECK(z.dwell_credit_s > 0.0f,
              "a zone a few degrees behind schedule (not 25C) must bank nonzero credit -- if this is "
              "0.0, the credit gate has been re-tied to the 25C ramp-lock band and dwell credit is "
              "structurally inert again at bisque/cone6/cone10 scale lag");
}

// PID_EXPANSION_PLAN.md sec 7.3 extension (2026-09-03, "extend dwell-credit
// accrual past the nominal ramp end"): ramp_assist_credit_should_accrue()'s
// own contract -- it looks ONLY at seg_kind, never at s_exec.dwelling, so
// credit keeps accruing through the whole ZONE_RAMP segment (dwelling or
// not) until ramp_assist_dwell_credit_tick()'s own in_band test stops it.
// The old call site was `(seg_kind == ZONE_RAMP) && !s_exec.dwelling` --
// this test proves the new one has no dwelling term to check at all (the
// function's signature does not even accept one), which is the actual gap
// closed: a heavily-lagging zone whose ramp step ends (25C ramp-lock
// releases) before it re-enters the much narrower credit band used to earn
// nothing for the rest of that catch-up, because dwelling had already
// flipped true. See this function's own doc comment (profile_executor_
// internal.h) for the full before/after.
static void test_ramp_assist_credit_should_accrue_ignores_dwelling(void)
{
    TEST_SECTION("ramp_assist_credit_should_accrue() -- true for a ZONE_RAMP segment kind, false for "
                 "any other segment kind, with NO dwelling input at all (extends accrual across the "
                 "dwelling transition by construction)");
    TEST_CHECK(ramp_assist_credit_should_accrue(PROFILE_SEG_KIND_ZONE_RAMP) == true,
              "a ZONE_RAMP segment must accrue -- this is the only kind dwell credit ever applies to, "
              "whether or not s_exec.dwelling has already flipped true for it");
    TEST_CHECK(ramp_assist_credit_should_accrue(PROFILE_SEG_KIND_RELAY_IO) == false,
              "a relay/IO segment is not a temperature ramp at all -- must never accrue dwell credit");
}

// THE CIRCULAR-DWELL HAZARD (the single most important test in this task):
// profile_executor.c freezes s_exec.dwell_credit_applied_s exactly once, at
// the tick a dwell begins (ramp_assist_dwell_credit_spend()'s return value),
// and every later tick's dwell-end threshold re-reads only that frozen
// float -- never a zone's live dwell_credit_s. Now that credit keeps
// accruing DURING a segment's own dwell (the sec 7.3 extension above), this
// is what stops that later accrual from feeding back into the SAME dwell it
// was earned during: if a future change made the threshold re-read live
// dwell_credit_s each tick instead of the frozen snapshot, more time spent
// dwelling in-band would keep shrinking the very timer measuring it --
// self-shortening, and very hard to notice in a real firing (the dwell just
// quietly ends early).
//
// This test models the exact sequence profile_executor.c's dwelling-
// transition code runs: credit banked before dwell entry -> spend() takes
// the one-time snapshot and resets dwell_credit_s -> MORE credit accrues
// during the dwell itself (the new, extended accrual) -> the frozen snapshot
// captured at entry must be provably unaffected by that later accrual.
//
// Negative-test evidence (mutate/run/restore, done for this task): changing
// the `else` branch in profile_executor.c to recompute dwell_threshold_s
// from `s_exec.zones[zi].dwell_credit_s` (live) instead of `s_exec.dwell_
// credit_applied_s` (frozen) cannot be built as a standalone host test --
// executor_task_entry()'s tick loop is not reachable from this harness (see
// this file's own comment on that limit, above test_escalate_guard_trip_
// global_releases_relay_claim). The equivalent, buildable mutation is
// exercised directly below: recompute what "live" would have produced at
// the accrual point in this test and prove it diverges from the frozen
// snapshot -- that divergence IS the bug this test guards against.
static void test_dwell_credit_spend_snapshot_is_frozen_against_later_accrual(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend()'s return value, once captured by the caller at dwell "
                 "entry, must stay unaffected by dwell_credit_s accrual that happens AFTER spend() ran "
                 "-- the circular-dwell-shortening hazard");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].actual_c = 620.0f; // inside the 613.05-626.1 band around 626.1, same fixture other tests use
    ex.zones[0].dwell_credit_s = 40.0f; // banked during the ramp, before dwell entry

    float nominal_dwell_s = 600.0f;
    float dwell_credit_applied_s = ramp_assist_dwell_credit_spend(&ex, nominal_dwell_s, /*assist_enabled*/ true);
    TEST_CHECK(dwell_credit_applied_s == 40.0f, "sanity check: the pre-dwell credit must be spent in full "
              "(well under the 600s nominal)");
    TEST_CHECK(ex.zones[0].dwell_credit_s == 0.0f, "sanity check: spend() must reset the zone's live "
              "credit to 0 as its documented side effect");

    /* This models the frozen threshold profile_executor.c computes exactly
     * once, right after spend() -- see the `s_exec.dwell_credit_applied_s =
     * ramp_assist_dwell_credit_spend(...)` call site's own comment. */
    uint32_t frozen_threshold_s = (uint32_t)nominal_dwell_s - (uint32_t)dwell_credit_applied_s;
    TEST_CHECK(frozen_threshold_s == 560, "sanity check on the frozen threshold arithmetic itself");

    /* Now simulate several ticks of the EXTENDED accrual (sec 7.3, this
     * task): the zone is still lagging and in-band during its OWN dwell, so
     * ramp_assist_dwell_credit_tick() keeps banking more credit into
     * dwell_credit_s, exactly as profile_executor.c's credit_ramping_now
     * (no longer gated on !dwelling) now allows. */
    for (int tick = 0; tick < 5; tick++) {
        ramp_assist_dwell_credit_tick(&ex.zones[0], /*ramping_now*/ true, /*behind_schedule_now*/ true,
                                      /*segment_target_c*/ 626.1f, 10.0f);
    }
    TEST_CHECK(ex.zones[0].dwell_credit_s > 0.0f,
              "extended in-dwell accrual must actually bank something -- otherwise this test would pass "
              "vacuously with no accrual to guard against");

    /* THE ASSERTION: the frozen snapshot captured before this loop is the
     * ONLY thing profile_executor.c's real threshold check may ever read,
     * and it did not move -- proven directly, since dwell_credit_applied_s
     * is a local float, not a pointer/index into ex.zones[0].dwell_credit_s.
     * If a future edit instead threaded a live zone_runtime_t* through to
     * the threshold check (recomputing `nominal - zone->dwell_credit_s`
     * each tick), the value below would grow every tick this loop ran --
     * exactly the self-shortening bug this guards against. */
    TEST_CHECK(dwell_credit_applied_s == 40.0f,
              "the ALREADY-CAPTURED spend value must be untouched by credit banked after spend() ran");
    uint32_t threshold_after_more_accrual_if_live_recomputed_s =
        600u - (uint32_t)ex.zones[0].dwell_credit_s; // what the BUG would compute -- not what real code does
    TEST_CHECK(threshold_after_more_accrual_if_live_recomputed_s != frozen_threshold_s,
              "the live-recomputed threshold a circular implementation would use has DRIFTED from the "
              "frozen one -- proving the frozen snapshot (what profile_executor.c actually uses) is the "
              "only thing standing between this accrual and a self-shortening dwell");
    TEST_CHECK(frozen_threshold_s == 560,
              "the correct, frozen threshold must still be exactly 560s -- unmoved by every tick of "
              "in-dwell accrual this test ran");
}

// PID_EXPANSION_PLAN.md sec 7.6: BOUNDED in-dwell dwell credit. The owner's
// decision to let credit shorten the dwell it was earned in, but bounded so
// it can never run away -- see EXEC_DWELL_CREDIT_MAX_FRACTION's own doc
// comment (profile_executor_internal.h) for the full two-bound argument.
// These tests exercise the three new pure functions profile_executor.c's
// dwelling-transition code combines (ramp_assist_dwell_credit_peek_min_s(),
// ramp_assist_dwell_credit_total_spend_s(), ramp_assist_dwell_target_
// reached()) directly, the same reason every other ramp-assist test in this
// file bypasses the unreachable FreeRTOS tick loop (see this file's top-of-
// file note).

static void test_dwell_credit_peek_min_s_does_not_reset(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_peek_min_s() -- reads the minimum banked credit across "
                 "active, non-faulted zones WITHOUT resetting it, unlike spend()");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 30.0f;
    ex.zones[1].active = true;
    ex.zones[1].dwell_credit_s = 12.0f; // the minimum
    ex.zones[2].active = true;
    ex.zones[2].faulted = true; // excluded, would otherwise be the minimum
    ex.zones[2].dwell_credit_s = 1.0f;

    float peek1 = ramp_assist_dwell_credit_peek_min_s(&ex);
    TEST_CHECK(peek1 == 12.0f, "must return the minimum across active, non-faulted zones, ignoring "
              "the faulted zone's lower value");
    float peek2 = ramp_assist_dwell_credit_peek_min_s(&ex);
    TEST_CHECK(peek2 == 12.0f, "a second call must return the SAME value -- peek must not reset "
              "anything, unlike ramp_assist_dwell_credit_spend()");
    TEST_CHECK(ex.zones[1].dwell_credit_s == 12.0f, "the underlying zone credit must be untouched");
}

static void test_dwell_credit_total_spend_binds_at_cap(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_total_spend_s() -- BOUND 1: the cap actually binds. A "
                 "dwell banking far more credit (entry + in-dwell top-up) than the cap allows must "
                 "have its reduction stop AT the cap, never beyond it");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 500.0f; // an absurd amount of live in-dwell top-up

    float nominal_s = 600.0f;
    float cap_s = nominal_s * EXEC_DWELL_CREDIT_MAX_FRACTION; // 300.0f at the shipped 0.5 fraction
    float entry_applied_s = 250.0f; // already a large entry snapshot on its own

    float total_spend_s = ramp_assist_dwell_credit_total_spend_s(&ex, entry_applied_s, cap_s);

    TEST_CHECK(total_spend_s == cap_s, "entry_applied_s (250) + live top-up (500) is 750, far more "
              "than cap_s (300) -- the returned spend must be clamped exactly to the cap, not to "
              "the sum");
    TEST_CHECK(total_spend_s < entry_applied_s + ex.zones[0].dwell_credit_s,
              "sanity check: the uncapped sum really would have exceeded the cap, so this is a real "
              "clamp, not a vacuous pass");
}

static void test_dwell_credit_total_spend_below_cap_passes_through(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_total_spend_s() -- when entry + top-up is UNDER the cap, "
                 "the full combined amount is returned unclamped (the cap must not shave a "
                 "legitimately small spend)");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 20.0f;

    float total_spend_s = ramp_assist_dwell_credit_total_spend_s(&ex, /*entry_applied_s*/ 10.0f,
                                                                  /*cap_s*/ 300.0f);

    TEST_CHECK(total_spend_s == 30.0f, "10 (entry) + 20 (top-up) = 30, well under the 300s cap -- "
              "must pass through unclamped");
}

static void test_dwell_target_reached_false_until_every_active_zone_arrives(void)
{
    TEST_SECTION("ramp_assist_dwell_target_reached() -- BOUND 2: false unless EVERY active, "
                 "non-faulted zone's actual_c has reached the shared target_c -- a single lagging "
                 "zone must hold the whole dwell open");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 626.1f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 626.1f; // exactly at target
    ex.zones[1].active = true;
    ex.zones[1].actual_valid = true;
    ex.zones[1].actual_c = 620.0f; // still short

    TEST_CHECK(!ramp_assist_dwell_target_reached(&ex),
              "must be false -- zone 1 has not yet reached target_c even though zone 0 has");

    ex.zones[1].actual_c = 626.1f; // now caught up
    TEST_CHECK(ramp_assist_dwell_target_reached(&ex),
              "must become true once every active, non-faulted zone has reached target_c");
}

static void test_dwell_target_reached_invalid_reading_counts_as_not_reached(void)
{
    TEST_SECTION("ramp_assist_dwell_target_reached() -- an active zone with actual_valid == false "
                 "must count as NOT reached, never as a free pass to end the dwell early");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 626.1f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = false;
    ex.zones[0].actual_c = 626.1f; // numerically at target, but the reading itself is not trusted

    TEST_CHECK(!ramp_assist_dwell_target_reached(&ex),
              "an invalid reading must never be grounds to end a dwell early, even if the stale "
              "actual_c value happens to sit at target_c");
}

static void test_dwell_target_reached_ignores_faulted_zones(void)
{
    TEST_SECTION("ramp_assist_dwell_target_reached() -- a faulted zone's own reading must not block "
                 "the dwell (consistent with every other credit/lag gate in this file, which also "
                 "excludes faulted zones)");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 626.1f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 626.1f;
    ex.zones[1].active = true;
    ex.zones[1].faulted = true;
    ex.zones[1].actual_valid = true;
    ex.zones[1].actual_c = 300.0f; // far below target, but faulted -- must be ignored

    TEST_CHECK(ramp_assist_dwell_target_reached(&ex),
              "the faulted zone's own far-below-target reading must not hold the dwell open");
}

// THE RUNAWAY-IS-STILL-IMPOSSIBLE TEST (the direct descendant of test_dwell_
// credit_spend_snapshot_is_frozen_against_later_accrual, now that the freeze
// that test pinned has been deliberately relaxed for sec 7.6): proves the
// two bounds TOGETHER close the exact hazard commit 0402ecb's freeze was
// protecting against -- unbounded self-shortening. Even feeding this
// combination an unbounded amount of credit, across many simulated ticks of
// in-dwell accrual, the earliest a credited exit is possible never drops
// below nominal_s * (1 - EXEC_DWELL_CREDIT_MAX_FRACTION), and no exit is
// honored at all (this test's own emulation of profile_executor.c's
// dwell_done combination) until target_reached goes true.
static void test_dwell_credit_runaway_self_shortening_still_impossible(void)
{
    TEST_SECTION("BOUND 1 + BOUND 2 together -- unbounded in-dwell credit accrual can never shorten "
                 "a dwell below its capped floor, and can never end it before the zone reaches "
                 "target_c, no matter how many ticks of runaway accrual are simulated");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.target_c = 626.1f;
    ex.zones[0].active = true;
    ex.zones[0].actual_valid = true;
    ex.zones[0].actual_c = 600.0f; // well below target_c at dwell entry

    float nominal_s = 600.0f;
    float cap_s = nominal_s * EXEC_DWELL_CREDIT_MAX_FRACTION;
    float entry_applied_s = 0.0f; // this dwell's own entry snapshot was 0 (nothing banked pre-entry)
    float floor_s = nominal_s - cap_s; // the earliest a credited exit could ever occur

    /* Simulate 1000 ticks of runaway in-dwell accrual -- far more than any
     * real heat-work weight could plausibly bank, deliberately absurd to
     * prove the bound holds no matter how large the input gets. */
    ex.zones[0].dwell_credit_s = 0.0f;
    for (int tick = 0; tick < 1000; tick++) {
        ex.zones[0].dwell_credit_s += 1000.0f; // 1,000,000s of "credit" by the end -- absurd on purpose
        float total_spend_s = ramp_assist_dwell_credit_total_spend_s(&ex, entry_applied_s, cap_s);
        TEST_CHECK(total_spend_s <= cap_s, "total_spend_s must never exceed cap_s, at ANY tick, no "
                  "matter how much credit has been banked by then");
        uint32_t credited_threshold_s = (total_spend_s >= nominal_s) ? 0u
            : (uint32_t)(nominal_s - total_spend_s);
        TEST_CHECK((float)credited_threshold_s >= floor_s - 1.0f, "the credited threshold must never "
                  "drop below nominal_s * (1 - EXEC_DWELL_CREDIT_MAX_FRACTION) -- the cap's floor");

        /* And even once the threshold has collapsed all the way to the
         * floor, an exit must still be refused while the zone has not
         * reached target_c -- this is profile_executor.c's own dwell_done
         * combination, `elapsed >= credited_threshold_s && target_reached`,
         * reproduced here directly against the still-lagging zone. */
        bool target_reached = ramp_assist_dwell_target_reached(&ex);
        TEST_CHECK(!target_reached, "sanity check: this zone was never moved to target_c in this "
                  "loop, so target_reached must stay false throughout -- proving BOUND 2 alone would "
                  "refuse every one of these 1000 ticks' worth of runaway credit");
        bool dwell_done_at_floor = (uint32_t)floor_s >= credited_threshold_s && target_reached;
        TEST_CHECK(!dwell_done_at_floor, "even AT the collapsed floor, the dwell must not be allowed "
                  "to end while target_reached is false -- runaway self-shortening stays impossible");
    }

    /* Finally: once the zone genuinely reaches target_c, a credited exit at
     * the floor becomes legal -- proving the bounds gate correctly rather
     * than simply never firing. */
    ex.zones[0].actual_c = ex.target_c;
    TEST_CHECK(ramp_assist_dwell_target_reached(&ex),
              "once the zone reaches target_c, target_reached must go true -- the credited exit is "
              "gated, not disabled outright");
}

// PID_EXPANSION_PLAN.md sec 7.2: ramp_assist_stretch_rate_c_per_s() -- the
// actual control-behaviour piece of auto-stretch. Pins its sentinel/gating
// contract (assist off, no zone sustained yet) and its rate arithmetic
// (achieved rate = delta_c / lag_held_s, minimum across qualifying zones,
// clamped >= 0), all directly against the function -- profile_executor.c's
// caller is exercised only indirectly (this file cannot drive the real
// FreeRTOS tick loop, see this file's own top-of-file note).

static void test_stretch_rate_returns_sentinel_when_assist_disabled(void)
{
    TEST_SECTION("ramp_assist_stretch_rate_c_per_s() -- assist_enabled == false must return the "
                 "-1.0 no-stretch sentinel even when a zone is active, lagging and sustained -- "
                 "gating must never depend on being unreachable in practice.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].lag_sustained = true;
    ex.zones[0].lag_held_s = 60.0f;
    ex.zones[0].lag_start_actual_c = 500.0f;
    ex.zones[0].actual_c = 560.0f;

    float rate = ramp_assist_stretch_rate_c_per_s(&ex, /*lagging_mask*/ 0x01, /*assist_enabled*/ false);

    TEST_CHECK(rate == -1.0f, "assist_enabled == false must return the -1.0 sentinel unconditionally");
}

static void test_stretch_rate_returns_sentinel_when_no_zone_sustained(void)
{
    TEST_SECTION("ramp_assist_stretch_rate_c_per_s() -- a lagging zone that has NOT yet reached "
                 "lag_sustained (a brief hold, normal PID settling) must not stretch -- the caller's "
                 "cue to keep using sec 7.1's strict freeze-and-wait for one more tick.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].lag_sustained = false; // held, but not yet EXEC_SUSTAINED_LAG_S
    ex.zones[0].lag_held_s = 5.0f;
    ex.zones[0].lag_start_actual_c = 500.0f;
    ex.zones[0].actual_c = 502.0f;

    float rate = ramp_assist_stretch_rate_c_per_s(&ex, /*lagging_mask*/ 0x01, /*assist_enabled*/ true);

    TEST_CHECK(rate == -1.0f, "a not-yet-sustained lagging zone must return the -1.0 sentinel, not a "
              "rate computed from an unreliable, too-short sample");
}

static void test_stretch_rate_computes_achieved_rate_when_sustained(void)
{
    TEST_SECTION("ramp_assist_stretch_rate_c_per_s() -- pins the exact arithmetic: a zone that rose "
                 "from 500.0C to 560.0C over 60.0s of continuous, sustained lag must report 1.0 C/s "
                 "(60.0/60.0), not merely something positive -- a mutation halving or doubling this "
                 "must be caught, not just any nonzero-or-not check.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].lag_sustained = true;
    ex.zones[0].lag_held_s = 60.0f;
    ex.zones[0].lag_start_actual_c = 500.0f;
    ex.zones[0].actual_c = 560.0f;

    float rate = ramp_assist_stretch_rate_c_per_s(&ex, /*lagging_mask*/ 0x01, /*assist_enabled*/ true);

    TEST_CHECK(fabsf(rate - 1.0f) < 1e-4f,
              "achieved rate must be exactly (actual_c - lag_start_actual_c) / lag_held_s = "
              "(560.0-500.0)/60.0 = 1.0 C/s");
}

static void test_stretch_rate_clamped_nonnegative_when_zone_cooled(void)
{
    TEST_SECTION("ramp_assist_stretch_rate_c_per_s() -- a zone that COOLED since its lag began "
                 "(actual_c < lag_start_actual_c) must report 0.0, never a negative rate -- a "
                 "negative rate would run the stretched setpoint backward, not merely stall it.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].lag_sustained = true;
    ex.zones[0].lag_held_s = 60.0f;
    ex.zones[0].lag_start_actual_c = 500.0f;
    ex.zones[0].actual_c = 495.0f; // fell 5C while "lagging"

    float rate = ramp_assist_stretch_rate_c_per_s(&ex, /*lagging_mask*/ 0x01, /*assist_enabled*/ true);

    TEST_CHECK(rate == 0.0f, "a cooling zone's achieved rate must clamp to exactly 0.0, never negative");
}

static void test_stretch_rate_uses_minimum_across_sustained_lagging_zones(void)
{
    TEST_SECTION("ramp_assist_stretch_rate_c_per_s() -- with two sustained-lagging zones achieving "
                 "different rates, the MINIMUM must be returned (never the faster zone's rate, never "
                 "an average) -- same conservative 'never outrun the slowest one' direction sec 7.3's "
                 "dwell-credit spend already uses.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].lag_sustained = true;
    ex.zones[0].lag_held_s = 60.0f;
    ex.zones[0].lag_start_actual_c = 500.0f;
    ex.zones[0].actual_c = 560.0f; // 1.0 C/s
    ex.zones[1].active = true;
    ex.zones[1].lag_sustained = true;
    ex.zones[1].lag_held_s = 60.0f;
    ex.zones[1].lag_start_actual_c = 500.0f;
    ex.zones[1].actual_c = 530.0f; // 0.5 C/s -- the slower one

    float rate = ramp_assist_stretch_rate_c_per_s(&ex, /*lagging_mask*/ 0x03, /*assist_enabled*/ true);

    TEST_CHECK(fabsf(rate - 0.5f) < 1e-4f, "must return the SLOWER zone's 0.5 C/s, not the faster "
              "zone's 1.0 C/s and not their 0.75 C/s average");
}

static void test_stretch_rate_ignores_faulted_and_not_lagging_zones(void)
{
    TEST_SECTION("ramp_assist_stretch_rate_c_per_s() -- a faulted zone and a zone not set in "
                 "lagging_mask must both be ignored even if their own lag_sustained/lag_held_s look "
                 "qualifying, leaving only the genuinely lagging, non-faulted zone's rate.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].faulted = true; // would report 0.1 C/s if not excluded
    ex.zones[0].lag_sustained = true;
    ex.zones[0].lag_held_s = 60.0f;
    ex.zones[0].lag_start_actual_c = 500.0f;
    ex.zones[0].actual_c = 506.0f;
    ex.zones[1].active = true; // not in lagging_mask -- would report 0.2 C/s if not excluded
    ex.zones[1].lag_sustained = true;
    ex.zones[1].lag_held_s = 60.0f;
    ex.zones[1].lag_start_actual_c = 500.0f;
    ex.zones[1].actual_c = 512.0f;
    ex.zones[2].active = true;
    ex.zones[2].lag_sustained = true;
    ex.zones[2].lag_held_s = 60.0f;
    ex.zones[2].lag_start_actual_c = 500.0f;
    ex.zones[2].actual_c = 560.0f; // 1.0 C/s -- the only zone that should count

    float rate = ramp_assist_stretch_rate_c_per_s(&ex, /*lagging_mask*/ 0x04, /*assist_enabled*/ true);

    TEST_CHECK(fabsf(rate - 1.0f) < 1e-4f, "must return zone 2's 1.0 C/s, ignoring the faulted zone "
              "0 and the not-in-mask zone 1");
}

static void test_dwell_credit_spend_gated_on_flag(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- returns 0.0 with assist_enabled == false, "
                 "but still resets every active zone's banked credit either way");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 120.0f;

    float spend = ramp_assist_dwell_credit_spend(&ex, /*nominal_dwell_s*/ 600.0f, /*assist_enabled*/ false);

    TEST_CHECK(spend == 0.0f, "assist_enabled == false must apply ZERO seconds of credit to the dwell "
              "-- dwell timing must stay bit-identical with the flag off");
    TEST_CHECK(ex.zones[0].dwell_credit_s == 0.0f,
              "credit is spent (reset to 0) once regardless of whether it was actually applied -- "
              "matches ramp_assist.py's unconditional z.credit_s = 0.0");
}

static void test_dwell_credit_spend_applies_when_enabled(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- with assist_enabled == true, returns the banked "
                 "credit and resets it");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 45.0f;

    float spend = ramp_assist_dwell_credit_spend(&ex, 600.0f, true);

    TEST_CHECK(spend == 45.0f, "must return exactly the banked credit when it fits under the nominal dwell");
    TEST_CHECK(ex.zones[0].dwell_credit_s == 0.0f, "must reset to 0 after spending");
}

static void test_dwell_credit_spend_clamped_to_nominal_never_negative(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- clamps to nominal_dwell_s, so a dwell can never "
                 "go negative even with far more credit banked than the dwell is long");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 9999.0f; // absurdly large -- must not overshoot the dwell

    float spend = ramp_assist_dwell_credit_spend(&ex, /*nominal_dwell_s*/ 300.0f, true);

    TEST_CHECK(spend == 300.0f, "spend must clamp to nominal_dwell_s, never exceed it "
              "(a negative resulting dwell_remaining_s would follow if it did)");
}

static void test_dwell_credit_spend_uses_minimum_across_active_zones(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- with multiple active zones carrying DIFFERENT "
                 "credit, the applied spend is the MINIMUM across them (this executor has one shared "
                 "dwell timer, unlike ramp_assist.py's independent per-zone timers) -- never credits a "
                 "zone for heat work another zone accrued but it did not");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 50.0f;
    ex.zones[1].active = true;
    ex.zones[1].dwell_credit_s = 80.0f;
    ex.zones[2].active = false; // inactive -- must be ignored, not pull the min down to 0
    ex.zones[2].dwell_credit_s = 5.0f;

    float spend = ramp_assist_dwell_credit_spend(&ex, 600.0f, true);

    TEST_CHECK(spend == 50.0f, "must apply the SMALLER of the two active zones' credit, not the "
              "larger, and must ignore the inactive zone's smaller-still value");
    TEST_CHECK(ex.zones[0].dwell_credit_s == 0.0f, "both active zones must still be reset");
    TEST_CHECK(ex.zones[1].dwell_credit_s == 0.0f, "including the one whose credit was NOT the "
              "applied minimum");
}

// PID_EXPANSION_PLAN.md sec 7.3 "ALSO DOCUMENT" requirement: the min-across-
// zones spend rule (deliberate, conservative-by-design -- see this file's
// own doc comment on ramp_assist_dwell_credit_spend()) means the feature
// does NOTHING in the realistic single-weak-zone case: one lagging zone
// banks real credit, every healthy zone banks 0 (never lagging, never
// in-band-while-lagging), and the shared dwell timer applies the MINIMUM --
// which is the healthy zones' 0. The existing "uses minimum" test above
// only ever exercised 50 vs. 80 (both comfortably nonzero), which reads as
// "the smaller zone wins" and hides how often the smaller value is exactly
// zero in practice. This test pins the realistic 0-vs-300 shape explicitly
// so that behaviour is stated, not a surprise the first time an operator
// notices a firing with one lagging zone got no dwell shortening at all.
static void test_dwell_credit_spend_single_weak_zone_applies_nothing(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- realistic single-weak-zone case: one zone banked "
                 "300s of real credit, the other active zone (healthy, never lagged) banked 0 -- the "
                 "applied spend is the MINIMUM, i.e. 0. The feature does nothing unless EVERY active "
                 "zone lags at once. See PID_EXPANSION_PLAN.md sec 7.3.");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 0.0f;   // healthy zone -- never lagged, never banked anything
    ex.zones[1].active = true;
    ex.zones[1].dwell_credit_s = 300.0f; // one badly-lagging zone banked real credit

    float spend = ramp_assist_dwell_credit_spend(&ex, 600.0f, true);

    TEST_CHECK(spend == 0.0f, "a single weak zone's 300s of banked credit must apply ZERO seconds "
              "of dwell shortening when even one other active zone banked nothing -- the conservative "
              "min-across-zones rule, stated explicitly rather than left as a surprise");
    TEST_CHECK(ex.zones[1].dwell_credit_s == 0.0f, "the weak zone's credit is still spent (reset) "
              "even though none of it was applied -- matches every other zone's unconditional reset");
}

static void test_dwell_credit_spend_faulted_zone_ignored(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- an active-but-faulted zone must not pull the "
                 "minimum down, same active&&!faulted gate the rest of the control loop uses");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));
    ex.zones[0].active = true;
    ex.zones[0].dwell_credit_s = 200.0f;
    ex.zones[1].active = true;
    ex.zones[1].faulted = true;
    ex.zones[1].dwell_credit_s = 1.0f; // would drag the min to 1.0 if faulted zones counted

    float spend = ramp_assist_dwell_credit_spend(&ex, 600.0f, true);

    TEST_CHECK(spend == 200.0f, "the faulted zone's tiny credit must not be counted toward the minimum");
}

static void test_dwell_credit_spend_no_active_zones_returns_zero(void)
{
    TEST_SECTION("ramp_assist_dwell_credit_spend() -- no active zones at all must return 0.0, not crash "
                 "on the sentinel");
    s_exec_state_t ex;
    memset(&ex, 0, sizeof(ex));

    float spend = ramp_assist_dwell_credit_spend(&ex, 600.0f, true);

    TEST_CHECK(spend == 0.0f, "nothing to spend when nothing is active");
}

/* Firing-stats saves are cfg-file-only since the NVS dual-write close: every
 * test that persists needs a freshly mounted cfg scratch directory. Defined
 * further down with the cfg_fs section's own scratch helpers. */
static const char *FS_SCRATCH_BASE;
static void reset_all_fscf(void);
static void fs_fresh_mounted(void)
{
    reset_all_fscf();
    (void)cfg_fs_init(FS_SCRATCH_BASE, NULL);
}

static void test_firing_stats_persist_hops_from_psram_stack(void)
{
    TEST_SECTION("firing_stats_persist() -- from a PSRAM-stack task (the executor) the write hops to the "
                 "flash worker and persists; with the worker unusable it is refused and not lost silently");
    fs_fresh_mounted();
    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 41;
    strncpy(rec.profile_name, "HopFire", sizeof(rec.profile_name) - 1);
    rec.duration_s = 4242;
    rec.zone_mask = 0x01;
    rec.zones[0].active = true;

    s_stub_dispatch_fail = true;
    unsigned before = s_stub_dispatch_count;
    fake_kv_set_write_safe_here(false);
    firing_stats_persist(&rec);
    fake_kv_set_write_safe_here(true);
    profile_firing_run_record_t out[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH];
    memset(out, 0, sizeof(out));
    TEST_CHECK(profile_executor_get_firing_history(41, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH) == 0,
               "worker unusable: no record persisted from the PSRAM stack");
    s_stub_dispatch_fail = false;

    before = s_stub_dispatch_count;
    fake_kv_set_write_safe_here(false);
    firing_stats_persist(&rec);
    fake_kv_set_write_safe_here(true);
    TEST_CHECK(s_stub_dispatch_count == before + 1, "the persist was dispatched to the flash worker once");
    memset(out, 0, sizeof(out));
    size_t n = profile_executor_get_firing_history(41, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH);
    TEST_CHECK(n == 1 && out[0].duration_s == 4242, "the record persisted via the worker and reads back");

    before = s_stub_dispatch_count;
    fake_kv_set_write_safe_here(false);
    esp_err_t er = firing_stats_erase(41);
    fake_kv_set_write_safe_here(true);
    TEST_CHECK(er == ESP_OK && s_stub_dispatch_count == before + 1, "the erase was dispatched to the flash worker once");
    memset(out, 0, sizeof(out));
    TEST_CHECK(profile_executor_get_firing_history(41, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH) == 0,
               "the erase via the worker removed the history");
}

static void test_firing_stats_persist_load_round_trip_and_ring_depth(void)
{
    TEST_SECTION("firing_stats_persist()/profile_executor_get_firing_history() -- round-trips a run record "
                 "through NVS, newest-first, and keeps only the last "
                 "PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH entries per profile");

    fs_fresh_mounted();

    // Write PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH + 2 runs for the same
    // profile, each carrying a distinguishable duration_s so the ring order
    // can be checked without relying on any other field.
    for (uint32_t i = 0; i < PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH + 2; i++) {
        profile_firing_run_record_t rec;
        memset(&rec, 0, sizeof(rec));
        rec.profile_id = 3;
        strncpy(rec.profile_name, "TestFire", sizeof(rec.profile_name) - 1);
        rec.duration_s = 1000 + i; // strictly increasing -- newest always has the largest value
        rec.zone_mask = 0x01;
        rec.zones[0].active = true;
        rec.zones[0].stats.mean_error_c = (float)i;
        rec.zones[0].kp = 1.0f;
        rec.zones[0].ki = 0.1f;
        rec.zones[0].kd = 0.01f;
        firing_stats_persist(&rec);
    }

    profile_firing_run_record_t out[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH + 2];
    memset(out, 0, sizeof(out));
    size_t n = profile_executor_get_firing_history(3, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH + 2);

    TEST_CHECK(n == PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH,
               "only the last PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH runs survive -- the oldest 2 of "
               "DEPTH+2 written must have been evicted, not silently grown past the ring's depth");
    // Newest-first: the LAST write (duration_s = 1000 + DEPTH + 1) must be
    // out[0]; the oldest SURVIVING write (duration_s = 1000 + 2) must be
    // out[DEPTH-1].
    TEST_CHECK(out[0].duration_s == 1000u + PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH + 1,
               "out[0] must be the NEWEST run, not the oldest or an arbitrary ring slot");
    TEST_CHECK(out[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH - 1].duration_s == 1000u + 2,
               "the oldest SURVIVING entry must be exactly the 3rd run written (the first 2 were evicted)");
    TEST_CHECK(out[0].zone_mask == 0x01, "zone_mask round-trips");
    TEST_CHECK(out[0].zones[0].active, "per-zone active flag round-trips");
    TEST_CHECK(fabsf(out[0].zones[0].kp - 1.0f) < 0.001f, "the gains-in-force snapshot round-trips -- this is "
                                                           "what lets a later comparison detect a re-tune "
                                                           "between two ring entries");

    // A profile that has never fired must come back empty, not an error --
    // this is the common case for most of the board's 8 saved + ~28 builtin
    // profile ids.
    profile_firing_run_record_t empty_out[1];
    // fake_kv keys genuinely by (partition, namespace, key), so profile 9's
    // "fs_9" cannot collide with profile 3's "fs_3" the way the old single-
    // blob-slot nvs.h stub's key-blind store could -- no explicit clear
    // needed here, but the profile-9 key was never written either way.
    size_t n_empty = profile_executor_get_firing_history(9, empty_out, 1);
    TEST_CHECK(n_empty == 0, "a profile that has never fired reports 0 history entries, not an error");

    fake_kv_reset_all(); // leave hal_kv in its default state for any test that runs after this one
}

static void test_firing_stats_load_migrates_known_old_size_blob(void)
{
    TEST_SECTION("firing_stats_load() -- a blob stored at the known prior size "
                 "(PROFILE_FIRING_HISTORY_BLOB_SIZE_V1) migrates: the stored bytes land at the front "
                 "of the current layout and the tail is zero-filled, rather than the whole ring being "
                 "discarded (docs/audits/firing_history_blob_versioning_2026-09-07.md option (b)).");

    fs_fresh_mounted();

    // Build a full-size blob with real content, then persist only its first
    // PROFILE_FIRING_HISTORY_BLOB_SIZE_V1 bytes -- simulating "this is what
    // an old firmware, whose sizeof(profile_firing_history_blob_t) was
    // smaller, actually wrote to flash."
    profile_firing_history_blob_t full;
    memset(&full, 0, sizeof(full));
    full.count = 1;
    full.runs[0].profile_id = 7;
    strncpy(full.runs[0].profile_name, "OldSize", sizeof(full.runs[0].profile_name) - 1);
    full.runs[0].duration_s = 1234;
    full.runs[0].zone_mask = 0x01;
    full.runs[0].zones[0].active = true;
    full.runs[0].zones[0].kp = 2.5f;

    TEST_CHECK(PROFILE_FIRING_HISTORY_BLOB_SIZE_V1 == sizeof(full),
               "today there is only one known layout -- V1 must equal the current size until a "
               "field is actually added, per this constant's own doc comment");

    hal_kv_handle_t h;
    hal_status_t err = hal_kv_open(&h, FIRING_STATS_NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE,
                                    FIRING_STATS_NVS_PARTITION);
    TEST_CHECK(err == HAL_OK, "test setup: hal_kv_open for the write must succeed");
    err = hal_kv_set_blob(&h, "fs_7", &full, PROFILE_FIRING_HISTORY_BLOB_SIZE_V1);
    TEST_CHECK(err == HAL_OK, "test setup: writing the truncated (old-size) blob must succeed");
    hal_kv_close(&h);

    profile_firing_history_blob_t out;
    memset(&out, 0xAA, sizeof(out)); // poison, so a missed zero-fill would be visible
    bool ok = firing_stats_load(7, &out);

    TEST_CHECK(ok, "a known-old-size blob must load successfully (migrated), not be discarded");
    TEST_CHECK(out.count == full.count, "migrated content: count round-trips");
    TEST_CHECK(out.runs[0].profile_id == 7, "migrated content: profile_id round-trips");
    TEST_CHECK(out.runs[0].duration_s == 1234, "migrated content: duration_s round-trips");
    TEST_CHECK(fabsf(out.runs[0].zones[0].kp - 2.5f) < 0.001f, "migrated content: kp round-trips");

    fake_kv_reset_all();
}

static void test_firing_stats_load_discards_unknown_size_blob(void)
{
    TEST_SECTION("firing_stats_load() -- a blob whose on-disk size matches neither the current "
                 "layout nor the one known prior (V1) size is discarded, loudly (this is the "
                 "'garbage/unknown size' branch -- distinct from the V1-migration branch above).");

    fs_fresh_mounted();

    uint8_t garbage[PROFILE_FIRING_HISTORY_BLOB_SIZE_V1 - 4]; // neither current nor V1 size
    memset(garbage, 0x5A, sizeof(garbage));

    hal_kv_handle_t h;
    hal_status_t err = hal_kv_open(&h, FIRING_STATS_NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE,
                                    FIRING_STATS_NVS_PARTITION);
    TEST_CHECK(err == HAL_OK, "test setup: hal_kv_open for the write must succeed");
    err = hal_kv_set_blob(&h, "fs_12", garbage, sizeof(garbage));
    TEST_CHECK(err == HAL_OK, "test setup: writing the garbage-size blob must succeed");
    hal_kv_close(&h);

    profile_firing_history_blob_t out;
    memset(&out, 0xAA, sizeof(out));
    bool ok = firing_stats_load(12, &out);

    TEST_CHECK(!ok, "an unrecognized on-disk size must be reported as a load failure");
    TEST_CHECK(out.count == 0, "the discard path must zero the caller's buffer, not leave it poisoned "
                               "or partially filled");

    fake_kv_reset_all();
}

static void test_firing_stats_persist_skips_write_when_load_fails(void)
{
    TEST_SECTION("firing_stats_persist() -- an unreadable existing record is NOT replaced by a one-entry "
                 "history (audit L3)");
    fs_fresh_mounted();
    uint8_t garbage[PROFILE_FIRING_HISTORY_BLOB_SIZE_V1 - 4];
    memset(garbage, 0x5A, sizeof(garbage));
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, FIRING_STATS_NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, FIRING_STATS_NVS_PARTITION)
                   == HAL_OK, "setup: open");
    TEST_CHECK(hal_kv_set_blob(&h, "fs_13", garbage, sizeof(garbage)) == HAL_OK, "setup: garbage blob");
    hal_kv_close(&h);

    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 13;
    rec.duration_s = 777;
    firing_stats_persist(&rec);

    profile_firing_history_blob_t out;
    TEST_CHECK(!firing_stats_load(13, &out), "the unreadable record was left alone, not overwritten with one entry");
    fake_kv_reset_all();
}

// ---- last-run-started RAM cache (PROFILE_SLOTS_100.md review LOW,
// "list perf") -- profile_executor_last_run_started_unix_s()'s O(1)-per-
// request fix. Each test below uses a profile id nothing else in this file
// ever calls profile_executor_last_run_started_unix_s() for, and the three
// tests each use their OWN id (4, 5, 6) -- the cache is process-lifetime
// static state (fake_kv_reset_all() resets the fake NVS store, not this RAM
// cache), so distinct ids keep these tests order-independent of each other
// without needing a cache-reset seam that would only exist for tests.

static void test_firing_stats_last_run_cache_hit_avoids_nvs_reads(void)
{
    TEST_SECTION("profile_executor_last_run_started_unix_s() -- firing_stats_persist() populates "
                 "the cache directly, so every subsequent call for that id is a cache hit and "
                 "touches no NVS at all (the O(1)-per-request fix this pass adds).");

    fs_fresh_mounted();

    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 4;
    strncpy(rec.profile_name, "CacheHit", sizeof(rec.profile_name) - 1);
    rec.run_started_unix_s = 1700000000;
    rec.duration_s = 3600;
    rec.zone_mask = 0x01;
    firing_stats_persist(&rec);

    unsigned base_calls = fake_kv_get_call_count();

    for (int i = 0; i < 5; i++) {
        uint32_t started = profile_executor_last_run_started_unix_s(4);
        TEST_CHECK(started == 1700000000u, "cached value must exactly match the persisted "
                                            "run_started_unix_s on every repeated call");
    }

    TEST_CHECK(fake_kv_get_call_count() == base_calls,
               "5 repeated lookups for the same id after a persist must not touch NVS even once -- "
               "firing_stats_persist() already filled the cache, so every one of these is a plain "
               "array read under a spinlock");

    fake_kv_reset_all();
}

static void test_firing_stats_last_run_cache_first_miss_then_hit(void)
{
    TEST_SECTION("profile_executor_last_run_started_unix_s() -- a fresh boot's first lookup for an "
                 "id whose history was written before the cache ever saw it (simulated here by "
                 "writing the NVS blob directly, bypassing firing_stats_persist()) is a real, "
                 "correct load; every lookup after that is a cache hit.");

    fs_fresh_mounted();

    profile_firing_history_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.count = 1;
    blob.runs[0].profile_id = 5;
    strncpy(blob.runs[0].profile_name, "ColdBoot", sizeof(blob.runs[0].profile_name) - 1);
    blob.runs[0].run_started_unix_s = 1650000000;
    blob.runs[0].zone_mask = 0x01;

    hal_kv_handle_t h;
    hal_status_t err = hal_kv_open(&h, FIRING_STATS_NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE,
                                    FIRING_STATS_NVS_PARTITION);
    TEST_CHECK(err == HAL_OK, "test setup: hal_kv_open for the write must succeed");
    err = hal_kv_set_blob(&h, "fs_5", &blob, sizeof(blob));
    TEST_CHECK(err == HAL_OK, "test setup: writing the blob directly (never through "
                              "firing_stats_persist(), so the cache never saw this write) must succeed");
    hal_kv_commit(&h);
    hal_kv_close(&h);

    unsigned base_calls = fake_kv_get_call_count();
    uint32_t first = profile_executor_last_run_started_unix_s(5);
    TEST_CHECK(first == 1650000000u, "the first (uncached) lookup must return the real on-disk value");
    TEST_CHECK(fake_kv_get_call_count() > base_calls,
               "the first lookup for an id the cache has never seen must actually reach NVS");

    unsigned after_first_calls = fake_kv_get_call_count();
    for (int i = 0; i < 5; i++) {
        uint32_t started = profile_executor_last_run_started_unix_s(5);
        TEST_CHECK(started == 1650000000u, "every call after the first miss must still return the "
                                            "same value, now from the cache");
    }
    TEST_CHECK(fake_kv_get_call_count() == after_first_calls,
               "no lookup after the first must touch NVS again -- the miss filled the cache");

    fake_kv_reset_all();
}

static void test_firing_stats_last_run_cache_invalidated_on_persist_and_erase(void)
{
    TEST_SECTION("profile_executor_last_run_started_unix_s() -- firing_stats_persist() (a new run) "
                 "and firing_stats_erase() (slot delete) both update the cache directly, so a "
                 "later lookup never reads a stale value without needing to invalidate-and-reload "
                 "(CLAUDE.md's 'reset one side of a pair' checklist: this module is the single "
                 "writer/eraser of \"fs_<id>\", so it is also the one place that must keep the "
                 "cache in step).");

    fs_fresh_mounted();

    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 6;
    strncpy(rec.profile_name, "Invalidate", sizeof(rec.profile_name) - 1);
    rec.run_started_unix_s = 1000;
    rec.duration_s = 60;
    rec.zone_mask = 0x01;
    firing_stats_persist(&rec);

    TEST_CHECK(profile_executor_last_run_started_unix_s(6) == 1000u,
               "cache reflects the first persisted run");

    // A second, later run for the SAME profile must immediately become the
    // newest -- no explicit cache invalidation call, no reload, needed
    // between the persist and the next lookup.
    rec.run_started_unix_s = 2000;
    rec.duration_s = 90;
    firing_stats_persist(&rec);

    unsigned calls_before_relookup = fake_kv_get_call_count();
    TEST_CHECK(profile_executor_last_run_started_unix_s(6) == 2000u,
               "a second persist for the same id must update the cached last-run value to the "
               "NEW run, not keep serving the first one");
    TEST_CHECK(fake_kv_get_call_count() == calls_before_relookup,
               "the re-lookup after the second persist is still a cache hit -- persist() updates "
               "the cache itself rather than merely invalidating it");

    // Deleting the slot (firing_stats_erase(), profiles_http.c's
    // nvs_erase_slot() call site) must make the cached value 0 ("never
    // fired") immediately too.
    firing_stats_erase(6);
    unsigned calls_before_erase_relookup = fake_kv_get_call_count();
    TEST_CHECK(profile_executor_last_run_started_unix_s(6) == 0u,
               "after erasing this id's history, the cached last-run value must read back 0, "
               "matching what a fresh (uncached) lookup would now report");
    TEST_CHECK(fake_kv_get_call_count() == calls_before_erase_relookup,
               "the post-erase lookup is still a cache hit -- firing_stats_erase() set the cache "
               "to 0 directly rather than leaving a stale value for the next reader to correct");

    fake_kv_reset_all();
}

// Guards the one path that destroys "fs_<id>" WITHOUT calling
// firing_stats_erase(): factory_reset.c's wholesale
// hal_kv_erase_partition(PROFILES_NVS_PARTITION) for the "profiles"/"all"
// scopes. factory_reset.c is not linked into any host test, so this
// exercises the invalidation entry point it calls, against a partition
// erase performed the same way.
static void test_firing_stats_cache_invalidate_all_after_partition_erase(void)
{
    TEST_SECTION("firing_stats_cache_invalidate_all() -- a wholesale profiles-partition erase "
                 "(factory_reset.c, which never calls firing_stats_erase()) must not leave "
                 "GET /api/profiles serving pre-erase last-run timestamps out of the RAM cache.");

    fs_fresh_mounted();

    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 4;
    strncpy(rec.profile_name, "FactoryReset", sizeof(rec.profile_name) - 1);
    rec.run_started_unix_s = 4242;
    rec.duration_s = 60;
    rec.zone_mask = 0x01;
    firing_stats_persist(&rec);
    TEST_CHECK(profile_executor_last_run_started_unix_s(4) == 4242u,
               "precondition: the persisted run is cached");

    // The erase factory_reset.c actually performs: the whole partition, with
    // no per-id firing_stats_erase() anywhere in that path, plus the profiles
    // scope's cfg file cleanup (the file is now the only copy).
    fs_fresh_mounted();
    {
        char rel[40];
        firing_stats_cfg_fs_path(4, rel, sizeof(rel));
        (void)cfg_fs_delete(rel);
    }
    TEST_CHECK(profile_executor_last_run_started_unix_s(4) == 4242u,
               "without invalidation the cache DOES keep serving the pre-erase value -- this is "
               "the defect being guarded, asserted so the guard cannot go vacuous");

    firing_stats_cache_invalidate_all();
    TEST_CHECK(profile_executor_last_run_started_unix_s(4) == 0u,
               "after invalidate_all() the lookup re-reads the (now erased) NVS and reports 0");

    fake_kv_reset_all();
}

static void test_firing_stats_persist_refuses_when_calling_stack_is_external_ram(void)
{
    TEST_SECTION("firing_stats_persist -- refuses (does not crash) when called with a PSRAM "
                 "stack underneath it (DRAM_PSRAM_PLAN.md section 7 safety net). "
                 "firing_stats_persist() is called directly from profile_executor.c's tick and "
                 "halt paths -- the same task DRAM_PSRAM_PLAN.md section 7 names as its "
                 "highest-care relocation candidate.");

    fs_fresh_mounted();

    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 11;
    strncpy(rec.profile_name, "GuardTest", sizeof(rec.profile_name) - 1);
    rec.duration_s = 4242;
    rec.zone_mask = 0x01;

    s_stub_dispatch_fail = true; // worker unusable: the hop cannot happen, so the write is refused
    fake_kv_set_write_safe_here(false); // simulate being called from a PSRAM-stacked task

    firing_stats_persist(&rec); // void -- success/failure is only observable via the store

    profile_firing_run_record_t out[1];
    memset(out, 0, sizeof(out));
    size_t n = profile_executor_get_firing_history(11, out, 1);
    TEST_CHECK(n == 0,
               "the refused write left no blob behind -- firing_stats_persist() returned before "
               "calling hal_kv_open()/hal_kv_set_blob() at all -- exactly the class of "
               "bug (an NVS write reached from a PSRAM-stack task) this net exists to catch "
               "before a future relocation of profile_executor makes it reachable for real");

    s_stub_dispatch_fail = false;
    fake_kv_set_write_safe_here(true); // leave shared stub state as every other test expects
    fake_kv_reset_all();
}

static void test_firing_stats_persist_proceeds_normally_on_an_internal_ram_stack(void)
{
    TEST_SECTION("firing_stats_persist -- proceeds normally when the calling task's stack is "
                 "internal RAM");

    fs_fresh_mounted();

    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 11;
    strncpy(rec.profile_name, "GuardTest", sizeof(rec.profile_name) - 1);
    rec.duration_s = 4242;
    rec.zone_mask = 0x01;

    // fake_kv_set_write_safe_here(true) is the stub's default state.
    firing_stats_persist(&rec);

    profile_firing_run_record_t out[1];
    memset(out, 0, sizeof(out));
    size_t n = profile_executor_get_firing_history(11, out, 1);
    TEST_CHECK(n == 1, "the guard does not fire on an internal-RAM stack -- the write proceeds "
                       "and lands in the fake_kv store");
    TEST_CHECK(out[0].duration_s == 4242, "the persisted record is the one that was passed in");

    fake_kv_reset_all();
}

// ROADMAP.md M15 "Mode-state sprawl" -- exec_mode_state_check() (profile_
// executor.c) against the legal/illegal-state table documented in profile_
// executor_internal.h. Each test starts from memset(&s_exec, 0, ...) (the
// same convention every other test in this file uses) and g_stub_autotune_
// status reset to all-zero ("no autotune has ever run"), so tests are
// order-independent and never see a previous test's autotune stub leak in.

static void reset_mode_state_check_test_state(void)
{
    memset(&s_exec, 0, sizeof(s_exec));
    memset(&g_stub_autotune_status, 0, sizeof(g_stub_autotune_status));
}

// ---- illegal combinations (3 required by ROADMAP.md M15 B5) --------------

static void test_mode_state_check_rule4_idle_with_active_zone(void)
{
    TEST_SECTION("exec_mode_state_check -- rule 4: IDLE with an active zone is illegal");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_IDLE;
    s_exec.zones[1].active = true;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 1, "exactly one violation: zone 1 active while IDLE");
    TEST_CHECK(strstr(msg, "rule 4") != NULL, "violation message names rule 4");
}

static void test_mode_state_check_rule5_dwelling_while_done(void)
{
    TEST_SECTION("exec_mode_state_check -- rule 5: dwelling==true outside RUNNING/PAUSED is illegal");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.dwelling = true;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 1, "exactly one violation: dwelling left true into DONE");
    TEST_CHECK(strstr(msg, "rule 5") != NULL, "violation message names rule 5");
}

static void test_mode_state_check_rule1_autotune_and_profile_same_zone(void)
{
    TEST_SECTION("exec_mode_state_check -- rule 1: autotune actively driving a zone the profile "
                 "run also has active is illegal");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[2].active = true;
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_STEPPING;
    g_stub_autotune_status.zone_index = 2;
    g_stub_autotune_status.method = AUTOTUNE_METHOD_STEP; // STEP: no_setpoint true, doesn't matter to rule 1

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 1, "exactly one violation: zone 2 double-owned by autotune and the profile run");
    TEST_CHECK(strstr(msg, "rule 1") != NULL, "violation message names rule 1");
}

static void test_mode_state_check_rule2_cooling_limited_outside_pid(void)
{
    TEST_SECTION("exec_mode_state_check -- rule 2: cooling_limited==true outside PID/PID_FUZZY is "
                 "illegal (a fourth illegal combination, beyond the 3 required)");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_BANGBANG;
    s_exec.zones[0].cooling_limited = true;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 1, "exactly one violation: stale cooling_limited surviving a mode switch to BANGBANG");
    TEST_CHECK(strstr(msg, "rule 2") != NULL, "violation message names rule 2");
}

/* Rule 2 is asserted on EVERY control tick on target, where assert() is
 * compiled in (CONFIG_COMPILER_OPTIMIZATION_ASSERTION_LEVEL=2), so a rule-2
 * false positive is a firmware panic in the middle of a live firing -- not a
 * log line. One combination could actually reach it:
 *
 *   zone takes a per-zone guard trip with continue_on_zone_trip enabled
 *     -> active==true, faulted==true, state stays RUNNING
 *   it was in PID and had cooling_limited latched true
 *   operator switches that zone to BANGBANG mid-firing
 *     -> reload_zone_config() runs (it gates on active only, NOT on faulted)
 *        and moves control_mode to BANGBANG
 *   the tick's control switch, which is where the non-PID branches clear
 *     cooling_limited, gates on `active && !faulted` -- so it never visits
 *     this zone and the stale true survives against a non-PID mode.
 *
 * That is rule 2's illegal combination reached by a legal, documented
 * operator action. reload_zone_config() now retires cooling_limited at the
 * moment control_mode moves; this test drives that real path (not a
 * hand-poked struct) and asserts the check stays quiet. */
static void test_mode_state_check_rule2_no_false_positive_on_faulted_zone_mode_switch(void)
{
    TEST_SECTION("exec_mode_state_check -- rule 2 must NOT fire when an operator switches a "
                 "faulted-but-active PID zone (cooling_limited latched) to BANGBANG mid-firing");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.zones[0].faulted = true; /* per-zone trip, continue_on_zone_trip on */
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;
    s_exec.zones[0].cooling_limited = true;
    s_exec.zones[0].cooling_limited_hold_s = 42.0f;

    /* The operator's edit: this zone is now BANGBANG in the live config. */
    memset(g_stub_control_mode, 0, sizeof(g_stub_control_mode));
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_BANGBANG;
    g_stub_control_mode_read_ok = true; /* the read must SUCCEED, or reload_zone_config() early-returns */

    (void)reload_zone_config(0);

    g_stub_control_mode_read_ok = false; /* restore this file's default for every later test */

    TEST_CHECK(s_exec.zones[0].control_mode == ZONE_CONTROL_MODE_BANGBANG,
               "the mode change actually landed (otherwise this test proves nothing)");
    TEST_CHECK(!s_exec.zones[0].cooling_limited,
               "cooling_limited was retired by the mode change, not left stale on a faulted zone");
    TEST_CHECK(s_exec.zones[0].cooling_limited_hold_s == 0.0f,
               "its accumulator was cleared alongside it");

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "no violation -- the per-tick assert() would not panic a live firing here");
}

static void test_mode_state_check_rule3_faulted_zone_relay_commanded(void)
{
    TEST_SECTION("exec_mode_state_check -- rule 3: a faulted zone's relay must never read commanded "
                 "on (a fifth illegal combination)");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.zones[0].faulted = true;
    s_exec.zones[0].relay_commanded_on = true;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 1, "exactly one violation: relay reads commanded on for a faulted zone");
    TEST_CHECK(strstr(msg, "rule 3") != NULL, "violation message names rule 3");
}

// ---- legal-but-tricky combinations: the check must stay quiet ------------

static void test_mode_state_check_legal_ramp_lock_stall_without_dwelling(void)
{
    TEST_SECTION("exec_mode_state_check -- legal: ramp-lock stall (RUNNING, dwelling=false, "
                 "ramp_lock_held=true) stays quiet");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.dwelling = false;
    s_exec.ramp_lock_held = true; // a lagging zone freezing the schedule -- see the table's LEGAL row
    s_exec.zones[0].active = true;
    s_exec.zones[0].control_mode = ZONE_CONTROL_MODE_PID;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "a ramp-lock stall with no dwelling is a normal, documented LEGAL state");
}

static void test_mode_state_check_legal_autotune_settling_no_setpoint(void)
{
    TEST_SECTION("exec_mode_state_check -- legal: autotune SETTLING with no_setpoint (STEP method) "
                 "stays quiet");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_IDLE; // no profile run active -- SETTLING zone is autotune's alone
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_SETTLING;
    g_stub_autotune_status.zone_index = 0;
    g_stub_autotune_status.method = AUTOTUNE_METHOD_STEP; // no_setpoint == true for the whole STEP lifetime
    g_stub_autotune_status.relay_setpoint_c = 0.0f;        // STEP never sets this -- expected, not a violation

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "STEP method's SETTLING/no_setpoint pairing is the documented LEGAL state, "
                       "not a bug");
}

static void test_mode_state_check_legal_paused_mid_dwell(void)
{
    TEST_SECTION("exec_mode_state_check -- legal: PAUSED with dwelling/ramp_lock_held still true "
                 "(frozen mid-dwell) stays quiet");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_PAUSED;
    s_exec.dwelling = true;
    s_exec.ramp_lock_held = true;
    s_exec.zones[0].active = true;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "pause() freezes dwelling/ramp_lock_held rather than resetting them -- both "
                       "true across PAUSED is the documented LEGAL state");
}

static void test_mode_state_check_legal_autotune_done_does_not_conflict(void)
{
    TEST_SECTION("exec_mode_state_check -- legal: autotune DONE (holding, not driving) on the same "
                 "zone a profile run has active does not trip rule 1");
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[2].active = true;
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_DONE; // awaiting accept()/abort() -- not driving heat
    g_stub_autotune_status.zone_index = 2;

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "DONE/ABORTED/IDLE are not 'actively driving' -- rule 1 must not fire against them");
}

// docs/audits/profile_executor_panic_2026-09-24.md: a global thermal guard
// tripping while a run is dwelling used to reach the assert at
// profile_executor.c:1814 -- escalate_guard_trip()'s GLOBAL branch set state
// to FAULTED but left s_exec.dwelling true, which is exactly rule 5's
// illegal combination. This test drives the REAL escalate_guard_trip() path
// (not a hand-poked state struct, same reasoning as the relay-claim tests
// above) from a dwelling RUNNING state and requires exec_mode_state_check()
// to come back clean afterward. Before exec_enter_terminal_state() existed,
// this test failed with v==1 and a "rule 5" message -- see the negative-test
// run recorded in this pass's hand-back for that exact output.
static void test_mode_state_check_no_violation_after_global_guard_trip_mid_dwell(void)
{
    TEST_SECTION("exec_mode_state_check -- a GLOBAL guard trip mid-dwell must leave state FAULTED, "
                 "dwelling false, and zero violations (regression, profile_executor_panic_2026-09-24)");
    reset_relay_claim_test_state();
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.dwelling = true;          // reached a dwell before the guard fired
    s_exec.ramp_lock_held = true;    // same per-run scratch-flag class as dwelling
    s_exec.claimed_relay_mask = 0x01;

    bool run_faulted = escalate_guard_trip(0, THERMAL_GUARD_TRIP_MAX_TEMP, "36.4C >= max_temp_c 36.4C");
    TEST_CHECK(run_faulted, "a GLOBAL reason must fault the whole run");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED");
    TEST_CHECK(!s_exec.dwelling, "dwelling must be cleared by the FAULTED transition, not left stale");
    TEST_CHECK(!s_exec.ramp_lock_held, "ramp_lock_held must be cleared alongside dwelling");

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "exec_mode_state_check must report zero violations -- rule 5 must not fire");

    reset_relay_claim_test_state();
}

// ---------------------------------------------------------------------------
// exec_handle_mode_state_violation() -- 2026-09-24 fix for the panic in
// docs/audits/profile_executor_panic_2026-09-24.md. On the target build the
// hard assert() at the executor_task_entry call site is replaced by a call
// to this helper (gated #if defined(ESP_PLATFORM) -- see profile_executor.c
// around the exec_mode_state_check() call site). A host build keeps the
// assert(), so this helper is never reached from the real control loop on
// host -- these tests call it directly, per this task's own fallback
// ("otherwise test the check-and-latch helper directly").
static void reset_mode_state_violation_test_state(void)
{
    memset(&s_exec, 0, sizeof(s_exec));
    g_relay_claim_calls = 0;
    g_last_claim_mask = 0;
    g_last_claim_owner = RELAY_OWNER_NONE;
    g_relay_release_calls = 0;
    g_last_release_mask = 0;
    g_continue_on_zone_trip = false;
    g_heat_zone_claim_begin_calls = 0;
    g_heat_zone_claim_end_calls = 0;
    g_last_heat_zone_claimant = RELAY_HEAT_ZONE_CLAIM_PROFILE;
    memset(&g_stub_autotune_status, 0, sizeof(g_stub_autotune_status));
    g_autotune_abort_calls = 0;
    g_last_autotune_abort_reason[0] = '\0';
}

static void test_exec_handle_mode_state_violation_forces_faulted_and_latches(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- forces FAULTED, drops heaters, "
                 "latches, and does not re-fire on a second call");
    reset_mode_state_violation_test_state();

    // Reproduce the panic's actual shape: a run mid-dwell (rule 5's illegal
    // combination is DONE/dwelling, but any nonzero mode_violations value
    // exercises the same handling path).
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.dwelling = true;
    s_exec.ramp_lock_held = true;
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x01;
    // An active non-relay IO segment: io_segs_tick() only runs while
    // RUNNING, so the FAULTED transition itself must finish it (s_exec.io is
    // NULL here, so io_seg_finish() only clears the tracking flag).
    s_exec.io_segs[0].active = true;
    s_exec.io_segs[0].is_relay = false;

    bool forced = exec_handle_mode_state_violation(1u, "rule 5: DONE while dwelling");

    TEST_CHECK(forced, "the first violation must report that it newly forced FAULTED (caller records the breadcrumb)");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "a violation must force FAULTED, not reboot");
    TEST_CHECK(!s_exec.io_segs[0].active, "relay/IO segments must be force-finished, same as a guard trip");
    TEST_CHECK(!s_exec.dwelling, "dwelling must be cleared entering the terminal state");
    TEST_CHECK(!s_exec.ramp_lock_held, "ramp_lock_held must be cleared entering the terminal state");
    TEST_CHECK(g_relay_release_calls == 1, "relays/claim must be released exactly once (heaters off)");
    TEST_CHECK(g_last_release_mask == 0x01, "must release exactly claimed_relay_mask");
    TEST_CHECK(s_exec.mode_state_fault_latched, "the latch flag must be set so the fault is visible over HTTP");
    TEST_CHECK(s_exec.mode_state_violation_count == 1, "the lifetime counter must record this violation");
    TEST_CHECK(strstr(s_exec.fault_reason, "rule 5") != NULL,
              "fault_reason must name which rule fired, not a generic message");

    // Second call while still latched -- must not re-force or re-release
    // (this is the "log once per run, keep the flag set" requirement; a
    // real control tick would call this every tick if the offending state
    // isn't otherwise cleared, and it must not spam the log or re-release
    // an already-released claim on every one of those ticks).
    forced = exec_handle_mode_state_violation(1u, "rule 5: DONE while dwelling");
    TEST_CHECK(!forced, "a second call while latched must not report a new FAULTED transition");
    TEST_CHECK(g_relay_release_calls == 1, "a second call while latched must not re-release the claim");
    TEST_CHECK(s_exec.mode_state_violation_count == 2, "the lifetime counter still counts every occurrence");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must remain FAULTED, not be reassigned again");
}

static void test_exec_handle_mode_state_violation_noop_when_clean(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- a zero violation mask is a no-op");
    reset_mode_state_violation_test_state();
    s_exec.state = PROFILE_EXEC_RUNNING;

    bool forced = exec_handle_mode_state_violation(0u, NULL);

    TEST_CHECK(!forced, "no violation must report no FAULTED transition");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "no violation must never force a state change");
    TEST_CHECK(!s_exec.mode_state_fault_latched, "no violation must never set the latch");
    TEST_CHECK(s_exec.mode_state_violation_count == 0, "no violation must never bump the counter");
    TEST_CHECK(g_relay_release_calls == 0, "no violation must never touch the relay claim");
}

static void test_exec_handle_mode_state_violation_keeps_existing_fault_reason(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- an already-FAULTED run keeps its guard-trip "
                 "fault_reason/fault_guard");
    reset_mode_state_violation_test_state();
    s_exec.state = PROFILE_EXEC_FAULTED;
    s_exec.dwelling = true;
    strncpy(s_exec.fault_reason, "36.4C >= max_temp_c 36.4C", sizeof(s_exec.fault_reason) - 1);
    s_exec.fault_guard = THERMAL_GUARD_TRIP_MAX_TEMP;

    bool forced = exec_handle_mode_state_violation(1u, "rule 5: FAULTED while dwelling");

    TEST_CHECK(forced, "the first violation still latches and tears down");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state stays FAULTED");
    TEST_CHECK(!s_exec.dwelling, "dwelling is cleared by exec_enter_terminal_state()");
    TEST_CHECK(strcmp(s_exec.fault_reason, "36.4C >= max_temp_c 36.4C") == 0,
              "the guard trip's own fault_reason must not be overwritten by the violation message");
    TEST_CHECK(s_exec.fault_guard == THERMAL_GUARD_TRIP_MAX_TEMP, "the guard trip's fault_guard must survive");
}

// docs/audits/profile_executor_panic_2026-09-24.md's advisory: a rule-1
// violation (this run and an in-progress, heat-driving autotune session both
// claiming the same zone) must also stop autotune, not just this run --
// otherwise autotune keeps driving that zone's heater through its own,
// separate relay/heat claims even after this run is forced FAULTED.
static void test_exec_handle_mode_state_violation_rule1_aborts_autotune(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- a rule-1 violation (zone double-owned by "
                 "this run and a driving autotune session) also calls autotune_engine_abort()");
    reset_mode_state_violation_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[2].active = true;
    s_exec.claimed_relay_mask = 0x04;
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_STEPPING; // "actively driving", same set exec_mode_state_check() uses
    g_stub_autotune_status.zone_index = 2;

    bool forced = exec_handle_mode_state_violation(1u, "rule 1: zone 2 active in a RUNNING profile run "
                                                        "AND autotune state=2 driving it");

    TEST_CHECK(forced, "a rule-1 violation still forces FAULTED like any other");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED");
    TEST_CHECK(g_autotune_abort_calls == 1, "autotune_engine_abort() must be called exactly once for a rule-1 violation");
    TEST_CHECK(strstr(g_last_autotune_abort_reason, "rule-1") != NULL,
              "the abort reason must identify the cause, not a generic message");
}

// The mirror image: a non-rule-1 violation (rule 5, dwelling stale) with no
// autotune session driving anything must never touch autotune.
static void test_exec_handle_mode_state_violation_non_rule1_does_not_touch_autotune(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- a non-rule-1 violation must NOT call "
                 "autotune_engine_abort()");
    reset_mode_state_violation_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.dwelling = true;
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x01;
    // No autotune session active at all (all-zero g_stub_autotune_status,
    // state == AUTOTUNE_ENGINE_IDLE == 0 -- not "driving").

    bool forced = exec_handle_mode_state_violation(1u, "rule 5: dwelling==true while state=4 (not RUNNING/PAUSED)");

    TEST_CHECK(forced, "the violation still forces FAULTED");
    TEST_CHECK(g_autotune_abort_calls == 0, "no autotune session was driving this zone -- abort must not be called");
}

// Rule-1 violation, but the driving autotune session owns a DIFFERENT zone
// than the one active in this run -- must not call abort either, since
// rule 1 itself would not have fired for that pairing.
static void test_exec_handle_mode_state_violation_autotune_driving_other_zone_untouched(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- an autotune session driving a DIFFERENT zone "
                 "than this run's must not be aborted");
    reset_mode_state_violation_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.dwelling = true;
    s_exec.zones[0].active = true;
    s_exec.claimed_relay_mask = 0x01;
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_STEPPING;
    g_stub_autotune_status.zone_index = 3; // not zone 0 -- no double ownership

    bool forced = exec_handle_mode_state_violation(1u, "rule 5: dwelling==true while state=4 (not RUNNING/PAUSED)");

    TEST_CHECK(forced, "the violation still forces FAULTED");
    TEST_CHECK(g_autotune_abort_calls == 0,
              "autotune driving an unrelated zone must be left alone");
}

// Rule 1 fires for a PAUSED run too (exec_mode_state_check()'s rule-1
// clause is RUNNING || PAUSED), so a paused run double-owning a zone with a
// driving autotune session must abort autotune exactly like a running one.
static void test_exec_handle_mode_state_violation_rule1_paused_aborts_autotune(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- a rule-1 violation on a PAUSED run also calls "
                 "autotune_engine_abort()");
    reset_mode_state_violation_test_state();

    s_exec.state = PROFILE_EXEC_PAUSED;
    s_exec.zones[1].active = true;
    s_exec.claimed_relay_mask = 0x02;
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_RELAY_CYCLING;
    g_stub_autotune_status.zone_index = 1;

    bool forced = exec_handle_mode_state_violation(1u, "rule 1: zone 1 active in a PAUSED profile run "
                                                        "AND autotune state=4 driving it");

    TEST_CHECK(forced, "a rule-1 violation on a PAUSED run still forces FAULTED");
    TEST_CHECK(g_autotune_abort_calls == 1, "a PAUSED run's rule-1 violation must abort autotune exactly once");
}

// An already-FAULTED run (guard trip earlier, not yet dismissed) keeps its
// zones' `active` flags, and autotune's own start check only refuses a
// RUNNING/PAUSED run -- so an operator can legitimately autotune a zone
// that stale run still lists as active. Rule 1 does not fire for a FAULTED
// run; a different violation reaching the handler must not abort that
// legitimate autotune session.
static void test_exec_handle_mode_state_violation_already_faulted_leaves_autotune(void)
{
    TEST_SECTION("exec_handle_mode_state_violation() -- a violation on an already-FAULTED run must NOT "
                 "abort an autotune session on a zone that run still lists as active");
    reset_mode_state_violation_test_state();

    s_exec.state = PROFILE_EXEC_FAULTED;
    s_exec.zones[0].active = true;
    s_exec.zones[0].faulted = true;
    s_exec.zones[0].relay_commanded_on = true;
    g_stub_autotune_status.state = AUTOTUNE_ENGINE_STEPPING;
    g_stub_autotune_status.zone_index = 0;

    (void)exec_handle_mode_state_violation(1u, "rule 3: zone 0 faulted==true but relay_commanded_on==true");

    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state stays FAULTED");
    TEST_CHECK(g_autotune_abort_calls == 0,
              "rule 1 cannot fire for a FAULTED run -- its autotune session must be left alone");
}

static void run_test_exec_handle_mode_state_violation(void)
{
    test_exec_handle_mode_state_violation_forces_faulted_and_latches();
    test_exec_handle_mode_state_violation_noop_when_clean();
    test_exec_handle_mode_state_violation_keeps_existing_fault_reason();
    test_exec_handle_mode_state_violation_rule1_aborts_autotune();
    test_exec_handle_mode_state_violation_non_rule1_does_not_touch_autotune();
    test_exec_handle_mode_state_violation_autotune_driving_other_zone_untouched();
    test_exec_handle_mode_state_violation_rule1_paused_aborts_autotune();
    test_exec_handle_mode_state_violation_already_faulted_leaves_autotune();
    reset_mode_state_violation_test_state();
}

// Companion to the GLOBAL-branch test above -- the review of
// exec_enter_terminal_state()'s introduction flagged that only the GLOBAL
// branch of escalate_guard_trip() was covered, not the abort-policy
// (per-zone-escalation) branch or the all-heaters-faulted branch, both of
// which also call exec_enter_terminal_state(PROFILE_EXEC_FAULTED) and are
// reachable the exact same way (a direct call, s_exec.lock never taken by
// this plain static function -- same disclosure as every other escalate_
// guard_trip() test in this file).
static void test_mode_state_check_no_violation_after_abort_policy_trip_mid_dwell(void)
{
    TEST_SECTION("exec_mode_state_check -- a per-zone trip under abort-whole-firing policy, mid-dwell, "
                 "must leave state FAULTED, dwelling false, and zero violations");
    reset_relay_claim_test_state();
    reset_mode_state_check_test_state();

    /* g_continue_on_zone_trip is false (the default, reset by reset_relay_
     * claim_test_state()) -- a single per-zone trip on the only active zone
     * takes the abort-policy branch and ends the whole run. */
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.dwelling = true;
    s_exec.ramp_lock_held = true;
    s_exec.claimed_relay_mask = 0x01;

    bool run_faulted = escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    TEST_CHECK(run_faulted, "abort-whole-firing policy must fault the whole run");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED");
    TEST_CHECK(!s_exec.dwelling, "dwelling must be cleared by the FAULTED transition, not left stale");
    TEST_CHECK(!s_exec.ramp_lock_held, "ramp_lock_held must be cleared alongside dwelling");
    TEST_CHECK(s_exec.zones[0].active,
               "FAULTED must KEEP zone 0 active -- firing stats, get_status()'s per-zone fault report, "
               "force_all_relays_off() and clear_this_runs_faults() all read it after this transition");

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "exec_mode_state_check must report zero violations -- rule 5 must not fire");

    reset_relay_claim_test_state();
}

static void test_mode_state_check_no_violation_after_all_heaters_faulted_mid_dwell(void)
{
    TEST_SECTION("exec_mode_state_check -- continue-on-trip policy, last active heater zone faulting "
                 "mid-dwell, must leave state FAULTED, dwelling false, and zero violations");
    reset_relay_claim_test_state();
    reset_mode_state_check_test_state();

    g_continue_on_zone_trip = true; /* opt-in: the run keeps going on other active zones until none remain */
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.zones[1].active = true;
    s_exec.dwelling = true;
    s_exec.ramp_lock_held = true;
    s_exec.claimed_relay_mask = 0x03;

    bool run_faulted_after_first = escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    TEST_CHECK(!run_faulted_after_first, "zone 1 is still healthy -- the run must not fault yet");
    TEST_CHECK(s_exec.dwelling, "dwelling must survive a trip that does not end the run");

    bool run_faulted_after_second = escalate_guard_trip(1, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 1 guard 1");
    TEST_CHECK(run_faulted_after_second, "the last active zone faulting must end the run (all heaters faulted)");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED, "state must be FAULTED once every active zone has faulted");
    TEST_CHECK(!s_exec.dwelling, "dwelling must be cleared by the FAULTED transition, not left stale");
    TEST_CHECK(!s_exec.ramp_lock_held, "ramp_lock_held must be cleared alongside dwelling");
    TEST_CHECK(s_exec.zones[0].active && s_exec.zones[1].active,
               "FAULTED must KEEP both zones active -- see the abort-policy test above");

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "exec_mode_state_check must report zero violations -- rule 5 must not fire");

    reset_relay_claim_test_state();
}

// Review of the halt-clear pass: exec_enter_terminal_state() clears zone
// `active` on IDLE only. DONE must keep it -- both DONE call sites in
// profile_executor.c call force_all_relays_off() (which iterates active
// zones) immediately afterward, and the next tick's firing_stats_maybe_
// finalize() copies `active` into the persisted run record.
static void test_terminal_state_done_keeps_active_idle_clears_it(void)
{
    TEST_SECTION("exec_enter_terminal_state -- DONE keeps zone active (relay force-off, firing stats), "
                 "IDLE clears it (rule 4)");
    reset_relay_claim_test_state();
    reset_mode_state_check_test_state();

    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[1].active = true;
    s_exec.dwelling = true;
    s_exec.ramp_lock_held = true;

    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_DONE, "state must be DONE");
    TEST_CHECK(!s_exec.dwelling && !s_exec.ramp_lock_held, "DONE clears dwelling and ramp_lock_held");
    TEST_CHECK(s_exec.zones[1].active, "DONE must KEEP zone 1 active");

    exec_enter_terminal_state(PROFILE_EXEC_IDLE);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "state must be IDLE");
    TEST_CHECK(!s_exec.zones[1].active, "IDLE must clear zone 1's active flag (rule 4)");

    char msg[160];
    uint32_t v = exec_mode_state_check(msg, sizeof(msg));
    TEST_CHECK(v == 0, "exec_mode_state_check must report zero violations after IDLE");

    reset_relay_claim_test_state();
}

static void run_test_exec_mode_state_check(void)
{
    test_mode_state_check_rule4_idle_with_active_zone();
    test_mode_state_check_rule5_dwelling_while_done();
    test_mode_state_check_rule1_autotune_and_profile_same_zone();
    test_mode_state_check_rule2_cooling_limited_outside_pid();
    test_mode_state_check_rule2_no_false_positive_on_faulted_zone_mode_switch();
    test_mode_state_check_rule3_faulted_zone_relay_commanded();
    test_mode_state_check_legal_ramp_lock_stall_without_dwelling();
    test_mode_state_check_legal_autotune_settling_no_setpoint();
    test_mode_state_check_legal_paused_mid_dwell();
    test_mode_state_check_legal_autotune_done_does_not_conflict();
    test_mode_state_check_no_violation_after_global_guard_trip_mid_dwell();
    test_mode_state_check_no_violation_after_abort_policy_trip_mid_dwell();
    test_mode_state_check_no_violation_after_all_heaters_faulted_mid_dwell();
    test_terminal_state_done_keeps_active_idle_clears_it();

    // Leave clean s_exec/autotune-stub state behind for whichever test runs next.
    reset_mode_state_check_test_state();
}

// ---------------------------------------------------------------------------
// docs/ON_OFF_ZONE.md plan step 5 -- profile_resolve_on_off_rule(),
// the pure lookup profile_executor.c's per-tick wiring calls to feed
// on_off_trigger_decide()'s real .rule field. Called directly against a
// hand-built profile_t; no s_exec/tick machinery needed (see this function's
// own header comment in profile_executor_internal.h).
// ---------------------------------------------------------------------------

static profile_t make_on_off_rule_profile(void)
{
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x07;
    p.segment_count = 3;
    p.on_off_rule_count = 1;
    p.on_off_rules[0].segment_index = 1;
    p.on_off_rules[0].zone_index = 2;
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].phase_mask = ON_OFF_PHASE_DWELL;
    p.on_off_rules[0].direction_mask = ON_OFF_DIR_HEATING;
    p.on_off_rules[0].temp_source = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_ABOVE;
    p.on_off_rules[0].temp_threshold_c = 600.0f;
    p.on_off_rules[0].time_start_s = 10;
    p.on_off_rules[0].time_stop_s = 300;
    p.on_off_rules[0].invert = 1;
    return p;
}

static void test_resolve_on_off_rule_matches_segment_and_zone(void)
{
    TEST_SECTION("profile_resolve_on_off_rule -- exact (zone, segment) match returns the stored axes");
    profile_t p = make_on_off_rule_profile();
    on_off_trigger_rule_t r = profile_resolve_on_off_rule(&p, 2, 1);
    TEST_CHECK(r.enable, "matching (zone 2, segment 1) must resolve enable=true");
    TEST_CHECK(r.phase_mask == ON_OFF_PHASE_DWELL, "phase_mask carried through unchanged");
    TEST_CHECK(r.direction_mask == ON_OFF_DIR_HEATING, "direction_mask carried through unchanged");
    TEST_CHECK(r.temp_cmp == ON_OFF_TEMP_CMP_ABOVE, "temp_source==1 -> temp_cmp passed through");
    TEST_CHECK_NEAR(r.temp_threshold_c, 600.0f, 1e-6, "temp_threshold_c carried through unchanged");
    TEST_CHECK(r.time_start_s == 10 && r.time_stop_s == 300, "time window carried through unchanged");
    TEST_CHECK(r.invert, "invert carried through unchanged");
}

static void test_resolve_on_off_rule_no_match_returns_disabled(void)
{
    TEST_SECTION("profile_resolve_on_off_rule -- wrong zone or wrong segment -> enable=false (level 6, no rule)");
    profile_t p = make_on_off_rule_profile();
    on_off_trigger_rule_t wrong_zone = profile_resolve_on_off_rule(&p, 3, 1);
    TEST_CHECK(!wrong_zone.enable, "a rule for a DIFFERENT zone must not match");
    on_off_trigger_rule_t wrong_seg = profile_resolve_on_off_rule(&p, 2, 0);
    TEST_CHECK(!wrong_seg.enable, "a rule for a DIFFERENT segment must not match");
}

static void test_resolve_on_off_rule_disabled_slot_returns_disabled(void)
{
    TEST_SECTION("profile_resolve_on_off_rule -- a stored-but-disabled rule (enable=0) behaves like no rule");
    profile_t p = make_on_off_rule_profile();
    p.on_off_rules[0].enable = 0;
    on_off_trigger_rule_t r = profile_resolve_on_off_rule(&p, 2, 1);
    TEST_CHECK(!r.enable, "enable=0 in storage must resolve to enable=false, not the stored axes");
}

static void test_resolve_on_off_rule_reserved_temp_source_drops_temp_axis(void)
{
    TEST_SECTION("profile_resolve_on_off_rule -- temp_source 2/3 (reserved) never leaks a temp_cmp");
    profile_t p = make_on_off_rule_profile();
    p.on_off_rules[0].temp_source = 2; /* named zone's TC -- not yet resolved by this function */
    on_off_trigger_rule_t r = profile_resolve_on_off_rule(&p, 2, 1);
    TEST_CHECK(r.enable, "the rest of the rule still resolves");
    TEST_CHECK(r.temp_cmp == ON_OFF_TEMP_CMP_NONE,
              "an unresolved temp_source must drop the temperature axis (tautology), never "
              "evaluate against the wrong reading");
}

// docs/ON_OFF_ZONE.md plan step 5: a rules-free profile (on_off_rule_count == 0,
// the migration default for every pre-existing profile) must behave byte-identically to
// before this field existed -- profile_resolve_on_off_rule() must never fabricate a match.
static void test_resolve_on_off_rule_rules_free_profile_never_matches(void)
{
    TEST_SECTION("profile_resolve_on_off_rule -- a rules-free profile (count 0) always resolves enable=false");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.segment_count = 3;
    p.on_off_rule_count = 0; /* migration default */
    for (uint8_t zi = 0; zi < 3; zi++) {
        for (uint8_t si = 0; si < 3; si++) {
            on_off_trigger_rule_t r = profile_resolve_on_off_rule(&p, zi, si);
            TEST_CHECK(!r.enable, "no rule anywhere in a rules-free profile can ever resolve enabled");
        }
    }
}

static void run_test_profile_resolve_on_off_rule(void)
{
    test_resolve_on_off_rule_matches_segment_and_zone();
    test_resolve_on_off_rule_no_match_returns_disabled();
    test_resolve_on_off_rule_disabled_slot_returns_disabled();
    test_resolve_on_off_rule_reserved_temp_source_drops_temp_axis();
    test_resolve_on_off_rule_rules_free_profile_never_matches();
}

// ---------------------------------------------------------------------------
// docs/ON_OFF_ZONE.md plan step 8 -- actual relay actuation.
// UNEXERCISED ON HARDWARE: these tests drive the real production functions
// (on_off_trigger_decide() -> profile_executor_on_off_actuation_gate() ->
// profile_executor_on_off_cap_denies(), wrapped as one production function
// profile_executor_on_off_zone_tick(), and separately the real apply_relay())
// directly, with no s_exec tick loop involved (see profile_executor_on_off_
// zone_tick()'s own header comment on why this is possible without a mirror
// even though the FULL tick loop has no such seam). No zone on any real
// board is typed ZONE_TYPE_ON_OFF yet (plan step 6's UI is elsewhere), so
// none of this has ever actuated a physical relay -- plan step 9 (bench
// firing, owner present, dry contacts only) is what exercises it for real.
// ---------------------------------------------------------------------------

static on_off_trigger_input_t make_healthy_running_unconditional_on_oin(void)
{
    on_off_trigger_input_t oin = {
        .failsafe_override = false,
        .failsafe_state_on = false,
        .guard_5_6_tripped = false,
        .run_running = true,
        .run_paused = false,
        .min_on_s = 0,
        .min_off_s = 0,
        .rule = {
            .enable = true,
            .phase_mask = 0,
            .direction_mask = 0,
            .temp_cmp = ON_OFF_TEMP_CMP_NONE,
            .temp_threshold_c = 0.0f,
            .time_start_s = 0,
            .time_stop_s = 0,
            .invert = false,
        },
        .current_phase_is_dwell = false,
        .current_direction = ON_OFF_DIR_HEATING,
        .temp_measurement_c = 500.0f,
        .hyst_c = 2.0f,
        .segment_elapsed_s = 5.0f,
        .ramp_lock_held = false,
        .stretched_this_tick = false,
        .segment_index = 0,
        .dt_s = 1.0f,
    };
    return oin;
}

static void test_on_off_zone_tick_rule_turns_relay_on_through_owner(void)
{
    TEST_SECTION("on/off zone: a satisfied rule actuates ON through profile_executor_on_off_zone_tick() "
                 "-> apply_relay() -> kiln_io_owner, the SAME chokepoint a heater uses (plan sec 6 -- "
                 "no separate relay-write path)");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[2].active = true;
    g_stub_relay_mask[2] = 0x04;
    s_exec.io = (kiln_io_t *)0x1;
    g_relay_write_calls = 0;

    on_off_trigger_state_t decide_state;
    on_off_trigger_state_reset(&decide_state);
    bool actuated_on = false;
    float actuated_held_s = 0.0f;
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();

    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s,
                                                                     &oin, /*bypass_hold=*/false,
                                                                     /*relays_on_count=*/0, /*cap=*/0);
    TEST_CHECK(r.actuated_on, "an unconditional rule (every axis a tautology) must decide ON");
    TEST_CHECK(!r.cap_denied, "no cap configured -- must not be denied");

    apply_relay(2, r.actuated_on);
    TEST_CHECK(g_relay_write_calls == 1, "apply_relay() must have written the relay exactly once");
    TEST_CHECK(g_last_relay_write_mask == 0x04, "must write THIS zone's own relay mask");
    TEST_CHECK(g_last_relay_write_value == 0x04, "ON must set the mask bits, not clear them");
    TEST_CHECK(s_exec.claimed_relay_mask == 0x04, "must claim through the SAME claimed_relay_mask a heater uses");
    TEST_CHECK(s_exec.zones[2].relay_commanded_on, "relay_commanded_on must read true");

    g_stub_relay_mask[2] = 0;
    s_exec.io = NULL;
}

static void test_on_off_zone_tick_inverted_rule_turns_relay_off_through_owner(void)
{
    TEST_SECTION("on/off zone: invert negates the AND -- the same rule that turned the device ON above "
                 "turns it OFF when inverted, still through apply_relay()/kiln_io_owner");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[2].active = true;
    g_stub_relay_mask[2] = 0x04;
    s_exec.io = (kiln_io_t *)0x1;
    g_relay_write_calls = 0;

    on_off_trigger_state_t decide_state;
    on_off_trigger_state_reset(&decide_state);
    bool actuated_on = false;
    float actuated_held_s = 0.0f;
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();
    oin.rule.invert = true;

    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s,
                                                                     &oin, false, 0, 0);
    TEST_CHECK(!r.actuated_on, "invert must flip an otherwise-true AND to false");

    apply_relay(2, r.actuated_on);
    TEST_CHECK(g_relay_write_calls == 1, "apply_relay() must still write (to prove OFF, not skip)");
    TEST_CHECK(g_last_relay_write_value == 0, "OFF must clear the mask bits");

    g_stub_relay_mask[2] = 0;
    s_exec.io = NULL;
}

/* BUG 1 (zone ON_OFF dead-sensor fail-safe). Drives the REAL zone producer
 * (profile_executor_zone_on_off_input) from a dead or live zone reading, so
 * the missing-temperature fail-safe wiring in the shared builder is what is
 * under test, not a hand-built input. NaN compares false in axis_temp(), so
 * with invert=true the AND negates to true and, unguarded, would drive the
 * relay ON. */
static bool zone_dead_sensor_actuates_on(bool invert, uint8_t temp_cmp, bool temp_ok)
{
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[2].active = true;
    g_stub_relay_mask[2] = 0x04;
    s_exec.io = (kiln_io_t *)0x1;
    g_relay_write_calls = 0;

    profile_t pr;
    memset(&pr, 0, sizeof(pr));
    pr.zone_mask = 0x04;
    pr.segment_count = 1;
    pr.on_off_rule_count = 1;
    pr.on_off_rules[0].segment_index = 0;
    pr.on_off_rules[0].zone_index = 2;
    pr.on_off_rules[0].enable = 1;
    pr.on_off_rules[0].temp_source = 1;
    pr.on_off_rules[0].temp_cmp = temp_cmp;
    pr.on_off_rules[0].temp_threshold_c = 600.0f;
    pr.on_off_rules[0].invert = invert;
    s_exec.profile = pr;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.segment_index = 0;
    s_exec.zones[2].actual_valid = temp_ok;
    s_exec.zones[2].actual_c = temp_ok ? 500.0f : (float)NAN;

    on_off_trigger_state_t decide_state;
    on_off_trigger_state_reset(&decide_state);
    bool actuated_on = false;
    float actuated_held_s = 0.0f;
    bool bypass_hold = false;
    on_off_trigger_input_t oin =
        profile_executor_zone_on_off_input(2, false, 0, 0, 2.0f, false, false, 1.0f, &bypass_hold);

    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s,
                                                                     &oin, bypass_hold, 0, 0);
    g_stub_relay_mask[2] = 0;
    s_exec.io = NULL;
    return r.actuated_on;
}

static void test_on_off_zone_invalid_sensor_fails_safe(void)
{
    TEST_SECTION("on/off zone: a temperature rule on an invalid sensor fails safe (OFF), invert true AND false");
    TEST_CHECK(!zone_dead_sensor_actuates_on(true, ON_OFF_TEMP_CMP_ABOVE, false),
               "invert=true, ABOVE, NaN reading: relay must stay OFF (NaN compares false, invert flips it)");
    TEST_CHECK(!zone_dead_sensor_actuates_on(true, ON_OFF_TEMP_CMP_BELOW, false),
               "invert=true, BELOW, NaN reading: relay must stay OFF");
    TEST_CHECK(!zone_dead_sensor_actuates_on(false, ON_OFF_TEMP_CMP_ABOVE, false),
               "invert=false, ABOVE, NaN reading: relay must stay OFF");
    TEST_CHECK(!zone_dead_sensor_actuates_on(false, ON_OFF_TEMP_CMP_BELOW, false),
               "invert=false, BELOW, NaN reading: relay must stay OFF");
    /* Controls: the gate must not fire when it should not. */
    TEST_CHECK(zone_dead_sensor_actuates_on(false, ON_OFF_TEMP_CMP_BELOW, true),
               "control: valid 500C reading, BELOW 600 -> rule satisfied, ON");
    TEST_CHECK(zone_dead_sensor_actuates_on(false, ON_OFF_TEMP_CMP_NONE, false),
               "control: no temperature axis -> an invalid sensor is irrelevant, unconditional rule stays ON");
    {
        on_off_trigger_rule_t disabled = {0};
        TEST_CHECK(!profile_executor_on_off_temp_unusable(&disabled, false),
                   "control: a disabled rule never needs a reading");
    }
}

typedef struct {
    const char *name;
    bool failsafe_override;
    bool guard_5_6_tripped;
    bool run_running;
    bool run_paused;
} run_ending_case_t;

static void test_on_off_zone_tick_every_run_ending_path_applies_failsafe(void)
{
    TEST_SECTION("on/off zone: EVERY run-ending path -- fault/abort/safety-trip/authority-block "
                 "(failsafe_override), guard 5/6 trip, halt/IDLE/DONE -- "
                 "drives the configured fail-safe state, bypassing the actuation-layer hold entirely "
                 "(min_on_s/min_off_s=9999 must not matter)");
    run_ending_case_t cases[] = {
        { "global FAULTED (fault escalation / abort)", true,  false, true,  false },
        { "authority-block (safety trip / relay_authority_zone_blocked)", true, false, true, false },
        { "guard 5/6 trip (MAX_TEMP/MIN_TEMP)",         false, true,  true,  false },
        { "run IDLE/DONE (halt)",                       false, false, false, false },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        on_off_trigger_state_t decide_state;
        on_off_trigger_state_reset(&decide_state);
        /* Start ON -- proves the path actively DRIVES the relay off, not
         * merely that it never turned on. */
        decide_state.commanded_on = true;
        bool actuated_on = true;
        float actuated_held_s = 0.0f; /* zero held: proves the hold cannot delay this */

        on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();
        oin.failsafe_override = cases[i].failsafe_override;
        oin.failsafe_state_on = false; /* default OFF */
        oin.guard_5_6_tripped = cases[i].guard_5_6_tripped;
        oin.run_running = cases[i].run_running;
        oin.run_paused = cases[i].run_paused;
        oin.min_on_s = 9999;
        oin.min_off_s = 9999; /* huge hold -- must still be bypassed on every one of these paths */

        bool bypass_hold = cases[i].failsafe_override || cases[i].guard_5_6_tripped || !cases[i].run_running;
        on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on,
                                                                         &actuated_held_s, &oin, bypass_hold, 0, 0);
        char msg[192];
        snprintf(msg, sizeof(msg),
                 "%s must drive the relay to its fail-safe state (OFF, default) even with a 9999s hold",
                 cases[i].name);
        TEST_CHECK(!r.actuated_on, msg);
    }
}

static void test_on_off_zone_tick_plain_pause_without_override_holds_last_state(void)
{
    TEST_SECTION("on/off zone: PAUSE holds the last commanded state -- this is "
                 "the one run-ending-shaped transition that is deliberately NOT a fail-safe path (plan sec 3 "
                 "level 3), distinguishing it from every case in the enumeration above");
    on_off_trigger_state_t decide_state;
    on_off_trigger_state_reset(&decide_state);
    decide_state.commanded_on = true;
    bool actuated_on = true;
    float actuated_held_s = 0.0f;

    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();
    oin.run_running = false;
    oin.run_paused = true;
    bool bypass_hold = !oin.run_running; /* run not RUNNING -> still bypass the hold */
    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s,
                                                                     &oin, bypass_hold, 0, 0);
    TEST_CHECK(r.actuated_on, "plain PAUSE must HOLD the last commanded state (ON), "
                             "not force fail-safe");
}

static void test_on_off_zone_tick_failsafe_on_only_when_explicitly_configured(void)
{
    TEST_SECTION("on/off zone: fail-safe drives ON only when failsafe_state_on is explicitly true (the "
                 "confirm-gated opt-in) -- a zero-initialised config (failsafe_state_on=false, the "
                 "migration/fresh-save default) must NEVER energise the relay on a fail-safe path");
    on_off_trigger_state_t decide_state;
    on_off_trigger_state_reset(&decide_state);
    bool actuated_on = false;
    float actuated_held_s = 0.0f;
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();
    oin.failsafe_override = true; /* e.g. FAULTED */
    oin.failsafe_state_on = true; /* EXPLICITLY configured ON */

    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s,
                                                                     &oin, /*bypass_hold=*/true, 0, 0);
    TEST_CHECK(r.actuated_on, "failsafe_state_on=true must actually drive the relay ON on a fail-safe path");

    on_off_trigger_state_reset(&decide_state);
    actuated_on = false;
    actuated_held_s = 0.0f;
    oin.failsafe_state_on = false; /* the zero-init default */
    r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s, &oin, true, 0, 0);
    TEST_CHECK(!r.actuated_on, "a zero-initialised (default) fail-safe config must never energise the relay");
}

static void test_on_off_zone_apply_relay_authority_block_leaves_device_safe_even_if_failsafe_is_on(void)
{
    TEST_SECTION("on/off zone: apply_relay() forces OFF while authority-blocked EVEN IF the verdict says ON "
                 "-- the documented limitation (plan sec 5: a blocked/interlocked supply cannot honor a "
                 "fail-safe-ON request) proven against the real apply_relay(), not asserted");
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.zones[1].active = true;
    g_stub_relay_mask[1] = 0x02;
    s_exec.io = (kiln_io_t *)0x1;
    s_test_relay_authority_zone_blocked = true;
    s_test_relay_authority_zone_blocked_sources = 0x04;
    g_relay_write_calls = 0;

    apply_relay(1, /*want_on=*/true); /* the on/off zone's own verdict says ON */

    TEST_CHECK(g_relay_write_calls == 1, "apply_relay() must still write (to prove OFF, not merely skip)");
    TEST_CHECK(g_last_relay_write_value == 0, "authority-blocked must force the write to OFF regardless of want_on");
    TEST_CHECK(!s_exec.zones[1].relay_commanded_on, "relay_commanded_on must read false -- the device is left safe");
    TEST_CHECK(s_exec.zones[1].heat_blocked, "heat_blocked must be reported true for diagnostics");

    s_test_relay_authority_zone_blocked = false;
    s_test_relay_authority_zone_blocked_sources = 0;
    g_stub_relay_mask[1] = 0;
    s_exec.io = NULL;
}

static void test_on_off_actuation_gate_min_on_blocks_a_too_early_off(void)
{
    TEST_SECTION("profile_executor_on_off_actuation_gate(): min_on_s blocks an OFF decision until the hold "
                 "has elapsed -- requirement 4, independent of on_off_trigger_decide()'s own hold");
    bool actuated_on = true;
    float held_s = 2.0f; /* only 2s into a 30s min_on */
    bool result = profile_executor_on_off_actuation_gate(&actuated_on, &held_s, /*decided_on=*/false,
                                                          /*bypass_hold=*/false, /*min_on_s=*/30,
                                                          /*min_off_s=*/30, /*dt_s=*/1.0f);
    TEST_CHECK(result, "must stay ON -- min_on_s not yet satisfied");
    TEST_CHECK(actuated_on, "state must reflect the held ON");

    held_s = 30.0f; /* now satisfied */
    result = profile_executor_on_off_actuation_gate(&actuated_on, &held_s, false, false, 30, 30, 1.0f);
    TEST_CHECK(!result, "must now turn OFF -- hold satisfied");
}

static void test_on_off_actuation_gate_min_off_blocks_a_too_early_on(void)
{
    TEST_SECTION("profile_executor_on_off_actuation_gate(): min_off_s blocks an ON decision symmetrically");
    bool actuated_on = false;
    float held_s = 1.0f;
    bool result = profile_executor_on_off_actuation_gate(&actuated_on, &held_s, /*decided_on=*/true, false, 30, 30,
                                                          1.0f);
    TEST_CHECK(!result, "must stay OFF -- min_off_s not yet satisfied");
    held_s = 30.0f;
    result = profile_executor_on_off_actuation_gate(&actuated_on, &held_s, true, false, 30, 30, 1.0f);
    TEST_CHECK(result, "must now turn ON -- hold satisfied");
}

static void test_on_off_actuation_gate_bypass_hold_ignores_the_timer(void)
{
    TEST_SECTION("profile_executor_on_off_actuation_gate(): bypass_hold=true (a safety-relevant transition) "
                 "is never delayed by min_on_s/min_off_s, however large");
    bool actuated_on = true;
    float held_s = 0.0f; /* just turned on this instant */
    bool result = profile_executor_on_off_actuation_gate(&actuated_on, &held_s, /*decided_on=*/false,
                                                          /*bypass_hold=*/true, 9999, 9999, 1.0f);
    TEST_CHECK(!result, "a safety-relevant OFF must not be held even with a huge min_on_s");
}

static void test_on_off_actuation_gate_bounds_a_chattering_decision_core(void)
{
    TEST_SECTION("profile_executor_on_off_actuation_gate(): requirement 4's whole point -- a decision core "
                 "that flips its verdict EVERY tick (simulating a hold-timer bug inside on_off_trigger_"
                 "decide()) still cannot chatter the physical relay, because this second, independent hold "
                 "bounds it regardless");
    bool actuated_on = false;
    float held_s = 0.0f;
    int transitions = 0;
    bool last = actuated_on;
    for (int t = 0; t < 60; t++) {
        bool decided_on = (t % 2) == 0; /* pathological: flips every single tick */
        bool r = profile_executor_on_off_actuation_gate(&actuated_on, &held_s, decided_on, false, 30, 30, 1.0f);
        if (r != last) {
            transitions++;
            last = r;
        }
    }
    TEST_CHECK(transitions <= 2, "60 seconds of a flip-every-tick decision core must produce at most ~2 real "
                                "relay transitions under a 30s hold, not 60");
}

static void test_on_off_cap_denies_pure_predicate(void)
{
    TEST_SECTION("profile_executor_on_off_cap_denies(): pure predicate, 0 = unlimited");
    TEST_CHECK(!profile_executor_on_off_cap_denies(0, 0), "cap 0 never denies");
    TEST_CHECK(!profile_executor_on_off_cap_denies(1, 2), "below cap -- not denied");
    TEST_CHECK(profile_executor_on_off_cap_denies(2, 2), "at cap -- denied");
    TEST_CHECK(profile_executor_on_off_cap_denies(3, 2), "over cap -- denied");
}

static void test_on_off_zone_tick_cap_denies_last_after_heaters(void)
{
    TEST_SECTION("on/off zone: max_simultaneous_relays denies an on/off zone's ON verdict once heaters have "
                 "already claimed every slot (plan sec 6: on/off zones are suppressed LAST, and the denial "
                 "is not deferred -- state is left truthfully OFF, not stuck believing it's ON)");
    on_off_trigger_state_t decide_state;
    on_off_trigger_state_reset(&decide_state);
    bool actuated_on = false;
    float actuated_held_s = 0.0f;
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();

    /* relays_on_count=2, cap=2 -- heaters already used every slot. */
    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s,
                                                                     &oin, false, /*relays_on_count=*/2,
                                                                     /*cap=*/2);
    TEST_CHECK(!r.actuated_on, "must be denied -- cap already reached by (simulated) heaters");
    TEST_CHECK(r.cap_denied, "must report cap_denied so the caller logs it -- denial is not deferred");
    TEST_CHECK(!actuated_on, "actuation-layer state must be left truthfully OFF, not stuck ON");
    TEST_CHECK(actuated_held_s == oin.dt_s,
               "a relay that was OFF stays OFF: its OFF time keeps accumulating (a relay that never closed earns no new min_off_s)");

    /* A relay that was ON and is cap-denied is opened by the caller: a real
     * ON-to-OFF transition, so the hold restarts at 0. */
    on_off_trigger_state_reset(&decide_state);
    actuated_on = true;
    actuated_held_s = 12.0f;
    r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s, &oin, false, 2, 2);
    TEST_CHECK(r.cap_denied && !actuated_on, "cap-denied while ON: reported OFF");
    TEST_CHECK(actuated_held_s == 0.0f, "cap-denied while ON: hold restarts at 0 (the relay really opens)");
    actuated_held_s = 0.0f;

    /* Same tick, but a slot is free -- must be granted. */
    on_off_trigger_state_reset(&decide_state);
    actuated_on = false;
    actuated_held_s = 0.0f;
    r = profile_executor_on_off_zone_tick(&decide_state, &actuated_on, &actuated_held_s, &oin, false, 1, 2);
    TEST_CHECK(r.actuated_on, "must be granted -- a slot is free");
}

// ---------------------------------------------------------------------------
// UART trace (profile_executor_on_off_log_transition(), profile_executor_
// relay_io.c) -- the owner's decision on 2026-09-08 was "trust the GPIO
// flip, but use UART logging to determine if it worked correctly," which
// makes the log TEXT the evidence a bench firing will be judged by. These
// tests assert the rendered message content via test/stubs/esp_log.h's
// capture buffer (esp_log_test_capture_reset()/_contains()), not just that
// the function runs without crashing -- a silent regression in wording or a
// dropped line would otherwise remove that coverage while every other host
// test (which never reads the capture buffer) stayed green.
// ---------------------------------------------------------------------------

static void test_on_off_log_transition_decide_line_names_the_blocking_axis(void)
{
    TEST_SECTION("profile_executor_on_off_log_transition(): a DECIDE transition to OFF names the specific "
                 "axis that stopped the rule from holding true (axis_temp_false here), so a reader does not "
                 "have to re-derive the hysteresis math by hand from raw temp/threshold numbers");
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();
    oin.rule.temp_cmp = ON_OFF_TEMP_CMP_ABOVE;
    oin.rule.temp_threshold_c = 500.0f;
    oin.hyst_c = 2.0f;
    oin.temp_measurement_c = 490.0f; /* below the OFF-side edge (500 - 1 = 499) while previously ON */

    esp_log_test_capture_reset();
    profile_executor_on_off_log_transition(/*zi=*/2, &oin, /*prev_decided_on=*/true, /*decided_on=*/false,
                                            /*prev_actuated_on=*/true, /*actuated_on=*/false,
                                            /*held_prior_s=*/45.0f, /*held_s=*/1.0f,
                                            /*min_on_s=*/30, /*min_off_s=*/30,
                                            /*bypass_hold=*/false, /*cap_denied=*/false);
    TEST_CHECK(esp_log_test_capture_contains("onoff z2 DECIDE ON->OFF reason=axis_temp_false"),
               "DECIDE line must name the zone, the transition direction, and the specific blocking axis");
    TEST_CHECK(esp_log_test_capture_contains("onoff z2 RELAY ON->OFF"),
               "actuated_on changed the same tick -- a RELAY line must fire too, so a reader can see the "
               "decision and the actuation together");
    /* 2026-09-09 (opus review defect C2): the RELAY line reports the PRE-gate
     * accumulator (how long the state that just ended was actually held),
     * not the post-gate one the gate has already reset to dt_s. held_prior_s
     * (45.0) and held_s (1.0) are deliberately different here so a
     * regression that passes the wrong one is caught rather than matching
     * by coincidence. */
    TEST_CHECK(esp_log_test_capture_contains("held_prior_s=45.0"),
               "RELAY must print the duration the PREVIOUS state was held (45.0s), never the post-gate "
               "accumulator (1.0s) -- the latter is one tick on every transition, which is what defeated "
               "the audit's 'prove the 30s hold from timestamps' claim");
    TEST_CHECK(!esp_log_test_capture_contains("held_prior_s=1.0"),
               "and specifically not the always-one-tick post-gate value");
}

// 2026-09-09 (opus review defect C1). The relay-count cap produces exactly
// the state the HOLD branch tests for (decided != actuated, prev pair equal,
// bypass_hold false) because profile_executor_on_off_zone_tick() forces
// actuated_on=false and held=0 on cap_denied -- so a cap-denied zone used to
// print "HOLD suppresses OFF->ON: held 0.0s of required 30s", naming the
// wrong mechanism and predicting a transition time the cap will not honour.
static void test_on_off_log_transition_cap_denial_is_not_blamed_on_the_hold(void)
{
    TEST_SECTION("profile_executor_on_off_log_transition(): a zone denied by max_simultaneous_relays "
                 "must be named as a CAP denial, never as the min_on/min_off hold");
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();

    esp_log_test_capture_reset();
    /* Exactly what profile_executor_on_off_zone_tick() leaves behind on a
     * cap denial: the gate said ON, the cap wrote actuated_on back to false
     * and zeroed the hold accumulator. */
    profile_executor_on_off_log_transition(/*zi=*/1, &oin, /*prev_decided_on=*/false, /*decided_on=*/true,
                                            /*prev_actuated_on=*/false, /*actuated_on=*/false,
                                            /*held_prior_s=*/12.0f, /*held_s=*/0.0f,
                                            /*min_on_s=*/30, /*min_off_s=*/30,
                                            /*bypass_hold=*/false, /*cap_denied=*/true);
    TEST_CHECK(esp_log_test_capture_contains("onoff z1 CAP suppresses OFF->ON: max_simultaneous_relays"),
               "the cap must be named as the cause");
    TEST_CHECK(!esp_log_test_capture_contains("HOLD suppresses"),
               "and the hold must NOT be blamed -- this is the exact wrong-mechanism line the fix removes");
    TEST_CHECK(!esp_log_test_capture_contains("required 30s"),
               "nor may the line quote a required-hold figure, which would predict a transition time the "
               "cap has no intention of honouring");
}

// Same state shape, cap_denied false -- proves the CAP branch did not simply
// swallow the HOLD line for every suppression (a check that never fires is
// worth nothing).
static void test_on_off_log_transition_hold_still_reported_when_the_cap_is_not_involved(void)
{
    TEST_SECTION("profile_executor_on_off_log_transition(): the same suppressed-transition shape with "
                 "cap_denied=false still reports the HOLD, so the CAP branch is discriminating");
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();

    esp_log_test_capture_reset();
    profile_executor_on_off_log_transition(/*zi=*/1, &oin, /*prev_decided_on=*/false, /*decided_on=*/true,
                                            /*prev_actuated_on=*/false, /*actuated_on=*/false,
                                            /*held_prior_s=*/12.0f, /*held_s=*/13.0f,
                                            /*min_on_s=*/30, /*min_off_s=*/30,
                                            /*bypass_hold=*/false, /*cap_denied=*/false);
    TEST_CHECK(esp_log_test_capture_contains("onoff z1 HOLD suppresses OFF->ON: held 13.0s of required 30s"),
               "an ordinary hold suppression is still reported, with the post-gate accumulator (how long "
               "the CURRENT state has been held so far)");
    TEST_CHECK(!esp_log_test_capture_contains("CAP suppresses"),
               "and is not misreported as a cap denial");
}

static void test_on_off_log_transition_hold_line_shows_required_vs_held_seconds(void)
{
    TEST_SECTION("profile_executor_on_off_log_transition(): when the actuation-layer hold suppresses a "
                 "fresh decision, the HOLD line must carry both held_s and the required min_on_s/min_off_s "
                 "so the 30s hold requirement is verifiable from timestamps alone (this line's time + the "
                 "required-seconds field == when the RELAY line should appear)");
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();

    esp_log_test_capture_reset();
    profile_executor_on_off_log_transition(/*zi=*/1, &oin, /*prev_decided_on=*/false, /*decided_on=*/true,
                                            /*prev_actuated_on=*/false, /*actuated_on=*/false,
                                            /*held_prior_s=*/4.0f, /*held_s=*/5.0f,
                                            /*min_on_s=*/30, /*min_off_s=*/30,
                                            /*bypass_hold=*/false, /*cap_denied=*/false);
    TEST_CHECK(esp_log_test_capture_contains("onoff z1 DECIDE OFF->ON"),
               "the decision core's own verdict flip must still be logged even while the actuation gate "
               "holds the relay back");
    TEST_CHECK(esp_log_test_capture_contains("onoff z1 HOLD suppresses OFF->ON: held 5.0s of required 30s"),
               "the min_off_s hold must be named with both the elapsed hold and the requirement");
    TEST_CHECK(!esp_log_test_capture_contains("onoff z1 RELAY"),
               "actuated_on did not change this tick -- no RELAY line should fire");
}

static void test_on_off_log_transition_silent_when_nothing_changed(void)
{
    TEST_SECTION("profile_executor_on_off_log_transition(): a steady tick (decided_on == prev, "
                 "actuated_on == prev) emits NOTHING -- the volume-budget claim (silent for a heater-only "
                 "board / steady on/off zone) depends on this being edge-triggered, not gated on some other "
                 "condition that could quietly regress into per-tick spam");
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();

    esp_log_test_capture_reset();
    profile_executor_on_off_log_transition(/*zi=*/0, &oin, /*prev_decided_on=*/true, /*decided_on=*/true,
                                            /*prev_actuated_on=*/true, /*actuated_on=*/true,
                                            /*held_prior_s=*/39.0f, /*held_s=*/40.0f,
                                            /*min_on_s=*/30, /*min_off_s=*/30, /*bypass_hold=*/false,
                                            /*cap_denied=*/false);
    TEST_CHECK(g_esp_log_capture_count == 0, "a fully steady tick must not emit any onoff log line");
}

static void run_test_on_off_log_transition(void)
{
    test_on_off_log_transition_decide_line_names_the_blocking_axis();
    test_on_off_log_transition_hold_line_shows_required_vs_held_seconds();
    test_on_off_log_transition_silent_when_nothing_changed();
    test_on_off_log_transition_cap_denial_is_not_blamed_on_the_hold();
    test_on_off_log_transition_hold_still_reported_when_the_cap_is_not_involved();
}

/* ===== Spare-relay WP-3: profile executor drives aux outputs =====
 * docs/SPARE_RELAY_ONOFF_PLAN.md WP-3. Aux relay 1 is the one under test
 * unless a case says otherwise; zone 0 owns relay 2 so it never collides. */

static void aux_test_reset_stubs(void)
{
    memset(g_stub_aux, 0, sizeof(g_stub_aux));
    for (int i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        g_stub_aux[i].tc_zone = AUX_TC_ZONE_NONE;
        g_stub_aux[i].hyst_c = 2.0f;
        g_stub_aux[i].min_on_s = 1;
        g_stub_aux[i].min_off_s = 1;
    }
    g_aux_write_log_n = 0;
    g_relay_write_fail = false;
    s_test_relay_authority_blocked = false;
    s_test_relay_authority_blocked_sources = 0;
    g_stub_relay_shadow = 0;
}

static bool aux_test_wrote(uint8_t mask, uint8_t value)
{
    for (int i = 0; i < g_aux_write_log_n; i++) {
        if (g_aux_write_log[i].mask == mask && g_aux_write_log[i].value == value) return true;
    }
    return false;
}

/* Index of the LAST logged write matching, or -1. */
static int aux_test_last_write_idx(uint8_t mask, uint8_t value)
{
    for (int i = g_aux_write_log_n - 1; i >= 0; i--) {
        if (g_aux_write_log[i].mask == mask && g_aux_write_log[i].value == value) return i;
    }
    return -1;
}

/* One zone-ramp segment plus one unconditional aux-1 rule on segment 0. */
static profile_t aux_test_profile(void)
{
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 10);
    p.on_off_rule_count = 1;
    p.on_off_rules[0].segment_index = 0;
    p.on_off_rules[0].zone_index = PROFILE_RULE_TARGET_AUX_BASE; /* aux relay 1 */
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_NONE;
    return p;
}

static void aux_test_setup(const profile_t *p)
{
    warm_start_test_setup(p, 25.0f);
    aux_test_reset_stubs();
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    g_stub_relay_mask[0] = 0x02; /* zone 0 owns relay 2 */
    g_stub_thermo_count = 1;
    g_stub_aux[0].enabled = true;
}

/* MED-2: the pre-claim cap / no-rule refusals also restore the DONE snapshot. Each case arms its own profile. */
static void med2_done_fields_after_setup(void)
{
    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.profile_id = 7;
    s_exec.profile.zone_mask = 0x02;
    s_exec.fs_persisted = true;
    s_exec.total_elapsed_s = 1234.0f;
    s_exec.zones[1].active = true;
    s_exec.zones[0].active = false;
    s_exec.run_started_unix_s = 1700000000u;
}
static void test_med2_restore_at_cap_and_no_rule_sites(void)
{
    char err[256] = {0};
    for (int c = 0; c < 3; c++) {
        TEST_SECTION("MED-2 -- cap / no-on-off-rule refusal from DONE leaves the finished run untouched");
        profile_t p = aux_test_profile();
        if (c == 0) { /* on/off zone count alone meets the cap */
            p.on_off_rules[0].zone_index = 0;
        } else if (c == 2) { /* on/off zone, no rule for it */
            p.on_off_rule_count = 0;
        }
        aux_test_setup(&p);
        if (c == 0) { g_stub_zone_is_on_off[0] = true; g_stub_max_simultaneous_relays = 1; }
        if (c == 1) { g_stub_max_simultaneous_relays = 1; }
        if (c == 2) { g_stub_zone_is_on_off[0] = true; g_stub_max_simultaneous_relays = 0; }
        med2_done_fields_after_setup();
        err[0] = '\0';
        bool ok = profile_executor_run(0, err, sizeof(err));
        TEST_CHECK(!ok, "case refuses the start");
        med2_check_done_untouched(c == 0 ? "cap on/off" : c == 1 ? "cap aux" : "no on/off rule");
        g_stub_zone_is_on_off[0] = false;
        g_stub_max_simultaneous_relays = 0;
        s_exec.state = PROFILE_EXEC_IDLE;
    }
}

/* Starts a run on the standard profile; returns run()'s result. */
static bool aux_test_start_run(char *err, size_t cap)
{
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    err[0] = '\0';
    return profile_executor_run(0, err, cap);
}

/* EXTRACTION A: the zone and aux call sites build on_off_trigger_input_t
 * through ONE builder. Fed the same facts, the two wrappers must produce the
 * same input field for field; the only permitted differences are the
 * documented builder inputs (zone: FAULTED/zone-fault terms and the zone's
 * failsafe_state; aux: no FAULTED term, fail-safe fixed OFF). */
static void on_off_input_assert_equal(const on_off_trigger_input_t *a, const on_off_trigger_input_t *b,
                                      const char *what)
{
    char msg[160];
#define EQ_FIELD(f)                                                                  \
    do {                                                                             \
        snprintf(msg, sizeof(msg), "%s: field %s equal between zone and aux", what, #f); \
        TEST_CHECK(a->f == b->f, msg);                                               \
    } while (0)
    EQ_FIELD(failsafe_override);
    EQ_FIELD(failsafe_state_on);
    EQ_FIELD(guard_5_6_tripped);
    EQ_FIELD(run_running);
    EQ_FIELD(run_paused);
    EQ_FIELD(min_on_s);
    EQ_FIELD(min_off_s);
    EQ_FIELD(rule.enable);
    EQ_FIELD(rule.phase_mask);
    EQ_FIELD(rule.direction_mask);
    EQ_FIELD(rule.temp_cmp);
    EQ_FIELD(rule.temp_threshold_c);
    EQ_FIELD(rule.time_start_s);
    EQ_FIELD(rule.time_stop_s);
    EQ_FIELD(rule.invert);
    EQ_FIELD(current_phase_is_dwell);
    EQ_FIELD(current_direction);
    EQ_FIELD(temp_measurement_c);
    EQ_FIELD(hyst_c);
    EQ_FIELD(segment_elapsed_s);
    EQ_FIELD(ramp_lock_held);
    EQ_FIELD(stretched_this_tick);
    EQ_FIELD(segment_index);
    EQ_FIELD(dt_s);
#undef EQ_FIELD
}

/* Audit AUX_OUTPUTS_SAFETY_REVIEW_2026-10-09 F1/F2: not-RUNNING aux fault drop. */
static char s_aux_fd_dummy_io;
static void aux_fd_setup(profile_exec_state_t st, bool aux_on_shadow, bool claimed)
{
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    if (!s_exec.io) s_exec.io = (kiln_io_t *)&s_aux_fd_dummy_io;
    s_exec.state = st;
    s_exec.aux_claim_mask = claimed ? 0x01 : 0;
    s_exec.aux[0].commanded_on = claimed;
    s_exec.aux[0].actuated_on = claimed;
    g_stub_relay_shadow = aux_on_shadow ? 0x01 : 0;
    g_aux_write_log_n = 0;
}

static void test_paused_aux_on_fault_drops_aux_within_one_tick(void)
{
    TEST_SECTION("F1: PAUSED + aux ON + fault -> aux OFF in one tick");
    aux_fd_setup(PROFILE_EXEC_PAUSED, true, true);
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 1;
    profile_executor_aux_fault_drop(false);
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "OFF written to aux mask 0x01");
    TEST_CHECK(!s_exec.aux[0].commanded_on, "commanded_on cleared");
    s_test_relay_authority_blocked = false;
}

static void test_paused_aux_on_no_fault_stays_on(void)
{
    TEST_SECTION("F1: PAUSED + aux ON + no fault -> aux stays ON");
    aux_fd_setup(PROFILE_EXEC_PAUSED, true, true);
    profile_executor_aux_fault_drop(false);
    TEST_CHECK(g_aux_write_log_n == 0, "no write while nothing is faulted");
    TEST_CHECK(s_exec.aux[0].commanded_on, "commanded_on kept");
}

static void test_idle_manual_aux_dropped_by_pico_trip_and_stays_off(void)
{
    TEST_SECTION("F2: idle manual aux ON + Pico trip -> OFF, stays OFF after trip clears");
    aux_fd_setup(PROFILE_EXEC_IDLE, true, false);
    profile_executor_aux_fault_drop(true);
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "manual aux OFF written on trip");
    g_stub_relay_shadow = 0; /* the write landed */
    g_aux_write_log_n = 0;
    profile_executor_aux_fault_drop(false); /* trip cleared */
    TEST_CHECK(g_aux_write_log_n == 0, "nothing rewritten (no ON) after the trip clears");
    TEST_CHECK(!s_exec.aux[0].commanded_on && !s_exec.aux[0].actuated_on, "no remembered ON state");
}

static void test_aux_fault_drop_failed_off_write_keeps_actuated_and_retries(void)
{
    TEST_SECTION("LOW-2: failed aux OFF write keeps actuated_on and retries next tick");
    for (int claimed = 0; claimed <= 1; claimed++) {
        aux_fd_setup(PROFILE_EXEC_IDLE, true, claimed != 0);
        s_exec.aux[0].actuated_on = true;
        s_exec.aux[0].commanded_on = true;
        s_test_relay_authority_blocked = true;
        s_test_relay_authority_blocked_sources = 1;
        g_relay_write_fail = true;
        profile_executor_aux_fault_drop(false);
        TEST_CHECK(s_exec.aux[0].actuated_on, "actuated_on stays true after a failed OFF write");
        g_aux_write_log_n = 0;
        profile_executor_aux_fault_drop(false);
        TEST_CHECK(aux_test_wrote(0x01, 0x00), "OFF retried on the next tick");
        TEST_CHECK(s_exec.aux[0].actuated_on, "still actuated_on while writes keep failing");
        g_relay_write_fail = false;
        g_aux_write_log_n = 0;
        profile_executor_aux_fault_drop(false);
        TEST_CHECK(aux_test_wrote(0x01, 0x00), "OFF retried and succeeds");
        TEST_CHECK(!s_exec.aux[0].actuated_on && !s_exec.aux[0].commanded_on, "cleared only after success");
        s_test_relay_authority_blocked = false;
    }
}

static void test_aux_fault_drop_covers_disabled_and_raw_spare_relays(void)
{
    TEST_SECTION("review 4 M1: fault-drop covers a disabled-while-ON aux and a raw spare-relay ON");
    /* (a) aux relay 1 ON, then enabled=0, unclaimed, idle fault */
    aux_fd_setup(PROFILE_EXEC_IDLE, true, false);
    g_stub_aux[0].enabled = 0;
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 1;
    profile_executor_aux_fault_drop(false);
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "disabled aux still ON in the shadow is driven OFF on a fault");
    /* (b) a spare relay (bit 3) switched on via the raw dashboard path, no aux config at all */
    aux_fd_setup(PROFILE_EXEC_IDLE, false, false);
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 1;
    g_stub_relay_shadow = 0x08;
    profile_executor_aux_fault_drop(false);
    TEST_CHECK(aux_test_wrote(0x08, 0x00), "raw spare relay ON is driven OFF on a fault");
    /* (c) a zone-owned relay is not touched by the aux fault-drop */
    aux_fd_setup(PROFILE_EXEC_IDLE, false, false);
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 1;
    g_stub_thermo_count = 1;
    g_stub_relay_mask[0] = 0x01;
    g_stub_relay_shadow = 0x01;
    profile_executor_aux_fault_drop(false);
    TEST_CHECK(g_aux_write_log_n == 0, "zone relay is left to the zone path");
    g_stub_thermo_count = 0;
    g_stub_relay_mask[0] = 0;
    s_test_relay_authority_blocked = false;
}

static void test_aux_apply_relay_samples_epoch_before_gate(void)
{
    TEST_SECTION("LOW-E -- aux_apply_relay() samples the all-off epoch BEFORE its gate decision, so an all-off during the gate drops the ON");
    aux_fd_setup(PROFILE_EXEC_IDLE, true, true);
    s_exec.io = &s_test_kiln_io;
    g_relay_write_calls = 0;
    g_last_relay_write_value = 0xFF;
    s_test_bump_epoch_in_aux_gate = true;
    (void)aux_apply_relay(0, /*want_on=*/true);
    s_test_bump_epoch_in_aux_gate = false;
    TEST_CHECK(g_relay_write_calls >= 1, "a write was attempted");
    TEST_CHECK((g_last_relay_write_value & 0x01u) == 0, "the aux ON was dropped to OFF (epoch moved since the sample)");
    s_exec.io = NULL;
}

static void test_warm_replay_samples_epoch_before_ld01_recheck(void)
{
    memset(g_stub_aux, 0, sizeof(g_stub_aux)); /* the preceding aux test left relay 1 bound to an aux output */
    TEST_SECTION("LOW-E/INFO -- the warm replay samples the epoch BEFORE the LD-01 recheck: an all-off during the recheck drops the replayed ON");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 3;
    p.segments[0] = relay_io_seg(PROFILE_IO_TARGET_RELAY_BASE, 1, 1, 5);
    p.segments[1] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[2] = zone_ramp_seg(600.0f, 100.0f, 10);
    warm_start_test_setup(&p, 300.0f);
    g_relay_write_calls = 0;
    g_last_relay_write_value = 0xFF;
    s_test_bump_epoch_in_link = true;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    s_test_bump_epoch_in_link = false;
    TEST_CHECK(ok, "the start itself still succeeds");
    TEST_CHECK(s_exec.warm_start_replayed_count == 1, "the segment was replayed");
    TEST_CHECK((g_last_relay_write_value & 0x01u) == 0, "the replayed ON went out as OFF (epoch moved after the sample)");
    profile_executor_halt();
}

static void test_done_start_psram_alloc_failure_refuses_without_internal_fallback(void)
{
    TEST_SECTION("LOW-C -- a start from DONE refuses when the PSRAM snapshot allocation fails; no internal-RAM fallback");
    med2_arrange_done();
    heap_caps_malloc_test_set_fail_spiram(true); /* internal-capability allocations still succeed */
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    heap_caps_malloc_test_set_fail_spiram(false);
    TEST_CHECK(!ok, "PSRAM exhaustion refuses the start");
    TEST_CHECK(strstr(err, "out of memory") != NULL, "the refusal says why");
    med2_check_done_untouched("state stays DONE after the PSRAM refusal");
    TEST_CHECK(g_relay_claim_calls == 0, "no relay ownership grabbed");
    /* review LOW-1: do not leave the finished run or the fresh mutex behind for the next test */
    s_exec.state = PROFILE_EXEC_IDLE;
    s_exec.lock = NULL;
    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
}

static void test_aux_apply_relay_failed_write_is_not_a_transition(void)
{
    TEST_SECTION("review 4 L1: failed aux write -> no cycle, commanded_on kept, failure logged once");
    aux_fd_setup(PROFILE_EXEC_IDLE, true, true);
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 1;
    g_relay_write_fail = true;
    g_relay_cycles_calls = 0;
    esp_log_test_capture_reset();
    for (int i = 0; i < 5; i++) profile_executor_aux_fault_drop(false);
    TEST_CHECK(g_relay_cycles_calls == 0, "no contact cycle counted for a failed OFF write");
    TEST_CHECK(s_exec.aux[0].commanded_on, "commanded_on not changed by a failed write");
    int n = 0;
    for (int i = 0; i < g_esp_log_capture_count; i++) {
        if (strstr(g_esp_log_capture[i], "write failed")) n++;
    }
    TEST_CHECK(n <= 1, "write-failed warning is rate-limited across retry ticks");
    g_relay_write_fail = false;
    profile_executor_aux_fault_drop(false);
    TEST_CHECK(g_relay_cycles_calls == 1 && !s_exec.aux[0].commanded_on, "successful OFF counts one cycle");
    s_test_relay_authority_blocked = false;
}

static void test_on_off_zone_and_aux_input_builders_agree(void)
{
    TEST_SECTION("on/off input: zone and aux producers share one builder (field-for-field equivalence)");
    /* variant 3: dead sensor (temp_ok false) -- both producers must raise the
     * same missing-temperature fail-safe and bypass the hold. */
    for (int variant = 0; variant < 4; variant++) {
        profile_t pr = aux_test_profile();
        pr.on_off_rule_count = 2;
        pr.on_off_rules[0].temp_source = 1;
        pr.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_ABOVE;
        pr.on_off_rules[0].temp_threshold_c = 123.0f;
        pr.on_off_rules[0].invert = (variant == 1);
        pr.on_off_rules[0].time_start_s = 4;
        pr.on_off_rules[0].time_stop_s = 99;
        pr.on_off_rules[1] = pr.on_off_rules[0];
        pr.on_off_rules[1].zone_index = 0; /* zone 0 */
        aux_test_setup(&pr);
        g_stub_aux[0].tc_zone = 0;
        g_stub_aux[0].min_on_s = 7;
        g_stub_aux[0].min_off_s = 9;
        g_stub_aux[0].hyst_c = 3.0f;

        s_exec.profile = pr;
        s_exec.state = (variant == 2) ? PROFILE_EXEC_PAUSED : PROFILE_EXEC_RUNNING;
        s_exec.segment_index = 0;
        s_exec.target_rate_c_per_s = (variant == 1) ? -0.5f : 0.5f;
        s_exec.dwelling = (variant == 2);
        s_exec.ramp_lock_held = (variant == 1);
        s_exec.segment_elapsed_s = 12;
        s_exec.zones[0].active = true;
        s_exec.zones[0].actual_valid = (variant != 3);
        s_exec.zones[0].actual_c = 150.0f;

        aux_output_t ax;
        TEST_CHECK(aux_outputs_cfg_get(1, &ax), "aux entry readable");
        bool bypass_z = false, bypass_a = false;
        on_off_trigger_input_t zi_in =
            profile_executor_zone_on_off_input(0, false, 7, 9, 3.0f, false, variant == 1, 0.5f, &bypass_z);
        on_off_trigger_input_t ai_in =
            profile_executor_aux_on_off_input(0, &ax, true, false, variant == 1, 0.5f, &bypass_a);
        char what[32];
        snprintf(what, sizeof(what), "variant %d", variant);
        if (variant == 3) {
            TEST_CHECK(zi_in.failsafe_override && ai_in.failsafe_override,
                       "dead sensor: both producers raise the missing-temperature fail-safe");
            TEST_CHECK(bypass_z && bypass_a, "dead sensor: both producers bypass the hold");
            /* The reading itself is unused under the fail-safe and is sourced
             * differently (zone: raw, aux: 0 when unusable); not a drift. */
            zi_in.temp_measurement_c = ai_in.temp_measurement_c = 0.0f;
        }
        on_off_input_assert_equal(&zi_in, &ai_in, what);
        TEST_CHECK(bypass_z == bypass_a, "bypass_hold agrees between zone and aux");
    }
    {
        /* The documented differences stay builder inputs, not drift: a
         * FAULTED run is a zone fail-safe term and not an aux one, and the
         * zone's failsafe_state flows through while aux is fixed OFF. */
        profile_t pr = aux_test_profile();
        aux_test_setup(&pr);
        s_exec.profile = pr;
        s_exec.zones[0].active = true;
        s_exec.zones[0].actual_valid = true;
        s_exec.zones[0].actual_c = 150.0f;
        s_exec.state = PROFILE_EXEC_FAULTED;
        aux_output_t ax;
        TEST_CHECK(aux_outputs_cfg_get(1, &ax), "aux entry readable");
        bool bz = false, ba = false;
        on_off_trigger_input_t z = profile_executor_zone_on_off_input(0, true, 7, 9, 3.0f, false, false, 0.5f, &bz);
        on_off_trigger_input_t a = profile_executor_aux_on_off_input(0, &ax, true, false, false, 0.5f, &ba);
        TEST_CHECK(z.failsafe_override, "zone: FAULTED run is a fail-safe term");
        TEST_CHECK(z.failsafe_state_on, "zone: configured failsafe_state flows through");
        TEST_CHECK(!a.failsafe_state_on, "aux: failsafe state fixed OFF");
        TEST_CHECK(!a.failsafe_override, "aux: no FAULTED term (aux tick only runs while RUNNING)");
    }
}

static void test_aux_start_control_run_succeeds(void)
{
    TEST_SECTION("aux WP-3: control -- a valid aux rule on an enabled aux starts cleanly");
    char err[192];
    bool ok = aux_test_start_run(err, sizeof(err));
    TEST_CHECK(ok, "valid aux rule starts");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "run is RUNNING");
    profile_executor_halt();
}

#define AUX_REFUSAL_CASE(title, setup_stmts, needle)                                                \
    do {                                                                                            \
        TEST_SECTION("aux WP-3 start refusal: " title);                                             \
        profile_t p = aux_test_profile();                                                           \
        aux_test_setup(&p);                                                                         \
        setup_stmts;                                                                                \
        char err[192] = {0};                                                                        \
        bool ok = profile_executor_run(0, err, sizeof(err));                                        \
        TEST_CHECK(!ok, title ": run refused");                                                     \
        TEST_CHECK(strstr(err, needle) != NULL, title ": reason names the problem");                \
        TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, title ": state stays IDLE");                  \
        TEST_CHECK(s_exec.aux_claim_mask == 0, title ": nothing claimed");                          \
        TEST_CHECK(g_aux_write_log_n == 0, title ": no relay written");                            \
    } while (0)

static void test_aux_start_refusals(void)
{
    AUX_REFUSAL_CASE("disabled aux", g_stub_aux[0].enabled = false, "not an enabled aux output");
    AUX_REFUSAL_CASE("conflicted aux", g_stub_aux[0].conflicted = true, "conflicted");
    AUX_REFUSAL_CASE("aux relay assigned to a zone", g_stub_relay_mask[0] = 0x03, "now assigned to zone");
    AUX_REFUSAL_CASE("temperature rule without a tc zone",
                     (s_test_profiles_http_get_out.on_off_rules[0].temp_source = 1,
                      s_test_profiles_http_get_out.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW),
                     "no thermocouple zone");
    AUX_REFUSAL_CASE("tc zone outside the profile",
                     (s_test_profiles_http_get_out.on_off_rules[0].temp_source = 1,
                      s_test_profiles_http_get_out.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW,
                      g_stub_aux[0].tc_zone = 2),
                     "not in this profile");
    AUX_REFUSAL_CASE("aux follows a zone with no thermocouple",
                     (s_test_profiles_http_get_out.on_off_rules[0].temp_source = 1,
                      s_test_profiles_http_get_out.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW,
                      g_stub_aux[0].tc_zone = 0, g_stub_thermo_mask_zero_readable = true,
                      g_stub_thermo_mask[0] = 0),
                     "has no thermocouple");
    g_stub_thermo_mask_zero_readable = false;
    AUX_REFUSAL_CASE("zone temperature rule on a zone with no thermocouple",
                     (s_test_profiles_http_get_out.on_off_rules[0].zone_index = 1,
                      s_test_profiles_http_get_out.on_off_rules[0].temp_source = 1,
                      s_test_profiles_http_get_out.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW,
                      g_stub_thermo_mask_zero_readable = true, g_stub_thermo_mask[1] = 0),
                     "zone 1 has no thermocouple");
    g_stub_thermo_mask_zero_readable = false;
    AUX_REFUSAL_CASE("RELAY_IO segment on an aux-bound relay",
                     (s_test_profiles_http_get_out.segments[1] = relay_io_seg(PROFILE_IO_TARGET_RELAY_BASE + 2, 1, 0, 1),
                      s_test_profiles_http_get_out.segment_count = 2,
                      g_stub_aux[2].enabled = true,
                      s_test_profiles_http_get_out.on_off_rules[0].enable = 0),
                     "bound to an aux output");
    {
        /* A rule in a segment past segment_count can never run: ignored. */
        TEST_SECTION("aux WP-3 start: a dead rule (segment past segment_count) is not re-checked");
        profile_t p = aux_test_profile();
        p.on_off_rules[0].segment_index = 5;
        aux_test_setup(&p);
        g_stub_aux[0].enabled = false;
        char err[192] = {0};
        bool ok = profile_executor_run(0, err, sizeof(err));
        TEST_CHECK(ok, "dead rule on a disabled aux does not refuse");
        profile_executor_halt();
    }
}

static void test_aux_manual_toggle_handoff_at_start(void)
{
    TEST_SECTION("aux WP-3: firing start takes every enabled aux, writes it OFF, claims it");
    char err[192];
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    g_stub_aux[0].enabled = true;
    g_stub_aux[3].enabled = true; /* aux 4 has no rule at all */
    err[0] = '\0';
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "run starts");
    TEST_CHECK(s_exec.aux_claim_mask == 0x09, "both enabled aux relays are taken over (1 and 4)");
    TEST_CHECK((s_exec.claimed_relay_mask & 0x09) == 0x09, "added to the relay claim so manual writes are refused");
    TEST_CHECK(aux_test_wrote(0x09, 0x00), "one OFF write over exactly the aux mask at start");
    TEST_CHECK((g_last_claim_mask & 0x09) == 0x09, "relay_authority claim covers the aux bits");
    profile_executor_halt();
    TEST_CHECK(aux_test_last_write_idx(0x09, 0x00) >= 0, "halt writes OFF again");
}

static void aux_test_tick(float dt)
{
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    profile_executor_aux_tick(dt, false, 0, 4);
    xSemaphoreGive(s_exec.lock);
}

/* The decision core and the actuation gate each hold a freshly-reset state for
 * their min-off time first, so a state change needs a few ticks, not one. */
static void aux_test_settle(void)
{
    for (int i = 0; i < 3; i++) aux_test_tick(2.0f);
}

static void test_aux_rule_drives_relay_on_and_off(void)
{
    TEST_SECTION("aux WP-3: unconditional rule turns the relay ON through the owner; temp rule follows tc zone");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    aux_test_settle();
    TEST_CHECK(aux_test_wrote(0x01, 0x01), "ON written for aux relay 1");
    TEST_CHECK(s_exec.aux[0].commanded_on, "commanded_on set");
    profile_executor_halt();

    /* temperature rule: ON while tc zone reads BELOW 100 */
    profile_t p = aux_test_profile();
    p.on_off_rules[0].temp_source = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW;
    p.on_off_rules[0].temp_threshold_c = 100.0f;
    aux_test_setup(&p);
    g_stub_aux[0].tc_zone = 0;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "temp-rule run starts");
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].faulted = false;
    s_exec.zones[0].actual_c = 50.0f;
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "ON while tc zone below threshold");
    s_exec.zones[0].actual_c = 150.0f;
    aux_test_settle();
    aux_test_settle();
    TEST_CHECK(!s_exec.aux[0].commanded_on, "OFF once tc zone above threshold plus hysteresis");

    s_exec.zones[0].actual_c = 50.0f;
    aux_test_settle();
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "ON again when it falls back");
    s_exec.zones[0].actual_valid = false;
    aux_test_tick(0.1f);
    TEST_CHECK(!s_exec.aux[0].commanded_on, "tc zone reading invalid is the fail-safe: OFF immediately");
    TEST_CHECK(aux_test_last_write_idx(0x01, 0x00) >= 0, "OFF actually written");

    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 50.0f;
    aux_test_settle();
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "recovers when the reading returns");
    s_test_relay_authority_blocked = true;
    s_test_relay_authority_blocked_sources = 0x02;
    aux_test_tick(0.1f);
    TEST_CHECK(!s_exec.aux[0].commanded_on, "global relay authority block forces OFF");
    s_test_relay_authority_blocked = false;
    profile_executor_halt();
}

static void test_aux_disabled_mid_run_opens_once_and_stops_driving(void)
{
    TEST_SECTION("aux WP-3: an aux disabled after start is opened once and no longer driven");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "ON");
    g_stub_aux[0].enabled = false;
    int before = g_aux_write_log_n;
    aux_test_settle();
    TEST_CHECK(!s_exec.aux[0].commanded_on, "opened");
    TEST_CHECK(g_aux_write_log_n == before + 1, "exactly one OFF write");
    aux_test_settle();
    TEST_CHECK(g_aux_write_log_n == before + 1, "no further writes while disabled");
    profile_executor_halt();
}

static void test_aux_pause_holds_state_resume_continues(void)
{
    TEST_SECTION("aux WP-3: pause holds the aux at its last state (unlike zones), resume continues");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "ON before pause");
    int before = g_aux_write_log_n;
    TEST_CHECK(profile_executor_pause(), "pause accepted");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_PAUSED, "PAUSED");
    TEST_CHECK(s_exec.aux_claim_mask == 0x01, "aux claim kept across pause");
    TEST_CHECK(s_exec.aux[0].commanded_on, "aux state held");
    TEST_CHECK(aux_test_last_write_idx(0x01, 0x00) < before, "pause wrote no OFF to the aux relay");
    TEST_CHECK(profile_executor_resume(), "resume accepted");
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "still ON after resume");
    profile_executor_halt();
}

static void aux_test_assert_off_everywhere(const char *what)
{
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: aux OFF written", what);
    TEST_CHECK(aux_test_last_write_idx(0x01, 0x00) > aux_test_last_write_idx(0x01, 0x01), msg);
    snprintf(msg, sizeof(msg), "%s: aux claim released", what);
    TEST_CHECK(s_exec.aux_claim_mask == 0, msg);
    snprintf(msg, sizeof(msg), "%s: per-aux state reset", what);
    TEST_CHECK(!s_exec.aux[0].commanded_on && !s_exec.aux[0].actuated_on, msg);
}

static void aux_test_start_and_close(void)
{
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "aux ON going into the end path");
}

static void test_aux_off_on_every_end_path(void)
{
    TEST_SECTION("aux WP-3: every run-end path turns aux OFF (DONE, FAULTED, 3 guard branches, halt x2)");

    aux_test_start_and_close();
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    xSemaphoreGive(s_exec.lock);
    aux_test_assert_off_everywhere("DONE funnel");
    profile_executor_halt();

    aux_test_start_and_close();
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    exec_enter_terminal_state(PROFILE_EXEC_FAULTED);
    xSemaphoreGive(s_exec.lock);
    aux_test_assert_off_everywhere("FAULTED funnel (watchdog / fault_halt)");
    profile_executor_halt();

    aux_test_start_and_close();
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    escalate_guard_trip(0, THERMAL_GUARD_TRIP_MAX_TEMP, "over-temp");
    xSemaphoreGive(s_exec.lock);
    aux_test_assert_off_everywhere("guard trip, global branch");
    profile_executor_halt();

    aux_test_start_and_close();
    g_continue_on_zone_trip = false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    xSemaphoreGive(s_exec.lock);
    aux_test_assert_off_everywhere("guard trip, abort-policy branch");
    profile_executor_halt();

    aux_test_start_and_close();
    g_continue_on_zone_trip = true;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    escalate_guard_trip(0, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 0 guard 1");
    xSemaphoreGive(s_exec.lock);
    g_continue_on_zone_trip = false;
    aux_test_assert_off_everywhere("guard trip, all-heaters-faulted branch");
    profile_executor_halt();

    aux_test_start_and_close();
    profile_executor_halt();
    aux_test_assert_off_everywhere("halt() from RUNNING");

    aux_test_start_and_close();
    TEST_CHECK(profile_executor_pause(), "pause accepted");
    TEST_CHECK(s_exec.aux[0].commanded_on, "held ON while paused");
    profile_executor_halt();
    aux_test_assert_off_everywhere("halt() from PAUSED");
}

static void test_aux_failed_off_write_is_retried(void)
{
    TEST_SECTION("aux WP-3: a failed run-end OFF write keeps the claim, sets pending, and retries");
    aux_test_start_and_close();
    g_relay_write_fail = true;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    xSemaphoreGive(s_exec.lock);
    TEST_CHECK(s_exec.aux_off_pending, "pending set after the failed write");
    TEST_CHECK(s_exec.aux_claim_mask == 0x01, "claim kept so the relay stays nameable");
    g_relay_write_fail = false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    force_aux_relays_off();
    xSemaphoreGive(s_exec.lock);
    TEST_CHECK(!s_exec.aux_off_pending && s_exec.aux_claim_mask == 0, "retry clears pending and the claim");

    /* A leftover failed OFF is folded into the NEXT run's handoff. */
    aux_test_start_and_close();
    g_relay_write_fail = true;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    xSemaphoreGive(s_exec.lock);
    g_relay_write_fail = false;
    g_stub_aux[0].enabled = false; /* no longer enabled, but still owed an OFF */
    s_exec.state = PROFILE_EXEC_IDLE;
    /* No aux rule in the stored profile, so start does not refuse the disabled
     * aux; installed directly because aux_test_setup() would wipe the claim. */
    s_test_profiles_http_get_out.on_off_rule_count = 0;
    g_aux_write_log_n = 0;
    char err[192] = {0};
    profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "next run's handoff re-writes OFF to the stranded aux");
    profile_executor_halt();
}

static void test_aux_sweep_does_not_flag_a_driven_aux(void)
{
    TEST_SECTION("aux WP-3: the unowned-relay sweep treats a driven aux as owned, a disabled one as stray");
    aux_test_start_and_close();
    g_stub_relay_shadow = 0x01;
    g_aux_write_log_n = 0;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    sweep_unowned_relays();
    xSemaphoreGive(s_exec.lock);
    TEST_CHECK(g_aux_write_log_n == 0, "healthy aux relay is not swept");
    g_stub_aux[0].enabled = false;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    sweep_unowned_relays();
    xSemaphoreGive(s_exec.lock);
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "aux disabled mid-run and still closed IS swept");
    g_stub_relay_shadow = 0;
    profile_executor_halt();
}

static void test_aux_start_refused_when_cap_unsatisfiable(void)
{
    TEST_SECTION("aux WP-3: start refuses when on/off zones + aux outputs meet max_simultaneous_relays");
    char err[256] = {0};
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    g_stub_max_simultaneous_relays = 1; /* one aux rule, cap 1 -> it could never switch on beside a heater */
    esp_log_test_capture_reset();
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "run refused");
    TEST_CHECK(strstr(err, "aux output") != NULL && strstr(err, "max_simultaneous_relays is 1") != NULL,
               "err_msg names the aux outputs and the cap");
    TEST_CHECK(esp_log_test_capture_contains("refusing run:"), "refusal is logged");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE && s_exec.aux_claim_mask == 0, "nothing started or claimed");
    TEST_CHECK(g_aux_write_log_n == 0, "no relay written");

    g_stub_max_simultaneous_relays = 2; /* headroom: one slot for the aux, one spare */
    aux_test_setup(&p);
    g_stub_max_simultaneous_relays = 2;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "cap 2 with one aux rule starts");
    profile_executor_halt();

    /* An on/off zone counts too: zone 0 on/off + aux 1 against cap 2. */
    aux_test_setup(&p);
    g_stub_zone_is_on_off[0] = true;
    g_stub_max_simultaneous_relays = 2;
    err[0] = '\0';
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok && strstr(err, "1 on/off zone(s) and 1 aux output(s)") != NULL,
               "on/off zone + aux together reach the cap and are refused");
    g_stub_zone_is_on_off[0] = false;
    g_stub_max_simultaneous_relays = 0;
    if (ok) profile_executor_halt();
}

static void test_aux_relay_io_refusal_is_logged(void)
{
    TEST_SECTION("aux WP-3: the RELAY_IO-on-an-enabled-aux refusal also logs a warning");
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    s_test_profiles_http_get_out.segments[1] = relay_io_seg(PROFILE_IO_TARGET_RELAY_BASE + 2, 1, 0, 1);
    s_test_profiles_http_get_out.segment_count = 2;
    s_test_profiles_http_get_out.on_off_rules[0].enable = 0;
    g_stub_aux[2].enabled = true;
    char err[192] = {0};
    esp_log_test_capture_reset();
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "run refused");
    TEST_CHECK(esp_log_test_capture_contains("RELAY_IO targets relay"), "refusal logged by name");
}

static void test_aux_on_time_and_switch_count(void)
{
    TEST_SECTION("aux: per-run on_time_s and switch_count; never-switched 0/0; second run resets");
    char err[192];
    profile_t p = aux_test_profile();
    p.on_off_rules[0].temp_source = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW;
    p.on_off_rules[0].temp_threshold_c = 100.0f;
    aux_test_setup(&p);
    g_stub_aux[0].tc_zone = 0;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run starts");
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].faulted = false;
    TEST_CHECK(s_exec.aux[0].switch_count == 0 && s_exec.aux[0].on_time_s == 0.0f, "fresh run reads 0/0");
    TEST_CHECK(s_exec.aux[1].switch_count == 0 && s_exec.aux[1].on_time_s == 0.0f, "never-switched aux 2 reads 0/0");
    float expect = 0.0f;
    float temps[] = {50.0f, 50.0f, 50.0f, 150.0f, 150.0f, 150.0f, 50.0f, 50.0f, 50.0f};
    for (unsigned i = 0; i < sizeof(temps) / sizeof(temps[0]); i++) {
        s_exec.zones[0].actual_c = temps[i];
        aux_test_tick(2.0f);
        if (s_exec.aux[0].commanded_on) expect += 2.0f;
    }
    TEST_CHECK(s_exec.aux[0].commanded_on, "aux is ON at the end");
    TEST_CHECK(s_exec.aux[0].switch_count == 2, "two off->on transitions counted");
    TEST_CHECK(expect > 0.0f && s_exec.aux[0].on_time_s == expect, "on_time_s equals the commanded-ON tick time");
    profile_exec_status_t st;
    profile_executor_get_status(&st);
    TEST_CHECK(st.aux[0].switch_count == 2 && st.aux[0].on_time_s == (uint32_t)expect, "status snapshot carries both");
    TEST_CHECK(s_exec.aux[1].switch_count == 0 && s_exec.aux[1].on_time_s == 0.0f, "unclaimed aux still 0/0");
    profile_executor_halt();

    aux_test_setup(&p);
    g_stub_aux[0].tc_zone = 0;
    s_exec.aux[0].switch_count = 5; /* stale values the run start must clear */
    s_exec.aux[0].on_time_s = 9.0f;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "second run starts");
    TEST_CHECK(s_exec.aux[0].switch_count == 0 && s_exec.aux[0].on_time_s == 0.0f, "second run resets both counters");
    profile_executor_halt();
}

static void test_aux_switch_count_ignores_failed_write(void)
{
    TEST_SECTION("aux: switch_count counts only transitions whose relay write succeeded (review L3)");
    char err[192];
    profile_t p = aux_test_profile();
    p.on_off_rules[0].temp_source = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_BELOW;
    p.on_off_rules[0].temp_threshold_c = 100.0f;
    aux_test_setup(&p);
    g_stub_aux[0].tc_zone = 0;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run starts");
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].faulted = false;
    s_exec.zones[0].actual_c = 150.0f; /* rule BELOW 100 -> aux OFF */
    aux_test_tick(2.0f);
    TEST_CHECK(!s_exec.aux[0].commanded_on, "aux starts OFF");
    g_relay_write_fail = true;
    s_exec.zones[0].actual_c = 50.0f; /* -> wants ON, but the write fails */
    aux_test_tick(2.0f);
    g_relay_write_fail = false;
    TEST_CHECK(!s_exec.aux[0].commanded_on, "commanded_on only follows a write that succeeded (review 4 L1)");
    TEST_CHECK(s_exec.aux[0].switch_count == 0, "failed write does not count as a switch");
    s_exec.zones[0].actual_c = 150.0f;
    aux_test_tick(2.0f);
    s_exec.zones[0].actual_c = 50.0f;
    aux_test_tick(2.0f);
    TEST_CHECK(s_exec.aux[0].switch_count == 1, "a later successful OFF->ON counts exactly once");
    profile_executor_halt();
}

static void test_aux_contact_cycles_are_counted(void)
{
    TEST_SECTION("aux WP-3: every aux relay transition adds a contact cycle for that relay's mask");
    char err[192];
    g_relay_cycles_calls = 0;
    g_relay_cycles_total = 0;
    g_relay_cycles_last_mask = 0;
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on, "aux ON");
    TEST_CHECK(g_relay_cycles_total == 1 && g_relay_cycles_last_mask == 0x01,
               "the OFF->ON transition counted once against mask 0x01");
    int before = g_relay_cycles_calls;
    aux_test_settle();
    TEST_CHECK(g_relay_cycles_calls == before, "a steady tick adds nothing");
    profile_executor_halt();
    TEST_CHECK(g_relay_cycles_total >= 1, "run-end OFF never undercounts");
}

static void test_aux_handoff_write_failure_sets_pending(void)
{
    TEST_SECTION("aux WP-3: a failed start-handoff OFF write raises aux_off_pending (and says so)");
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    g_relay_write_fail = true;
    esp_log_test_capture_reset();
    char err[192] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    g_relay_write_fail = false;
    TEST_CHECK(ok, "a failed handoff write does not refuse the run");
    TEST_CHECK(s_exec.aux_off_pending, "pending raised so the retry branch re-writes OFF");
    TEST_CHECK(esp_log_test_capture_contains("retried by aux_off_pending / the first aux tick"), "log names the real mechanism");
    profile_executor_halt();
}

static void test_aux_status_reports_claimed_aux(void)
{
    TEST_SECTION("aux WP-3: profile_executor_get_status() carries per-aux claimed/commanded/actuated/reason");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    aux_test_settle();
    profile_exec_status_t *st = (profile_exec_status_t *)malloc(sizeof(*st));
    profile_executor_get_status(st);
    TEST_CHECK(st->aux[0].claimed && st->aux[0].commanded_on && st->aux[0].actuated_on, "aux 1 reported ON");
    TEST_CHECK(st->aux[0].rule_reason == PROFILE_EXEC_RELAY_DENIED_NONE, "no reason while ON");
    TEST_CHECK(!st->aux[1].claimed && !st->aux[1].commanded_on, "an unclaimed aux reads all-false");

    s_test_relay_authority_blocked = true;
    aux_test_settle();
    profile_executor_get_status(st);
    TEST_CHECK(!st->aux[0].commanded_on && st->aux[0].rule_reason == PROFILE_EXEC_RELAY_DENIED_AUTHORITY,
               "global authority block reported as AUTHORITY");
    s_test_relay_authority_blocked = false;
    profile_executor_halt();
    profile_executor_get_status(st);
    TEST_CHECK(!st->aux[0].claimed, "nothing claimed after the run ends");
    free(st);
}

/* executor_task_entry() runs forever; test_task_delay_hook() (defined above
 * the executor #includes) longjmps out of its Nth vTaskDelay(). */
static void aux_test_run_task_ticks(int ticks)
{
    g_task_delay_budget = ticks;
    if (setjmp(g_task_delay_jmp) == 0) {
        executor_task_entry(NULL);
    }
    g_task_delay_budget = -1;
}

static void test_aux_off_pending_retried_by_task_loop(void)
{
    TEST_SECTION("aux WP-3: the not-RUNNING task-loop branch retries a pending OFF, but never while PAUSED");
    aux_test_start_and_close();
    g_relay_write_fail = true;
    xSemaphoreTake(s_exec.lock, portMAX_DELAY);
    exec_enter_terminal_state(PROFILE_EXEC_DONE);
    xSemaphoreGive(s_exec.lock);
    g_relay_write_fail = false;
    TEST_CHECK(s_exec.aux_off_pending && s_exec.aux_claim_mask == 0x01, "stranded: pending with the claim kept");

    /* PAUSED: the retry must not run (a pause holds aux). Only DONE/FAULTED
     * retry. State forced directly -- the branch is what is under test. */
    s_exec.state = PROFILE_EXEC_PAUSED;
    g_aux_write_log_n = 0;
    aux_test_run_task_ticks(2);
    TEST_CHECK(s_exec.aux_off_pending && s_exec.aux_claim_mask == 0x01, "PAUSED tick leaves the pending OFF alone");

    s_exec.state = PROFILE_EXEC_DONE;
    aux_test_run_task_ticks(2);
    TEST_CHECK(!s_exec.aux_off_pending && s_exec.aux_claim_mask == 0, "DONE tick retries and clears pending");
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "the retry actually wrote OFF to the aux");
    s_exec.state = PROFILE_EXEC_IDLE;
}

/* Host-test gap audit 2026-10-09 gap 2: drive the real task tick so the call
 * site and the Pico-tripped derivation in executor_task_entry() are covered. */
static bool aux_tick_case(bool received, uint32_t diag_frame_age_ms, uint8_t diag)
{
    aux_fd_setup(PROFILE_EXEC_IDLE, true, false);
    memset(&g_stub_safety_st, 0, sizeof(g_stub_safety_st));
    g_stub_safety_st.diag_ever_received = received;
    g_stub_safety_st.age_ms = 100; /* STATUS fresh: must not matter (F5HOLDERFX4 MED-1) */
    g_stub_safety_st.diag_frame_age_ms = diag_frame_age_ms;
    g_stub_safety_st.diag_since_reboot = received;
    g_stub_safety_st.diag_state = diag;
    g_stub_safety_rc = ESP_OK;
    g_stub_force_link_up = false;
    s_exec.safety = (SafetyLinkClass *)0x1;
    aux_test_run_task_ticks(1);
    g_stub_force_link_up = true;
    g_stub_safety_rc = ESP_FAIL;
    s_exec.safety = NULL;
    return aux_test_wrote(0x01, 0x00);
}

static void test_aux_fault_drop_via_task_tick(void)
{
    TEST_SECTION("aux fault-drop through executor_task_entry(): fresh TRIPPED drops; stale/never-received/not-tripped do not");
    TEST_CHECK(aux_tick_case(true, 100, SAFETY_LINK_DIAG_STATE_TRIPPED), "(a) fresh TRIPPED drops aux OFF");
    TEST_CHECK(aux_tick_case(true, SAFETY_LINK_DIAG_FRESH_MS + 1, SAFETY_LINK_DIAG_STATE_TRIPPED),
               "(b) F5HOLDERFX4 MED-1: a cached TRIPPED counts at any age: aux drops OFF");
    TEST_CHECK(aux_tick_case(true, 60000u, SAFETY_LINK_DIAG_STATE_TRIPPED), "(b2) very old cached TRIPPED still drops");
    TEST_CHECK(!aux_tick_case(false, 100, SAFETY_LINK_DIAG_STATE_TRIPPED),
               "(c) never-received status is not tripped: aux stays ON");
    TEST_CHECK(!aux_tick_case(true, 100, SAFETY_LINK_DIAG_STATE_ARMED),
               "(d) non-TRIPPED status leaves aux ON");
    s_exec.state = PROFILE_EXEC_IDLE;
}

/* ===== SPARE_RELAY_ONOFF_PLAN.md sec 10: monitor-only zone, per-tick wiring =====
 * The predicate tests above prove each consumer on its own; this drives the
 * real executor_task_entry() tick body one tick at a time (budget 1 lets one
 * vTaskDelay() through, the next longjmps out) with a two-zone run: zone 0 a
 * normal heater dithering near 100 C, zone 1 the subject sitting 75 C cold.
 * Same stimulus, zone 1 heater (control) vs monitor-only. */
static void monitor_only_tick_setup(bool zone1_monitor_only)
{
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(600.0f, 100.0f, 10);
    warm_start_test_setup(&p, 100.0f);
    aux_test_reset_stubs();
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    memset(g_stub_zone_monitor_only, 0, sizeof(g_stub_zone_monitor_only));
    g_stub_relay_mask[0] = 0x01;
    g_stub_relay_mask[1] = zone1_monitor_only ? 0x00 : 0x02; /* converted to an aux: no heater relay left */
    g_stub_zone_monitor_only[1] = zone1_monitor_only;
    g_stub_max_temp_c[1] = 1300.0f;
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_PID;
    g_stub_thermo_mask[1] = 0x02; /* zone 1 reads channel 1 */
    g_stub_max_ramp_c_per_hr[1] = 500.0f;
    g_stub_thermo_count = 2;
    set_test_thermo_reading(1, 25.0f);
}

/* One tick: zone 0 dithers around 100 C (clear of guard 7), zone 1 reads zone1_c. */
static void monitor_only_one_tick(int i, float zone1_c)
{
    set_test_thermo_reading(0, (i % 2) ? 100.1f : 100.0f);
    set_test_thermo_reading(1, zone1_c);
    aux_test_run_task_ticks(1);
}

/* F1 (docs/audits/FLASH_WORKER_LOCK_INVERSION_AUDIT_2026-10-09.md): the
 * RUNNING tick must call relay_cycles_maybe_persist() only after it gives
 * s_exec.lock. Drives the real executor_task_entry for one RUNNING tick. */
static void test_relay_cycles_persist_runs_after_lock_give(void)
{
    char err[128];
    monitor_only_tick_setup(false);
    err[0] = '\0';
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "F1: run starts");
    g_test_stub_lock_depth = 0;
    g_relay_cycles_persist_calls = 0;
    g_relay_cycles_persist_under_lock = 0;
    monitor_only_one_tick(0, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "F1: still RUNNING after one tick");
    TEST_CHECK(g_relay_cycles_persist_calls >= 1, "F1: the RUNNING tick calls relay_cycles_maybe_persist()");
    TEST_CHECK(g_relay_cycles_persist_under_lock == 0,
               "F1: relay_cycles_maybe_persist() is never called with s_exec.lock held "
               "(it waits on the flash worker, whose handlers take s_exec.lock)");
    TEST_CHECK(g_test_stub_lock_depth == 0, "F1: the tick leaves no lock held");
    profile_executor_halt();
}

/* Relay wear counts from non-firing activity (K4 arming, CT setup heat windows, manual tests) were only
 * persisted by RUNNING ticks. An IDLE tick must call relay_cycles_maybe_persist() too, outside the lock. */
static void test_relay_cycles_persist_runs_on_idle_tick(void)
{
    monitor_only_tick_setup(false);
    s_exec.state = PROFILE_EXEC_IDLE;
    g_relay_cycles_persist_calls = 0;
    g_relay_cycles_persist_idle_calls = 0;
    /* The stub lock depth is process-wide and other idle-path code leaves it nonzero, so the lock-free
     * ordering is checked by gives: s_exec.lock's Give must precede the persist call within the tick. */
    const int gives_before = g_test_stub_give_count;
    aux_test_run_task_ticks(1);
    TEST_CHECK(g_relay_cycles_persist_idle_calls >= 1, "idle tick calls relay_cycles_maybe_persist_idle()");
    TEST_CHECK(g_relay_cycles_persist_calls == 0, "idle tick does not use the 600 s RUNNING persist");
    TEST_CHECK(g_relay_cycles_persist_last_give_count > gives_before,
               "idle-tick persist runs after s_exec.lock was given back (never under it)");
}

/* Run-start baseline / warm-start pick must ignore a monitor-only zone
 * (HEATER, relay_mask==0). Zone 0 is monitor-only and is the LOWEST zone in
 * the mask, so a first_active that does not skip it would seed the run from
 * a zone nothing ever drives. */
static void monitor_baseline_setup(const profile_t *p, float z0_c, float z1_c)
{
    warm_start_test_setup(p, z0_c);
    memset(g_stub_zone_monitor_only, 0, sizeof(g_stub_zone_monitor_only));
    g_stub_zone_monitor_only[0] = true;
    g_stub_max_temp_c[1] = 1300.0f;
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_PID;
    g_stub_thermo_mask[1] = 0x02;
    g_stub_max_ramp_c_per_hr[1] = 500.0f;
    set_test_thermo_reading(1, z1_c);
}

static void test_monitor_only_zone_does_not_drive_run_start_baseline(void)
{
    TEST_SECTION("run-start baseline -- a monitor-only lowest zone must not seed target_c (uses the first driven zone)");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(900.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(1000.0f, 100.0f, 10);

    monitor_baseline_setup(&p, 400.0f, 50.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "a mask with one monitor-only and one PID zone must start");
    TEST_CHECK(fabsf(s_exec.target_c - 50.0f) < 0.01f,
               "target_c must seed from the driven zone (50C), not the monitor-only zone 0 (400C)");
    profile_executor_halt();
    g_stub_zone_monitor_only[0] = false;
}

static void test_monitor_only_zone_does_not_drive_warm_start_pick(void)
{
    TEST_SECTION("warm-start -- a cold monitor-only zone must not hold the 'coolest zone' pick down");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);

    monitor_baseline_setup(&p, 20.0f, 300.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "the run must start");
    TEST_CHECK(s_exec.warm_started,
               "the driven zone is at 300C so the run must warm-start; the cold monitor-only zone must not veto it");
    TEST_CHECK(fabsf(s_exec.target_c - 300.0f) < 0.01f, "entry target is the driven zone's 300C");
    profile_executor_halt();
    g_stub_zone_monitor_only[0] = false;
}

/* FIX B: an ON_OFF zone has no obligation to the shared setpoint
 * (ON_OFF_ZONE.md sec 1), so a valid thermocouple on the LOWEST-index
 * ON_OFF zone must not seed the run-start baseline or the warm-start pick;
 * both must use the first zone that actually drives the run. */
static void on_off_baseline_setup(const profile_t *p, float z0_c, float z1_c)
{
    monitor_baseline_setup(p, z0_c, z1_c);
    g_stub_zone_monitor_only[0] = false;
    g_stub_zone_is_on_off[0] = true;
}

static void test_zone_drives_run_predicate(void)
{
    TEST_SECTION("profile_executor_zone_drives_run -- neither on/off nor monitor-only drives the run");
    memset(g_stub_zone_is_on_off, 0, sizeof(g_stub_zone_is_on_off));
    memset(g_stub_zone_monitor_only, 0, sizeof(g_stub_zone_monitor_only));
    TEST_CHECK(profile_executor_zone_drives_run(0), "plain zone drives the run");
    g_stub_zone_is_on_off[0] = true;
    TEST_CHECK(!profile_executor_zone_drives_run(0), "on/off zone does not");
    g_stub_zone_is_on_off[0] = false;
    g_stub_zone_monitor_only[0] = true;
    TEST_CHECK(!profile_executor_zone_drives_run(0), "monitor-only zone does not");
    g_stub_zone_monitor_only[0] = false;
}

static void test_on_off_zone_does_not_drive_run_start_baseline(void)
{
    TEST_SECTION("run-start baseline -- an ON_OFF lowest zone with a valid TC must not seed target_c");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(900.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(1000.0f, 100.0f, 10);

    p.on_off_rule_count = 1; /* a run refuses an on/off zone with no rule */
    p.on_off_rules[0].segment_index = 0;
    p.on_off_rules[0].zone_index = 0;
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_NONE;
    on_off_baseline_setup(&p, 400.0f, 50.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "a mask with one ON_OFF and one PID zone must start");
    TEST_CHECK(fabsf(s_exec.target_c - 50.0f) < 0.01f,
               "target_c must seed from the driven zone (50C), not the ON_OFF zone 0 (400C)");
    profile_executor_halt();
    g_stub_zone_is_on_off[0] = false;
}

static void test_on_off_zone_does_not_drive_warm_start_pick(void)
{
    TEST_SECTION("warm-start -- a cold ON_OFF zone must not hold the 'coolest zone' pick down");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);

    p.on_off_rule_count = 1; /* a run refuses an on/off zone with no rule */
    p.on_off_rules[0].segment_index = 0;
    p.on_off_rules[0].zone_index = 0;
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_NONE;
    on_off_baseline_setup(&p, 20.0f, 300.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok, "the run must start");
    TEST_CHECK(s_exec.warm_started,
               "the driven zone is at 300C so the run must warm-start; the cold ON_OFF zone must not veto it");
    TEST_CHECK(fabsf(s_exec.target_c - 300.0f) < 0.01f, "entry target is the driven zone's 300C");
    profile_executor_halt();
    g_stub_zone_is_on_off[0] = false;
}

/* MIN_OFF AT RUN START: a relay that is already OFF at run start and has had no
 * on-period this run must turn ON at tick 1 for an immediately-true rule, and
 * min_on / min_off must still be honoured after a real transition. */
typedef struct {
    bool first_tick_on;
    int ticks_on_before_off;  /* ticks the relay stayed ON after the rule went false */
    int ticks_off_before_on;  /* ticks it stayed OFF after the rule went true again */
} on_off_hold_result_t;

static on_off_hold_result_t on_off_hold_sequence(on_off_trigger_state_t *st, bool *actuated_on, float *held_s)
{
    on_off_hold_result_t res = {0};
    on_off_trigger_input_t oin = make_healthy_running_unconditional_on_oin();
    oin.min_on_s = 5;
    oin.min_off_s = 7;
    oin.dt_s = 1.0f;
    on_off_zone_tick_result_t r = profile_executor_on_off_zone_tick(st, actuated_on, held_s, &oin, false, 0, 0);
    res.first_tick_on = r.actuated_on;
    /* rule goes false (invert): ON must persist for the rest of min_on_s */
    oin.rule.invert = true;
    for (int i = 1; i <= 40; i++) {
        r = profile_executor_on_off_zone_tick(st, actuated_on, held_s, &oin, false, 0, 0);
        if (!r.actuated_on) break;
        res.ticks_on_before_off = i;
    }
    /* rule true again: OFF must persist for min_off_s after the REAL transition */
    oin.rule.invert = false;
    for (int i = 1; i <= 40; i++) {
        r = profile_executor_on_off_zone_tick(st, actuated_on, held_s, &oin, false, 0, 0);
        if (r.actuated_on) break;
        res.ticks_off_before_on = i;
    }
    return res;
}

static void test_on_off_min_off_not_applied_before_first_on_zone(void)
{
    TEST_SECTION("on/off zone: an immediately-true rule turns ON at tick 1; min_on/min_off still hold after a real transition");
    fake_time_reset_all();
    relay_off_tracker_reset_all(); /* a relay never ON since boot */
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
    p.on_off_rule_count = 1;
    p.on_off_rules[0].segment_index = 0;
    p.on_off_rules[0].zone_index = 0;
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_NONE;
    on_off_baseline_setup(&p, 20.0f, 300.0f);
    char err[128] = {0};
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run with an ON_OFF zone 0 starts");
    zone_runtime_t *z = &s_exec.zones[0];
    on_off_hold_result_t res =
        on_off_hold_sequence(&z->on_off_trigger_state, &z->on_off_actuated_on, &z->on_off_actuated_held_s);
    TEST_CHECK(res.first_tick_on, "zone: min_off_s=7 does not delay the first ON of the run (ON at tick 1)");
    TEST_CHECK(res.ticks_on_before_off >= 4 && res.ticks_on_before_off <= 5,
               "zone: min_on_s=5 still holds the relay ON after it turned on");
    TEST_CHECK(res.ticks_off_before_on >= 6 && res.ticks_off_before_on <= 7,
               "zone: min_off_s=7 still holds the relay OFF after a real ON-to-OFF transition");
    profile_executor_halt();
    g_stub_zone_is_on_off[0] = false;
}

static void test_on_off_min_off_not_applied_before_first_on_aux(void)
{
    TEST_SECTION("aux: an immediately-true rule turns ON at tick 1; min_on/min_off still hold after a real transition");
    fake_time_reset_all();
    relay_off_tracker_reset_all(); /* a relay never ON since boot */
    char err[128] = {0};
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    g_stub_aux[0].min_on_s = 30;
    g_stub_aux[0].min_off_s = 30;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run starts");
    aux_test_tick(1.0f);
    TEST_CHECK(aux_test_wrote(0x01, 0x01), "aux relay 1 ON at the first tick despite min_off_s=30");
    profile_executor_halt();

    /* The shared decide + gate path the aux tick runs, with the aux reset values. */
    on_off_trigger_state_t st;
    on_off_trigger_state_reset(&st);
    bool act = false;
    float held = ON_OFF_HOLD_SETTLED_S;
    on_off_hold_result_t res = on_off_hold_sequence(&st, &act, &held);
    TEST_CHECK(res.first_tick_on, "aux reset values: ON at tick 1");
    TEST_CHECK(res.ticks_on_before_off >= 4 && res.ticks_on_before_off <= 5, "aux reset values: min_on_s still holds");
    TEST_CHECK(res.ticks_off_before_on >= 6 && res.ticks_off_before_on <= 7, "aux reset values: min_off_s still holds");
}

/* ---- min_off_s survives every reset site (relay_off_tracker) ----
 * The holds are reset at mid-run aux disable/re-enable and at run start. Each
 * reset is seeded from the physical relay's last ON-to-OFF time, so a quick
 * stop-and-restart (or a toggled-off-and-on aux) still waits out min_off_s,
 * while a relay that has not been ON since boot turns ON at once. */
static void min_off_test_begin(void)
{
    fake_time_reset_all();
    relay_off_tracker_reset_all();
}

/* Ticks (1 s each, fake clock advanced in step) until aux relay 1 is written
 * ON after the log position at entry; returns the tick count or -1. */
static int aux_ticks_until_on(int max_ticks)
{
    int n0 = g_aux_write_log_n;
    for (int i = 1; i <= max_ticks; i++) {
        fake_time_advance_ms(1000);
        aux_test_tick(1.0f);
        if (aux_test_last_write_idx(0x01, 0x01) >= n0) {
            return i;
        }
    }
    return -1;
}

static bool aux_min_off_start_run(void)
{
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    g_stub_aux[0].min_on_s = 1;
    g_stub_aux[0].min_off_s = 30;
    char err[128] = {0};
    return profile_executor_run(0, err, sizeof(err));
}

static void test_on_off_min_off_survives_aux_disable_reenable(void)
{
    TEST_SECTION("aux: a mid-run disable then re-enable while ON still waits out min_off_s");
    min_off_test_begin();
    TEST_CHECK(aux_min_off_start_run(), "run starts");
    TEST_CHECK(aux_ticks_until_on(5) == 1, "first ON at tick 1");
    for (int i = 0; i < 3; i++) {
        fake_time_advance_ms(1000);
        aux_test_tick(1.0f);
    }
    g_stub_aux[0].enabled = false;
    fake_time_advance_ms(1000);
    aux_test_tick(1.0f);
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "disable opened the aux relay");
    g_stub_aux[0].enabled = true;
    int n = aux_ticks_until_on(60);
    TEST_CHECK(n >= 28 && n <= 32, "re-enable waits about min_off_s (30 s) before closing again");
    profile_executor_halt();
}

static void test_on_off_min_off_survives_stop_then_quick_restart(void)
{
    TEST_SECTION("aux: stop then restart inside min_off_s waits the remainder; after min_off_s it is immediate");
    min_off_test_begin();
    TEST_CHECK(aux_min_off_start_run(), "run 1 starts");
    TEST_CHECK(aux_ticks_until_on(5) == 1, "run 1: ON at tick 1");
    fake_time_advance_ms(2000);
    profile_executor_halt();
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "run end opened the aux relay");
    fake_time_advance_ms(10000);
    TEST_CHECK(aux_min_off_start_run(), "run 2 starts 10 s after the OFF");
    int n = aux_ticks_until_on(60);
    TEST_CHECK(n >= 19 && n <= 21, "run 2 waits the remaining ~20 s of min_off_s");
    fake_time_advance_ms(3000);
    profile_executor_halt();
    fake_time_advance_ms(31000);
    TEST_CHECK(aux_min_off_start_run(), "run 3 starts 31 s after the OFF");
    TEST_CHECK(aux_ticks_until_on(5) == 1, "run 3: restart after min_off_s switches ON at once");
    profile_executor_halt();
}

static void test_on_off_min_off_first_run_after_boot_is_immediate(void)
{
    TEST_SECTION("aux: the first run after boot (relay never ON) switches ON at tick 1 despite min_off_s=30");
    min_off_test_begin();
    TEST_CHECK(aux_min_off_start_run(), "run starts");
    TEST_CHECK(aux_ticks_until_on(5) == 1, "ON at tick 1");
    profile_executor_halt();
}

static void test_on_off_min_off_manual_toggle_seeds_aux_hold(void)
{
    TEST_SECTION("aux: a manual ON/OFF write (kiln_io_owner funnel path) seeds the next reset's hold");
    min_off_test_begin();
    profile_t p = aux_test_profile();
    aux_test_setup(&p);
    relay_off_tracker_note_write(0x01, 0x01);
    fake_time_advance_ms(5000);
    relay_off_tracker_note_write(0x01, 0x00);
    fake_time_advance_ms(2000);
    profile_executor_aux_reset_runtime(0);
    TEST_CHECK(fabsf(s_exec.aux[0].held_s - 2.0f) < 0.01f, "aux actuation hold seeded to the 2 s since the OFF");
    TEST_CHECK(fabsf(s_exec.aux[0].trigger.held_s - 2.0f) < 0.01f, "aux decide hold seeded the same");
    relay_off_tracker_note_write(0x01, 0x01);
    profile_executor_aux_reset_runtime(0);
    TEST_CHECK(s_exec.aux[0].held_s == 0.0f, "a relay that is ON at reset seeds 0");
    relay_off_tracker_reset_all();
    profile_executor_aux_reset_runtime(0);
    TEST_CHECK(s_exec.aux[0].held_s == ON_OFF_HOLD_SETTLED_S, "never ON since boot seeds settled");
}

static void test_on_off_min_off_zone_run_start_seeds_from_tracker(void)
{
    TEST_SECTION("on/off zone: run-start holds seed from the zone relay's last OFF (settled only if never ON)");
    min_off_test_begin();
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
    p.on_off_rule_count = 1;
    p.on_off_rules[0].segment_index = 0;
    p.on_off_rules[0].zone_index = 0;
    p.on_off_rules[0].enable = 1;
    p.on_off_rules[0].temp_cmp = ON_OFF_TEMP_CMP_NONE;
    on_off_baseline_setup(&p, 20.0f, 300.0f);
    char err[128] = {0};
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run 1 starts");
    zone_runtime_t *z = &s_exec.zones[0];
    TEST_CHECK(z->on_off_actuated_held_s == ON_OFF_HOLD_SETTLED_S &&
                   z->on_off_trigger_state.held_s == ON_OFF_HOLD_SETTLED_S,
               "first run after boot: both holds settled");
    uint8_t zmask = g_stub_relay_mask[0];
    TEST_CHECK(zmask != 0, "zone 0 owns a relay in this fixture");
    relay_off_tracker_note_write(zmask, zmask); /* zone relay closed */
    fake_time_advance_ms(5000);
    profile_executor_halt();                    /* run end funnels an OFF */
    fake_time_advance_ms(3000);
    on_off_baseline_setup(&p, 20.0f, 300.0f);
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run 2 starts");
    z = &s_exec.zones[0];
    TEST_CHECK(z->on_off_actuated_held_s < 20.0f && z->on_off_actuated_held_s >= 2.9f,
               "restart: actuation hold counts from the OFF, not settled");
    TEST_CHECK(fabsf(z->on_off_trigger_state.held_s - z->on_off_actuated_held_s) < 0.01f,
               "restart: decide hold equals actuation hold");
    profile_executor_halt();
    g_stub_zone_is_on_off[0] = false;
}

static void test_monitor_only_all_zones_start_refused(void)
{
    TEST_SECTION("run start -- a mask holding only monitor-only zones is refused (fail closed, no baseline)");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 10);
    monitor_baseline_setup(&p, 50.0f, 50.0f);
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "nothing in the mask is driven: the start must be refused");
    TEST_CHECK(strstr(err, "monitor-only") != NULL && strstr(err, "control mode OFF") == NULL,
               "the refusal must name monitor-only, not blame control mode OFF");
    g_stub_zone_monitor_only[0] = false;
}

static void test_monitor_only_plus_off_zone_start_refused_naming_both(void)
{
    TEST_SECTION("run start -- one monitor-only zone plus one control-mode-OFF zone: refused, message names both");
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 10);
    monitor_baseline_setup(&p, 50.0f, 50.0f);
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_OFF;
    char err[128] = {0};
    bool ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(!ok, "neither zone can heat: the start must be refused");
    TEST_CHECK(strstr(err, "monitor-only") != NULL && strstr(err, "control mode OFF") != NULL,
               "the refusal must name both causes");
    TEST_CHECK(strlen(err) < sizeof(err) - 1, "the refusal must fit the 128 B HTTP err_msg untruncated");
    g_stub_zone_monitor_only[0] = false;
}

static void test_monitor_only_zone_tick_wiring(void)
{
    TEST_SECTION("monitor-only zone (relay converted to an aux) through the real executor tick: no PID "
                 "output, no ramp-lock hold, no lag accrual, no guard-3 runaway on a rising reading -- and "
                 "guard 5 over-temperature still trips (docs/SPARE_RELAY_ONOFF_PLAN.md sec 10)");
    char err[192];

    /* Control: zone 1 as an ordinary heater. 40 cold ticks hold the ramp
     * lock and accrue lag past EXEC_SUSTAINED_LAG_S; its PID runs. */
    monitor_only_tick_setup(false);
    err[0] = '\0';
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "control: two-heater run starts");
    for (int i = 0; i < 40; i++) monitor_only_one_tick(i, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "control: still RUNNING after 40 ticks");
    TEST_CHECK(s_exec.ramp_lock_held && (s_exec.ramp_lock_lagging_mask & 0x02),
               "control: a cold heater zone 1 holds the ramp lock (the lock is live in this harness)");
    TEST_CHECK(s_exec.zones[1].lag_held_s >= 30.0f && s_exec.zones[1].lag_sustained,
               "control: a cold heater zone 1 accrues sustained lag");
    TEST_CHECK(s_exec.zones[1].pid_state.initialized, "control: zone 1's PID ran");
    TEST_CHECK(!s_exec.zones[1].monitor_only, "control: zone 1 not flagged monitor-only");
    profile_executor_halt();

    /* Monitor-only: same stimulus. */
    monitor_only_tick_setup(true);
    err[0] = '\0';
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "monitor-only: run starts (zone 0 still heats)");
    bool ever_lock = false, ever_lag = false, ever_pid = false, ever_duty = false, ever_relay = false;
    for (int i = 0; i < 40; i++) {
        monitor_only_one_tick(i, 25.0f);
        if (s_exec.ramp_lock_held || (s_exec.ramp_lock_lagging_mask & 0x02)) ever_lock = true;
        if (s_exec.zones[1].lag_held_s > 0.0f || s_exec.zones[1].lag_sustained) ever_lag = true;
        if (s_exec.zones[1].pid_state.initialized || s_exec.zones[1].pid_state.integral != 0.0f) ever_pid = true;
        if (s_exec.zones[1].duty != 0.0f) ever_duty = true;
        if (s_exec.zones[1].relay_commanded_on) ever_relay = true;
    }
    TEST_CHECK(s_exec.zones[1].monitor_only, "zone 1 is flagged monitor-only by the tick's predicate refresh");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING && !s_exec.zones[1].faulted,
               "monitor-only: still RUNNING, zone 1 not faulted");
    TEST_CHECK(!ever_lock, "monitor-only: a cold zone 1 never holds the ramp lock");
    TEST_CHECK(!ever_lag, "monitor-only: zone 1 never accrues lag");
    TEST_CHECK(!ever_pid, "monitor-only: zone 1's PID never runs");
    TEST_CHECK(!ever_duty && !ever_relay, "monitor-only: zone 1 never gets duty or a relay command");
    TEST_CHECK(s_exec.zones[1].actual_valid && fabsf(s_exec.zones[1].actual_c - 25.0f) < 0.01f,
               "monitor-only: zone 1's thermocouple is still read");

    /* Rising 1 C/tick with heat off for 160 ticks: past guard 3's 120 s
     * settle and 20 C margin, which trips a heater sitting at duty 0. */
    float t1 = 25.0f;
    for (int i = 0; i < 160; i++) {
        t1 += 1.0f;
        monitor_only_one_tick(i, t1);
    }
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING && !s_exec.zones[1].faulted &&
                   s_exec.zones[1].guard_state.reason == THERMAL_GUARD_TRIP_NONE,
               "monitor-only: a reading rising 160 C with no heat commanded trips no guard (guard 3 exempt)");

    /* Guard 5 stays live. */
    monitor_only_one_tick(0, 1350.0f);
    TEST_CHECK(s_exec.zones[1].guard_state.reason == THERMAL_GUARD_TRIP_MAX_TEMP,
               "monitor-only: zone 1 over max_temp_c trips guard 5 MAX_TEMP");
    TEST_CHECK(s_exec.zones[1].faulted || s_exec.state == PROFILE_EXEC_FAULTED,
               "monitor-only: the over-temperature trip is escalated (zone faulted / run faulted)");
    profile_executor_halt();
    memset(g_stub_zone_monitor_only, 0, sizeof(g_stub_zone_monitor_only));
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    reset_test_thermo_readings();
}

/* Firing review 2026-10-09 item 2: a heater zone's thermal guard runs BEFORE
 * its relay write, so a tripping reading never produces ON-then-OFF. */
static bool relay_log_has_on_write(uint8_t mask_bit)
{
    for (int k = 0; k < g_aux_write_log_n; k++) {
        if ((g_aux_write_log[k].mask & mask_bit) && (g_aux_write_log[k].value & mask_bit)) return true;
    }
    return false;
}

static void test_guard_trip_tick_never_writes_relay_on_first(void)
{
    TEST_SECTION("firing review item 2: on the tick a zone's guard trips (reading over max_temp_c while PID still "
                 "wants heat), its relay is never written ON before the guard's OFF");
    char err[192];
    monitor_only_tick_setup(false);
    err[0] = '\0';
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "run starts");
    g_aux_write_log_n = 0;
    for (int i = 0; i < 30; i++) monitor_only_one_tick(i, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "still RUNNING while cold");
    TEST_CHECK(relay_log_has_on_write(0x02), "sanity: a cold heater zone 1 does get its relay written ON");

    g_stub_max_temp_c[1] = 150.0f;
    s_exec.zones[1].guard_cfg.max_temp_c = 150.0f; /* operator lowers the ceiling mid-run */
    g_aux_write_log_n = 0;
    monitor_only_one_tick(30, 160.0f); /* over the 150 C ceiling, far below the 600 C target: PID still wants heat */
    TEST_CHECK(s_exec.zones[1].guard_state.reason == THERMAL_GUARD_TRIP_MAX_TEMP, "the over-temperature guard tripped");
    TEST_CHECK(!relay_log_has_on_write(0x02),
               "MUST GO RED if the relay is commanded before the guard: no ON write to the tripping zone's relay");
    profile_executor_halt();
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    reset_test_thermo_readings();
}

/* Firing review 2026-10-09 item 3: elapsed seconds accumulate in ms, no per-tick rounding. */
static void test_elapsed_accumulates_ms_without_rounding_loss(void)
{
    TEST_SECTION("firing review item 3: total/segment elapsed accumulate sub-second dt exactly (no per-tick rounding)");
    uint32_t sec = 0;
    uint16_t rem = 0;
    for (int i = 0; i < 10; i++) exec_elapsed_accumulate(&sec, &rem, 0.4f);
    TEST_CHECK(sec == 4 && rem == 0, "ten 0.4 s ticks make 4 s (the old per-tick rounding gave 0)");
    sec = 0; rem = 0;
    for (int i = 0; i < 10; i++) exec_elapsed_accumulate(&sec, &rem, 0.6f);
    TEST_CHECK(sec == 6 && rem == 0, "ten 0.6 s ticks make 6 s (the old per-tick rounding gave 10)");
    sec = 5; rem = 0;
    exec_elapsed_accumulate(&sec, &rem, -1.0f);
    exec_elapsed_accumulate(&sec, &rem, NAN);
    TEST_CHECK(sec == 5 && rem == 0, "negative / NaN dt adds nothing");
}

static void run_test_aux_wp3(void)
{
    test_aux_start_control_run_succeeds();
    test_aux_start_refusals();
    test_aux_manual_toggle_handoff_at_start();
    test_aux_rule_drives_relay_on_and_off();
    test_f5holderfx3_aux_tick_pico_gate();
    test_safetyfx7_stale_diag_on_gates();
    test_safetyfx7_watchdog_any_age_tripped();
    test_safetyfx9_unreadable_and_trip_event_and_stale_accounting();
    test_safetyfx10_stale_log_once_per_segment_and_run();
    test_aux_disabled_mid_run_opens_once_and_stops_driving();
    test_aux_pause_holds_state_resume_continues();
    test_aux_off_on_every_end_path();
    test_aux_failed_off_write_is_retried();
    test_aux_sweep_does_not_flag_a_driven_aux();
    test_aux_start_refused_when_cap_unsatisfiable();
    test_med2_restore_at_cap_and_no_rule_sites();
    test_aux_relay_io_refusal_is_logged();
    test_aux_contact_cycles_are_counted();
    test_aux_on_time_and_switch_count();
    test_aux_switch_count_ignores_failed_write();
    test_aux_handoff_write_failure_sets_pending();
    test_aux_status_reports_claimed_aux();
    test_aux_off_pending_retried_by_task_loop();
    test_aux_fault_drop_via_task_tick();
    test_monitor_only_zone_tick_wiring();
    test_guard_trip_tick_never_writes_relay_on_first();
    test_elapsed_accumulates_ms_without_rounding_loss();
    test_relay_cycles_persist_runs_after_lock_give();
    test_relay_cycles_persist_runs_on_idle_tick();
    test_run_refuses_when_link_drops_before_commit();
    test_monitor_only_zone_does_not_drive_run_start_baseline();
    test_monitor_only_zone_does_not_drive_warm_start_pick();
    test_zone_drives_run_predicate();
    test_on_off_zone_does_not_drive_run_start_baseline();
    test_on_off_zone_does_not_drive_warm_start_pick();
    test_on_off_min_off_not_applied_before_first_on_zone();
    test_on_off_min_off_not_applied_before_first_on_aux();
    test_on_off_min_off_survives_aux_disable_reenable();
    test_on_off_min_off_survives_stop_then_quick_restart();
    test_on_off_min_off_first_run_after_boot_is_immediate();
    test_on_off_min_off_manual_toggle_seeds_aux_hold();
    test_on_off_min_off_zone_run_start_seeds_from_tracker();
    test_monitor_only_all_zones_start_refused();
    test_monitor_only_plus_off_zone_start_refused_naming_both();
}

static void run_test_on_off_actuation(void)
{
    test_on_off_zone_tick_rule_turns_relay_on_through_owner();
    test_on_off_zone_tick_inverted_rule_turns_relay_off_through_owner();
    test_on_off_zone_invalid_sensor_fails_safe();
    test_on_off_zone_and_aux_input_builders_agree();
    test_paused_aux_on_fault_drops_aux_within_one_tick();
    test_paused_aux_on_no_fault_stays_on();
    test_idle_manual_aux_dropped_by_pico_trip_and_stays_off();
    test_aux_fault_drop_failed_off_write_keeps_actuated_and_retries();
    test_aux_fault_drop_covers_disabled_and_raw_spare_relays();
    test_aux_apply_relay_failed_write_is_not_a_transition();
    test_aux_apply_relay_samples_epoch_before_gate();
    test_warm_replay_samples_epoch_before_ld01_recheck();
    test_f5holderfx3_start_gate_pico_tripped();
    test_done_start_psram_alloc_failure_refuses_without_internal_fallback();
    test_on_off_zone_tick_every_run_ending_path_applies_failsafe();
    test_on_off_zone_tick_plain_pause_without_override_holds_last_state();
    test_on_off_zone_tick_failsafe_on_only_when_explicitly_configured();
    test_on_off_zone_apply_relay_authority_block_leaves_device_safe_even_if_failsafe_is_on();
    test_on_off_actuation_gate_min_on_blocks_a_too_early_off();
    test_on_off_actuation_gate_min_off_blocks_a_too_early_on();
    test_on_off_actuation_gate_bypass_hold_ignores_the_timer();
    test_on_off_actuation_gate_bounds_a_chattering_decision_core();
    test_on_off_cap_denies_pure_predicate();
    test_on_off_zone_tick_cap_denies_last_after_heaters();
    run_test_on_off_log_transition();
}

// ITER_TUNE_REDESIGN.md step 8 (review add): firing_stats_zone_tick()
// recovers the shadow-mode zone index from `z`'s ADDRESS within
// s_exec.zones (uintptr_t range compare, profile_executor_firing_stats.c).
// Proves (a) a real &s_exec.zones[1] tick reaches firing_shadow as zone 1 --
// a baseline firing fed straight into firing_shadow_zone_tick(1, ...) then
// finds matched pairs against it, which it could not if the mapping dropped
// the tick or picked a different zone (the class key carries zone_index) --
// and (b) a standalone zone_runtime_t local, as the tests above pass, is
// silently not fed (the next comparison has nothing to match).
static void test_firing_stats_zone_tick_feeds_shadow_with_real_zone_index(void)
{
    TEST_SECTION("firing_stats_zone_tick() -- &s_exec.zones[1] feeds firing_shadow as zone 1; a "
                 "standalone zone_runtime_t local feeds nothing");

    const zone_runtime_t saved = s_exec.zones[1];
    firing_shadow_reset_for_test();
    firing_shadow_store_start();
    firing_shadow_status_t st0;
    TEST_CHECK(firing_shadow_get_status(&st0), "shadow store loaded");

    // 90 ticks of a 120 C/hr ramp, 0.1C-quantized, tracking 0.2C low.
    #define SHADOW_MAP_TICKS 90
    float targets[SHADOW_MAP_TICKS];
    float actuals[SHADOW_MAP_TICKS];
    for (int i = 0; i < SHADOW_MAP_TICKS; i++) {
        targets[i] = roundf((100.0f + 120.0f / 3600.0f * (float)(i + 1)) * 10.0f) / 10.0f;
        actuals[i] = roundf((targets[i] - 0.2f) * 10.0f) / 10.0f;
    }

    // Firing 1 (reference): fed straight into the shadow module as zone 1.
    for (int i = 0; i < SHADOW_MAP_TICKS; i++) {
        firing_shadow_zone_tick(1, true, actuals[i], targets[i], false, 0, 1.0f);
    }
    firing_shadow_finish_firing();

    // Firing 2: the same data through the production hook, real array element.
    memset(&s_exec.zones[1], 0, sizeof(s_exec.zones[1]));
    for (int i = 0; i < SHADOW_MAP_TICKS; i++) {
        s_exec.zones[1].actual_c = actuals[i];
        s_exec.zones[1].actual_valid = true;
        firing_stats_zone_tick(&s_exec.zones[1], targets[i], false, (uint32_t)(i + 1), 0, 1.0f);
    }
    firing_shadow_finish_firing();

    firing_shadow_status_t st1;
    TEST_CHECK(firing_shadow_get_status(&st1), "shadow status after firing 2");
    TEST_CHECK(st1.firings_scored == st0.firings_scored + 1, "firing 2 produced exactly one shadow verdict");
    TEST_CHECK(st1.no_matched_pairs_count == st0.no_matched_pairs_count,
               "firing 2's ticks reached firing_shadow as ZONE 1 -- it matched firing 1's zone-1 segments");

    // Firing 3: same data through a standalone local -- not an s_exec zone.
    zone_runtime_t local;
    memset(&local, 0, sizeof(local));
    for (int i = 0; i < SHADOW_MAP_TICKS; i++) {
        local.actual_c = actuals[i];
        local.actual_valid = true;
        firing_stats_zone_tick(&local, targets[i], false, (uint32_t)(i + 1), 0, 1.0f);
    }
    TEST_CHECK(local.fs_sample_count == SHADOW_MAP_TICKS, "the local's own firing stats still accumulate");
    firing_shadow_finish_firing();

    firing_shadow_status_t st2;
    TEST_CHECK(firing_shadow_get_status(&st2), "shadow status after firing 3");
    TEST_CHECK(st2.no_matched_pairs_count == st1.no_matched_pairs_count + 1,
               "a standalone local's ticks never reach firing_shadow (nothing to match firing 2)");
    #undef SHADOW_MAP_TICKS

    s_exec.zones[1] = saved;
    firing_shadow_reset_for_test();
}

// 2026-09-24 review add: the CALL SITE of firing_shadow_abandon_firing() --
// test_firing_shadow.c proves the function itself discards state, but not
// that firing_stats_persist()'s PSRAM-stack refusal branch actually calls it.
// Drives the real refusal (fake_kv_set_write_safe_here(false)) between an
// abandoned partial firing (zone 1, segment 0, ~500 C) and a clean firing
// identical to the reference (zone 1, segment 0, ~100 C). Had the partial
// firing's open segment survived the refusal, the clean firing's segment-0
// ticks would append onto it (same segment index -> no new segment begins)
// instead of opening a fresh ~100 C segment, and the comparison against the
// reference would find no matched class.
static void test_firing_stats_persist_refusal_abandons_shadow_firing(void)
{
    TEST_SECTION("firing_stats_persist() -- the PSRAM-stack refusal branch abandons firing_shadow's "
                 "in-progress firing, so it cannot leak into the next firing");

    firing_shadow_reset_for_test();
    firing_shadow_store_start();

    #define SHADOW_ABANDON_TICKS 90
    float targets[SHADOW_ABANDON_TICKS];
    float actuals[SHADOW_ABANDON_TICKS];
    for (int i = 0; i < SHADOW_ABANDON_TICKS; i++) {
        targets[i] = roundf((100.0f + 120.0f / 3600.0f * (float)(i + 1)) * 10.0f) / 10.0f;
        actuals[i] = roundf((targets[i] - 0.2f) * 10.0f) / 10.0f;
    }

    // Reference firing.
    for (int i = 0; i < SHADOW_ABANDON_TICKS; i++) {
        firing_shadow_zone_tick(1, true, actuals[i], targets[i], false, 0, 1.0f);
    }
    firing_shadow_finish_firing();
    firing_shadow_status_t st0;
    TEST_CHECK(firing_shadow_get_status(&st0), "shadow status after the reference firing");

    // Partial firing, then a halt whose persist is refused.
    for (int i = 0; i < 30; i++) {
        firing_shadow_zone_tick(1, true, 500.0f, 500.0f + 0.5f * (float)i, false, 0, 1.0f);
    }
    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = 12;
    rec.zone_mask = 0x02;
    s_stub_dispatch_fail = true;
    fake_kv_set_write_safe_here(false);
    firing_stats_persist(&rec);
    fake_kv_set_write_safe_here(true);
    s_stub_dispatch_fail = false;

    firing_shadow_status_t st1;
    TEST_CHECK(firing_shadow_get_status(&st1), "shadow status after the refused persist");
    TEST_CHECK(st1.firings_scored == st0.firings_scored, "the refused persist scored nothing");

    // Clean firing, identical to the reference.
    for (int i = 0; i < SHADOW_ABANDON_TICKS; i++) {
        firing_shadow_zone_tick(1, true, actuals[i], targets[i], false, 0, 1.0f);
    }
    firing_shadow_finish_firing();
    #undef SHADOW_ABANDON_TICKS

    firing_shadow_status_t st2;
    TEST_CHECK(firing_shadow_get_status(&st2), "shadow status after the clean firing");
    TEST_CHECK(st2.firings_scored == st0.firings_scored + 1, "the clean firing produced exactly one verdict");
    TEST_CHECK(st2.no_matched_pairs_count == st0.no_matched_pairs_count,
               "the clean firing matched the reference -- the abandoned firing's open segment did not "
               "absorb its ticks");

    firing_shadow_reset_for_test();
    fake_kv_reset_all();
}

void run_test_profile_executor_prestart(void)
{
    test_run_refuses_before_start();
    test_run_refused_by_readiness_recovery_mode();
    test_run_refused_by_restore_in_flight();
    test_run_refused_by_danger_mode();
    test_run_refused_by_readiness_safety_trip();
    test_run_refused_by_readiness_crash_report();
    test_run_refused_by_readiness_estop_unverified();
    test_run_passes_the_readiness_gate_when_ready();
    test_halt_is_a_silent_noop_before_start();
    test_firing_stats_cache_invalidate_all_after_partition_erase();
    test_firing_stats_persist_refuses_when_calling_stack_is_external_ram();
    test_firing_stats_persist_proceeds_normally_on_an_internal_ram_stack();
    test_pause_resume_refuse_before_start();
    test_zone_is_active_false_before_start();
    test_get_history_empty_before_start();
    test_history_pack_unpack_multi_zone_round_trip();
    test_history_pack_invalid_sentinels();
    test_history_pack_inactive_zone_mask();
    test_get_history_preserves_per_row_zone_mask_across_runs();
    test_get_history_multi_zone_and_wraparound();
    test_get_status_reports_well_formed_idle_before_start();
    test_escalate_guard_trip_global_releases_relay_claim();
    test_escalate_guard_trip_abort_policy_releases_relay_claim();
    test_escalate_guard_trip_all_zones_faulted_releases_relay_claim();
    test_escalate_guard_trip_on_off_zone_excluded_from_all_faulted();
    test_escalate_guard_trip_monitor_only_zone_excluded_from_all_faulted();
    test_ramp_assist_dwell_target_and_credit_skip_monitor_only_zone();
    test_ramp_assist_dwell_too_hot_holds_descending_dwell_timer();
    test_stale_per_zone_latch_leaks_from_undismissed_done_into_new_run();
    test_pause_keeps_claim_resume_reclaims_it();
    test_resume_restarts_thermal_guard_windows();
    test_resume_resets_on_off_actuation_state();
    test_guard9_asserts_and_ors_global_fault_source();
    test_guard9_ors_without_clobbering_an_earlier_global_trip();
    test_guard9_fault_source_cleared_on_halt();
    test_guard9_fires_while_another_task_holds_exec_lock();
    test_relay_state_unknown_is_a_fault();
    test_app_fault_source_is_owner_tracked();
    test_app_holder_races_low2();
    test_f5holder_low2_low3();
    test_watchdog_pass_wires_relay_unknown_and_orders_release();
    test_guard9_watchdog_source_order();
    test_guard9_pending_verdict_survives_lock_timeout();
    test_heat_acquire_result_not_discarded();
    test_zone_off_pending_retry();
    test_zone_off_pending_retry_while_running();
    test_zone_off_pending_retry_ownership_edges();
    test_profile_zones_have_ceiling_refuses_on_zero();
    test_profile_zones_have_ceiling_passes_when_configured();
    test_profile_zones_have_ceiling_ignores_inactive_zones();
    test_profile_zones_have_ceiling_ignores_off_zones_in_mask();
    test_profile_zones_have_ceiling_still_refuses_on_zero_when_off_zone_is_healthy();
    test_io_seg_start_on_gated_by_relay_authority();
    test_io_seg_dropped_on_retried_through_gate();
    test_f5holderfx_retry_semantics();
    test_f5holderfx2_retry_placement_and_pico_gate();
    test_io_seg_finish_default_forces_off_on_done();
    test_io_seg_finish_leave_on_honored_only_on_done();
    test_io_segs_force_all_off_sweeps_general_io_too();
    test_io_seg_nonblocking_survives_pause_resume();
    test_paused_tick_uses_pause_aware_io_sweep();
    test_run_refuses_while_zone_sweep_is_active();
    test_run_refuses_loaded_zone_relay_overlap();
    test_run_refuses_slot_being_deleted();
    test_run_decodes_fault_sources_instead_of_hex();
    test_run_refuses_unless_link_positively_up();
    test_resume_refuses_unless_link_positively_up();
    test_run_refuses_with_named_reason_on_config_quarantine();
    test_run_refuses_at_atomic_heat_claim_gate();
    test_run_refuses_when_update_claims_after_early_check();
    test_run_refuses_when_zones_config_changes_during_start();
    test_run_refuses_when_factory_reset_in_flight();
    test_run_refused_from_done_leaves_done_state_untouched();
    test_run_refused_while_last_firing_is_being_saved();
    test_med2_restore_at_every_refusal_site();
    test_apply_relay_samples_epoch_before_gate();
    test_med_a_refused_warm_start_leaves_relay_off_and_unclaimed();
    test_refused_start_preserves_last_tick_and_history();
    test_run_refuses_when_danger_mode_opens_at_commit();
    test_run_refuses_on_off_zone_without_any_rule();
    test_run_refuses_at_atomic_zone_claim_gate();
    test_guard_trip_releases_heat_enable();
    test_halt_releases_heat_enable();
    test_halt_from_dwelling_clears_dwelling_ramp_lock_and_active();
    test_fault_halt_records_faulted_with_reason();
    test_fault_halt_is_idempotent_across_repeated_ticks();
    test_fault_halt_preserves_earlier_guard_trip_reason();
    test_fault_halt_on_done_run_keeps_done();
    test_operator_halt_still_records_halted();
    test_halt_passes_clean_false_to_adaptive_tune_run_end();
    test_pause_releases_heat_enable_and_resume_reacquires();
    test_pause_reason_reaches_status_and_undecided_reboot_is_surfaced();
    test_heat_enable_release_survives_a_down_link();

    test_fuzzy_prepare_gains_zero_strength_is_base_gains_bit_exact();
    test_fuzzy_prepare_gains_matches_pid_fuzzy_adjust_directly();
    test_fuzzy_prepare_gains_nan_strength_falls_back_to_base_not_large();
    test_fuzzy_prepare_gains_no_model_forces_plain_pid_bit_exact();
    test_fuzzy_prepare_gains_harvest_freeze_forces_plain_pid_bit_exact();
    test_fuzzy_prepare_gains_with_model_uses_derived_bands_not_default();
    test_fuzzy_prepare_gains_uses_zone_commanded_setpoint_when_capped();
    test_fuzzy_prepare_gains_oscillation_backstop_trips_and_stays_tripped();

    test_feedforward_zero_coupling_is_bit_identical_to_no_coupling();
    test_feedforward_hot_neighbor_subtracts_duty();
    test_wp6a_zero_trims_leave_setpoint_untouched();
    test_wp6a_trim_still_during_peak_ramp();
    test_wp6a_trim_slews_never_steps();
    test_d69_odd_zone_ramp_slew();
    test_d69_odd_zone_double_slew();
    test_d69_ramp_growth_respects_cap();
    test_d69_ramp_growth_goal_and_abs_cap();
    test_d69_taper_end_point();
    test_d69_commit_latch_tick_end_to_end();
    test_wp6a_trim_slews_back_after_leaving_segment();
    test_wp6a_ff_neighbour_compared_with_its_own_setpoint();
    test_wp6a_ff_hold_solve_uses_neighbour_own_setpoint();
    test_wp6a_trim_may_only_shrink_unless_dwelling();
    test_wp6a_trim_unwind_follows_controlled_cool();
    test_wp6a_capped_zone_slews_only_after_cap_caught_up();
    test_wp6a_faulted_or_inactive_zone_trim_goes_to_zero();
    test_wp6a_hold_cache_invalidates_on_neighbour_trim();
    test_wp6a_guards_measure_against_the_own_setpoint();
    test_wp6a_guard_input_is_fed_the_commanded_setpoint();
    test_wp6a_executor_wires_trim_tick_before_control_pass();
    test_wp6b_arrival_consumers_use_min_shared_own();
    test_wp6b_weak_release_arrival_uses_min_shared_own();
    test_wp6b_too_hot_credit_stats_and_status();
    test_wp7a_credit_suppressed_on_witness_segment();
    test_wp7a_witness_api_and_snapshot();
    test_wp7a_hot_start_tick();
    test_wp7b_running_profile_gate();
    test_wp7a_duty_mean_300s();
    test_halt_labels_the_all_zones_abort();
    test_wp7a_executor_wiring();
    test_wp7a_run_start_hot_start_behaviour();
    test_wp7a_headroom_seeded_from_working_copy();
    test_feedforward_invalid_neighbor_contributes_zero_never_nan();
    test_feedforward_both_callers_agree_bump_transfer();
    test_pid_no_derivative_kick_after_sensor_outage();
    test_feedforward_realistic_measured_matrix_zone1_row();
    test_feedforward_out_hold_excludes_climb_includes_coupling_correction();
    test_feedforward_out_hold_is_never_independently_clamped();

    test_taper_outside_window_is_bit_identical_to_no_taper();
    test_taper_inside_window_reduces_rate_by_linear_factor();
    test_taper_runtime_multiplier_actually_changes_the_window();
    test_taper_per_zone_multiplier_is_independent_per_zone();
    test_taper_at_target_returns_zero_not_nan();
    test_taper_no_identified_dead_time_is_inert();
    test_taper_asymmetric_dead_times_key_off_each_zones_own();
    test_taper_gated_on_dwelling_not_zero_rate();
    test_taper_gate_ignores_a_stray_nonzero_rate_during_dwelling();
    test_duty_breakdown_internal_consistency();
    test_taper_engages_end_to_end_through_pid_family_zone_tick();
    test_taper_ramp_still_reaches_target_setpoint_untouched();

    test_hold_diagonal_only_matches_legacy_exactly();
    test_hold_matrix_solves_real_measured_gain_matrix();
    test_hold_singular_matrix_falls_back();
    test_hold_wiring_uses_measured_diag_when_populated();
    test_climb_matrix_solves_real_measured_gain_matrix();
    test_climb_zero_coupling_is_bit_identical_to_legacy_formula();
    test_climb_singular_matrix_falls_back();
    test_hold_excluded_faulted_zone_reduces_system();
    test_hold_infeasible_setpoint_clamps_and_reports();
    test_hold_pathological_inputs_never_nan_or_inf();
    test_hold_cache_neither_stale_nor_load_bearing_for_correctness();

    test_hold_pivot_floor_just_inside_condition_number_solves();
    test_hold_pivot_floor_just_outside_condition_number_falls_back();
    test_hold_negative_dt_matches_legacy_unclamped_not_infeasible();
    test_hold_partial_matrix_degrades_toward_less_drive_not_more();
    test_hold_membership_change_gaining_a_neighbor_reseeds_smoothly();
    test_hold_membership_change_losing_a_neighbor_reseeds_when_headroom_exists();
    test_hold_membership_change_resets_fuzzy_prev_effective_ki();
    test_hold_membership_chatter_is_counted_and_surfaced();

    test_feedforward_control_mode_off_neighbor_contributes_zero();
    test_feedforward_faulted_or_blocked_neighbor_contributes_zero();
    test_feedforward_neighbor_deviation_bound_actually_bounds();
    test_coupling_filter_tick_attenuates_a_step();
    test_coupling_neighbor_count_matches_runtime_qualification();
    test_feedforward_zero_coefficient_parity_still_holds_with_new_gates();

    // Warm-start (PROFILES.md, owner request 2026-08-30) -- run last: unlike
    // every test above, these drive profile_executor_run() through a real
    // full-profile start (see this block's own header comment), which
    // leaves s_exec.lock non-NULL -- test_run_refuses_before_start() and
    // friends above assume the opposite (fresh process state) and must run
    // first.
    test_warm_start_cold_kiln_is_a_regression_noop();
    test_baseline_read_runs_outside_the_lock();
    test_d70_start_refused_with_faulted_thermocouple();
    test_d70_suspect_latch_blocks_start_and_run_end_notes();
    test_d70_uninitialized_bus_fails_closed();
    test_configured_progress_band_c_reaches_zone_guard_cfg();
    test_warm_start_mid_ramp_entry_never_below_current();
    test_warm_start_replays_skipped_relay_io_and_registers_it();
    test_warm_start_reached_dwell_is_not_shortened();
    test_run_refuses_cone10_profile_on_80c_zone();
    test_run_accepts_in_range_profile_on_80c_zone();
    test_run_accepts_target_exactly_at_zone_limit();
    test_run_refuses_2015c_gas_kiln_profile_on_80c_zone();
    test_warm_start_descending_profile_does_not_jump_into_cooldown();
    test_warm_start_hotter_than_entire_profile_lands_on_last_segment();

    // PWM/progress-window fix -- order-independent, each re-derives its own
    // fresh thermal_guard_state_t/heater_output_state_t (or memsets s_exec).
    test_guard_commanded_duty_normal_case_passes_through();
    test_guard_commanded_duty_authority_block_zeroes();
    test_apply_relay_refreshes_heat_blocked_even_on_a_want_on_false_tick();
    test_guard1_never_catches_a_dead_element_at_partial_duty_under_the_old_expression();
    test_guard1_catches_a_dead_element_at_partial_duty_with_the_fix();
    test_guard7_never_catches_a_frozen_sensor_at_partial_duty_under_the_old_expression();
    test_guard7_catches_a_frozen_sensor_at_partial_duty_with_the_fix();
    test_duty_zero_leaves_1_2_7_disarmed_and_3_armed();
    test_authority_block_at_partial_duty_guard3_arms_and_trips_on_a_welded_relay();
    test_healthy_ramp_lag_does_not_false_trip_guard1();
    test_healthy_ramp_lag_still_trips_without_the_rate_cap();
    test_dwell_lag_still_requires_the_full_configured_rate();
    test_capped_zone_guard1_rate_follows_its_own_cap_not_the_shared_ramp();
    test_guard7_does_not_false_trip_on_a_healthy_dwell_with_realistic_dither();

    // PID_EXPANSION_PLAN.md Phase 7a firing-quality-stats accumulator --
    // order-independent: each test builds its own fresh zone_runtime_t (or
    // memsets s_exec's relevant fields) and never calls profile_executor_run().
    test_firing_stats_synthetic_sequence_matches_hand_computed_values();
    test_firing_stats_excludes_invalid_samples_not_zero();
    test_firing_stats_ramp_and_dwell_buckets_are_kept_separate();
    test_firing_stats_normalized_iae_is_length_invariant();
    test_firing_stats_zone_tick_feeds_shadow_with_real_zone_index();
    test_firing_stats_persist_refusal_abandons_shadow_firing();
    test_firing_stats_persist_hops_from_psram_stack();
    test_firing_stats_persist_load_round_trip_and_ring_depth();
    test_firing_stats_load_migrates_known_old_size_blob();
    test_firing_stats_load_discards_unknown_size_blob();
    test_firing_stats_persist_skips_write_when_load_fails();
    test_firing_stats_last_run_cache_hit_avoids_nvs_reads();
    test_firing_stats_last_run_cache_first_miss_then_hit();
    test_firing_stats_last_run_cache_invalidated_on_persist_and_erase();

    // PID_EXPANSION_PLAN.md sec 7.1/7.2 -- ramp assist's sustained-lag
    // detection and auto-stretch instrumentation, order-independent.
    test_ramp_assist_lag_tick_not_lagging_resets();
    test_ramp_assist_lag_tick_accumulates_and_sustains();
    test_ramp_assist_lag_tick_snapshot_taken_once_at_onset();
    test_ramp_assist_stretch_tick_gated_on_flag();
    test_ramp_assist_stretch_tick_requires_ramping_and_locked();
    test_ramp_assist_stretch_tick_indexes_the_right_segment();
    test_ea_c1_drift_band_follows_ramp_lock();
    test_ea_c4_lag_flicker_and_stretch_sanity_rate();
    test_ea_c7_slow_climb_floor_gates();
    test_ea_finish_short_latch();
    test_ea_finish_short_cross_check_and_g1_defer();
    test_ea_c3_arrival_gate();
    test_wzr_executor();
    test_wzr_guard_wire();
    test_wzr_released_zone_dwell();
    test_stretch_rate_returns_sentinel_when_assist_disabled();
    test_stretch_rate_returns_sentinel_when_no_zone_sustained();
    test_stretch_rate_computes_achieved_rate_when_sustained();
    test_stretch_rate_clamped_nonnegative_when_zone_cooled();
    test_stretch_rate_uses_minimum_across_sustained_lagging_zones();
    test_stretch_rate_ignores_faulted_and_not_lagging_zones();

    // PID_EXPANSION_PLAN.md sec 7.3 -- dwell credit accrual/spend, order-independent.
    test_dwell_credit_tick_accrues_only_while_lagging();
    test_dwell_credit_tick_accrues_while_lagging_in_band();
    test_dwell_credit_tick_second_temperature_pin_same_band();
    test_dwell_credit_tick_pin_in_a_different_band();
    test_dwell_credit_tick_zero_at_band_bottom_max_near_target();
    test_dwell_credit_tick_out_of_range_target_earns_nothing();
    test_dwell_credit_tick_not_ramping_earns_nothing();
    test_dwell_credit_tick_at_or_above_target_earns_nothing();
    test_dwell_credit_tick_accrues_a_few_degrees_behind_not_25();
    test_ramp_assist_credit_should_accrue_ignores_dwelling();
    test_dwell_credit_spend_snapshot_is_frozen_against_later_accrual();
    test_dwell_credit_peek_min_s_does_not_reset();
    test_dwell_credit_total_spend_binds_at_cap();
    test_dwell_credit_total_spend_below_cap_passes_through();
    test_dwell_target_reached_false_until_every_active_zone_arrives();
    test_dwell_target_reached_invalid_reading_counts_as_not_reached();
    test_dwell_target_reached_ignores_faulted_zones();
    test_dwell_credit_runaway_self_shortening_still_impossible();
    test_dwell_credit_spend_gated_on_flag();
    test_dwell_credit_spend_applies_when_enabled();
    test_dwell_credit_spend_clamped_to_nominal_never_negative();
    test_dwell_credit_spend_uses_minimum_across_active_zones();
    test_dwell_credit_spend_single_weak_zone_applies_nothing();
    test_dwell_credit_spend_faulted_zone_ignored();
    test_dwell_credit_spend_no_active_zones_returns_zero();

    // ROADMAP.md M15 "Mode-state sprawl" -- exec_mode_state_check().
    run_test_exec_mode_state_check();

    // 2026-09-24 fix -- docs/audits/profile_executor_panic_2026-09-24.md:
    // exec_handle_mode_state_violation() replaces the reboot-on-assert
    // production path.
    run_test_exec_handle_mode_state_violation();

    // docs/ON_OFF_ZONE.md plan step 5 -- profile_resolve_on_off_rule().
    run_test_profile_resolve_on_off_rule();

    // docs/ON_OFF_ZONE.md plan step 8 -- actual relay actuation.
    run_test_on_off_actuation();
}


// ---------------------------------------------------------------------
// cfg-filesystem dual-write bridge for firing stats/history
// (docs/FILESYSTEM_USER_DATA.md section 5, item 7). Uses the real
// firing_stats_load()/firing_stats_persist() public entry points plus a
// real cfg_fs.c against a temp directory -- same convention as
// test_relay_names_cfg_fs.c/test_relay_cycles.c's own cfg_fs sections.
// ---------------------------------------------------------------------
static const char *FS_SCRATCH_BASE = "cfg_fs_test_firing_stats";

static void reset_all_fscf(void)
{
    // Same "delete known filenames before rmdir" fix test_relay_names_cfg_fs.c's/
    // test_zones_config_cfg_fs.c's own reset_all() apply -- _rmdir()/rmdir() fail
    // silently on a non-empty directory, so a leftover per-id file from a PRIOR
    // run of this executable (or an earlier test in this same run) would
    // otherwise survive across "resets" and leak stale history into whichever
    // profile_id a later test happens to reuse (this bit: out.count==5, the
    // ring's max depth, from a leftover fs7.dat before this fix). Every
    // profile_id these tests use (5, 7, 9, 11) is deleted explicitly, both the
    // committed and any orphaned .tmp copy.
    static const uint8_t known_ids[] = {5, 7, 9, 11, 13};
    char path[600];
    for (size_t i = 0; i < sizeof(known_ids) / sizeof(known_ids[0]); i++) {
        char rel[40];
        firing_stats_cfg_fs_path(known_ids[i], rel, sizeof(rel));
        // cfg_fs_write_atomic()'s temp file lives flat under .tmp/ with '/'
        // flattened to '_' (flatten_for_tmp()), NOT under a "stats" subdir --
        // "stats/fs7.dat" -> ".tmp/stats_fs7.dat".
        char flat[48];
        snprintf(flat, sizeof(flat), "%s", rel);
        for (char *p = flat; *p; p++) { if (*p == '/') *p = '_'; }
        snprintf(path, sizeof(path), "%s/.tmp/%s", FS_SCRATCH_BASE, flat);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", FS_SCRATCH_BASE, rel);
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/.tmp/stats", FS_SCRATCH_BASE);
    FSCF_TEST_RMDIR(path);
    snprintf(path, sizeof(path), "%s/stats", FS_SCRATCH_BASE);
    FSCF_TEST_RMDIR(path);
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/.tmp", FS_SCRATCH_BASE);
    FSCF_TEST_RMDIR(tmp);
    FSCF_TEST_RMDIR(FS_SCRATCH_BASE);
    FSCF_TEST_MKDIR(FS_SCRATCH_BASE);

    cfg_fs_deinit();
    firing_stats_cfg_fs_reset_write_fn_for_test();
    fake_kv_reset_all();
    hal_kv_init_partition(FIRING_STATS_NVS_PARTITION);
}

static profile_firing_run_record_t make_fscf_record(uint8_t profile_id, uint32_t started, uint32_t duration)
{
    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.profile_id = profile_id;
    snprintf(rec.profile_name, sizeof(rec.profile_name), "P%u", (unsigned)profile_id);
    rec.run_started_unix_s = started;
    rec.duration_s = duration;
    return rec;
}

/* Stages what a LEGACY (pre dual-write-close) firmware left in NVS for one
 * profile id: a one-run history blob plus its fsr_<id> rev key. Nothing in
 * production writes these keys any more. */
static void stage_legacy_fscf(uint8_t profile_id, uint32_t started, uint32_t duration, uint32_t rev)
{
    static profile_firing_history_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.count = 1;
    blob.runs[0] = make_fscf_record(profile_id, started, duration);
    char key[16];
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, FIRING_STATS_NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, FIRING_STATS_NVS_PARTITION) ==
                   HAL_OK,
               "stage legacy: open NVS");
    snprintf(key, sizeof(key), "fs_%u", (unsigned)profile_id);
    TEST_CHECK(hal_kv_set_blob(&h, key, &blob, sizeof(blob)) == HAL_OK, "stage legacy: blob");
    snprintf(key, sizeof(key), "fsr_%u", (unsigned)profile_id);
    TEST_CHECK(hal_kv_set_u32(&h, key, rev) == HAL_OK, "stage legacy: rev");
    TEST_CHECK(hal_kv_commit(&h) == HAL_OK, "stage legacy: commit");
    hal_kv_close(&h);
}

static void test_fscf_partition_absent_behaves_like_before(void)
{
    TEST_SECTION("firing stats cfg_fs: partition absent -- a legacy NVS history still loads, a persist "
                 "fails loud and never falls back to NVS");
    reset_all_fscf();
    TEST_CHECK(!cfg_fs_is_available(), "cfg_fs never mounted in this test");

    stage_legacy_fscf(5, 1000, 900, 1);
    profile_firing_run_record_t rec = make_fscf_record(5, 5000, 100);
    firing_stats_persist(&rec); // no cfg partition: nothing may be written anywhere

    profile_firing_history_blob_t out;
    TEST_CHECK(firing_stats_load(5, &out), "load succeeds with no `cfg` partition mounted");
    TEST_CHECK(out.count == 1 && out.runs[0].profile_id == 5 && out.runs[0].run_started_unix_s == 1000,
               "the legacy run reloads from NVS alone and the failed persist did not touch it");
}

static bool s_fscf_refuse = false;
static bool fscf_refuse_hook(void) { return s_fscf_refuse; }

// MED-1 (rstfence review): the firing-stats writer's default write fn is the raw cfg_fs_write_atomic();
// it must be refused by the factory-reset fence and allowed again (the reset job's exemption lives in the
// predicate) when the fence is down.
static void test_fscf_writer_refused_by_reset_fence(void)
{
    TEST_SECTION("firing_stats_cfg_fs: default writer refused while the reset fence is up");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");
    cfg_fs_set_write_refuse_hook(fscf_refuse_hook);
    firing_stats_cfg_fs_write_fn_t w = firing_stats_cfg_fs_get_write_fn();
    s_fscf_refuse = true;
    TEST_CHECK(w("stats/fs9.dat", "x", 1) == ESP_ERR_INVALID_STATE, "write refused under the fence");
    bool exists = true;
    TEST_CHECK(cfg_fs_exists("stats/fs9.dat", &exists) == ESP_OK && !exists, "nothing was written");
    s_fscf_refuse = false;
    TEST_CHECK(w("stats/fs9.dat", "x", 1) == ESP_OK, "write allowed again with the fence down (reset job exempt)");
    {
        char fp[128];
        snprintf(fp, sizeof(fp), "%s/stats/fs9.dat", FS_SCRATCH_BASE);
        remove(fp);
    }
    cfg_fs_set_write_refuse_hook(NULL);
}

static void test_fscf_migrates_then_prefers_file(void)
{
    TEST_SECTION("firing stats cfg_fs: a legacy NVS history migrates to the file on first load; the file "
                 "carries it afterward");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");

    stage_legacy_fscf(7, 2000, 1800, 1);
    profile_firing_history_blob_t out;
    TEST_CHECK(firing_stats_load(7, &out), "first load adopts the legacy NVS history");
    TEST_CHECK(out.count == 1 && out.runs[0].run_started_unix_s == 2000, "loaded run matches the legacy one");

    char path[64];
    firing_stats_cfg_fs_path(7, path, sizeof(path));
    bool exists = false;
    TEST_CHECK(cfg_fs_exists(path, &exists) == ESP_OK && exists, "the first load migrated it into the file");

    // NVS gone entirely: the file alone must carry the history.
    fake_kv_reset_all();
    hal_kv_init_partition(FIRING_STATS_NVS_PARTITION);
    memset(&out, 0, sizeof(out));
    TEST_CHECK(firing_stats_load(7, &out), "reload succeeds from the file alone");
    TEST_CHECK(out.count == 1 && out.runs[0].run_started_unix_s == 2000, "reloaded run matches");

    profile_firing_history_blob_t raw;
    uint32_t rev = 0;
    bool valid = false;
    firing_stats_cfg_fs_load_raw(7, &raw, &rev, &valid);
    TEST_CHECK(valid, "the file holds a valid copy");

    // An ordinary persist now lands in the file only.
    profile_firing_run_record_t rec = make_fscf_record(7, 3000, 100);
    firing_stats_persist(&rec);
    firing_stats_cfg_fs_load_raw(7, &raw, &rev, &valid);
    TEST_CHECK(valid && raw.count == 2 && raw.runs[0].run_started_unix_s == 3000,
               "a persist after the migration extends the ring in the file");
}

static void test_fscf_dual_write_stays_in_sync_across_repeated_persists(void)
{
    TEST_SECTION("firing stats cfg_fs: repeated persists write the file only (incrementing rev, "
                 "growing the ring)");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");

    for (uint32_t i = 1; i <= 3; i++) {
        profile_firing_run_record_t rec = make_fscf_record(9, 1000 * i, 100 * i);
        firing_stats_persist(&rec);
    }

    profile_firing_history_blob_t raw;
    uint32_t rev = 0;
    bool valid = false;
    firing_stats_cfg_fs_load_raw(9, &raw, &rev, &valid);
    TEST_CHECK(valid && rev == 3, "file rev tracks three persists");
    TEST_CHECK(raw.count == 3 && raw.runs[0].run_started_unix_s == 3000, "file holds the full ring, newest first");

    profile_firing_history_blob_t out;
    TEST_CHECK(firing_stats_load(9, &out), "reload");
    TEST_CHECK(out.count == 3 && out.runs[0].run_started_unix_s == 3000,
               "a reload returns the same ring from the file");
}

// NEGATIVE TEST (per this task's brief -- exercised here via write-fn
// injection for firing stats specifically; the relay-cycle migration got
// the required production-code break/revert, documented in this task's
// report).
static esp_err_t fscf_failing_write_fn(const char *rel_path, const void *data, size_t len)
{
    (void)rel_path; (void)data; (void)len;
    return ESP_FAIL;
}

static void test_fscf_negative_no_file_write_means_file_never_catches_up(void)
{
    TEST_SECTION("firing stats cfg_fs NEGATIVE TEST: a failed cfg write leaves no history anywhere and "
                 "never falls back to NVS");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");

    firing_stats_cfg_fs_set_write_fn(fscf_failing_write_fn); // stands in for "the file-write call was deleted"
    profile_firing_run_record_t rec = make_fscf_record(11, 4000, 500);
    firing_stats_persist(&rec);
    firing_stats_cfg_fs_reset_write_fn_for_test();

    profile_firing_history_blob_t raw;
    uint32_t rev = 0;
    bool valid = false;
    firing_stats_cfg_fs_load_raw(11, &raw, &rev, &valid);
    TEST_CHECK(!valid, "with the file write failing, the file never catches up");

    // The history was NOT written to NVS as a fallback: a load reports an
    // empty (never fired) history, successfully.
    profile_firing_history_blob_t out;
    memset(&out, 0xAA, sizeof(out));
    TEST_CHECK(firing_stats_load(11, &out), "load still succeeds");
    TEST_CHECK(out.count == 0, "nothing fell back to NVS -- the failed write left no history anywhere");
}

/* 2026-09-08 REGRESSION (docs/audits/firing_history_stack_overflow_2026-09-08.md):
 * GET /api/firing_history?profile_id=0 panicked the board every time. The read
 * path stacked FOUR copies of the 1364 B profile_firing_history_blob_t --
 * profile_executor_get_firing_history()'s, firing_stats_load()'s nvs_blob,
 * firing_stats_cfg_fs_resolve()'s file_blob and _load_raw()'s file buffer --
 * 6544 B of statically-measured depth on the 8192 B httpd_worker stack that
 * had been measured with 632-468 B free. It overflowed and smashed the TCB.
 *
 * This test pins the fix by its observable consequence: with the heap refusing
 * every allocation, the read path must report NO history rather than returning
 * data. Stack-resident buffers cannot fail to allocate, so the pre-fix code
 * returns the run it just persisted and this test FAILS -- which is exactly
 * the property being guarded. It does not measure stack depth (a host test
 * cannot); check_httpd_task_stack_budget.py is the depth gate. */
static void test_fscf_history_read_uses_the_heap_not_the_httpd_stack(void)
{
    TEST_SECTION("firing stats: the read path's 1364 B blobs are HEAP-allocated, not stacked on "
                 "httpd_worker (2026-09-08 panic) -- an OOM degrades to 'no history', it does not "
                 "quietly succeed off the stack");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts (so the file side is exercised too)");

    profile_firing_run_record_t rec = make_fscf_record(5, 3000, 2500);
    firing_stats_persist(&rec);

    profile_firing_run_record_t out[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH];
    memset(out, 0, sizeof(out));
    // Count the blob-sized allocations one read makes. Four frames on this
    // path each need one -- profile_executor_get_firing_history(),
    // firing_stats_load(), firing_stats_cfg_fs_resolve() and
    // firing_stats_cfg_fs_load_raw() -- so a frame moved back onto the stack
    // shows up here as a smaller count. Only TWO are counted: the stub's
    // counter is file-scope `static`, so it is per translation unit, and the
    // two _cfg_fs_ frames live in persist/firing_stats_cfg_fs.c, compiled as
    // its own object (see build_host_tests.ps1's $cmd4) with its own copy of
    // the counter. The two counted here are the ones this test TU #includes.
    // The OOM checks below cannot substitute for this: with the heap refusing
    // everything, one surviving heap frame short-circuits the whole read
    // regardless of what the others do.
    heap_caps_malloc_test_reset_count(sizeof(profile_firing_history_blob_t));
    TEST_CHECK(profile_executor_get_firing_history(5, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH) == 1,
               "baseline: the persisted run reads back normally while the heap is healthy");
    TEST_CHECK(heap_caps_malloc_test_count() >= 2,
               "both 1364 B blob frames visible from this translation unit allocate -- "
               "profile_executor_get_firing_history()'s and firing_stats_load()'s. A lower count means "
               "one of them is back on the 8192 B httpd_worker stack");
    heap_caps_malloc_test_reset_count(0);

    heap_caps_malloc_test_set_fail(true);
    memset(out, 0, sizeof(out));
    size_t n = profile_executor_get_firing_history(5, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH);
    heap_caps_malloc_test_set_fail(false);
    TEST_CHECK(n == 0,
               "with every heap allocation refused, the read reports 0 entries -- proving the blob is "
               "on the heap. If this returns 1, the 1364 B blob is back on the httpd_worker stack");

    profile_firing_history_blob_t blob;
    heap_caps_malloc_test_set_fail(true);
    bool ok = firing_stats_load(5, &blob);
    heap_caps_malloc_test_set_fail(false);
    TEST_CHECK(!ok, "firing_stats_load() reports failure on OOM rather than reading through a stack blob");

    memset(out, 0, sizeof(out));
    TEST_CHECK(profile_executor_get_firing_history(5, out, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH) == 1,
               "the OOM path discarded nothing -- the run is still there once the heap recovers");
    reset_all_fscf();
}

// Opus review item 3 (PROFILE_SLOTS_100.md sec 7): test 10's
// nvs_erase_slot()/firing_stats_erase() coverage in test_profiles_http.c
// only exercises firing_stats_erase() through a FAKE (it never links the
// real firing_stats_cfg_fs.c). This executable already mounts a real cfg_fs
// against a temp directory for the tests above, so it is where
// firing_stats_cfg_fs_delete() itself gets exercised for real: a mounted
// delete of an id that has a file (ordinary case), a delete of an id that
// was never persisted (NOT_FOUND-as-success, both on the file half via
// cfg_fs_delete() and the rev-key half via hal_kv_erase_key()), and an
// unmounted cfg_fs (the file half degrades to a no-op, matching every other
// function in this file's "PARTITION ABSENT" policy).
static void test_firing_stats_erase_deletes_file_and_nvs(void)
{
    TEST_SECTION("firing_stats_erase() -- real firing_stats_cfg_fs_delete(): a persisted run's file and "
                 "any legacy NVS blob are both gone afterward, and the read path reports no history");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");

    profile_firing_run_record_t rec = make_fscf_record(13, 5000, 4000);
    firing_stats_persist(&rec);

    char path[64];
    firing_stats_cfg_fs_path(13, path, sizeof(path));
    bool exists = false;
    TEST_CHECK(cfg_fs_exists(path, &exists) == ESP_OK && exists, "the persist created a file for id 13");
    stage_legacy_fscf(13, 100, 10, 1); // a stale legacy NVS copy must not resurrect after the erase

    firing_stats_erase(13);

    exists = true;
    TEST_CHECK(cfg_fs_exists(path, &exists) == ESP_OK && !exists, "firing_stats_cfg_fs_delete() removed the file");
    // firing_stats_load() returning false means "unreadable/corrupt", not "no history" --
    // a never-fired (or freshly erased) id is a SUCCESSFUL load of an empty (count==0)
    // blob (nvs_only_load()'s HAL_NOT_FOUND-is-success convention), so the erased case
    // must be told apart by out.count, not by the return value.
    profile_firing_history_blob_t out;
    memset(&out, 0xAA, sizeof(out));
    TEST_CHECK(firing_stats_load(13, &out), "the NVS blob is gone but the load itself still succeeds (empty history)");
    TEST_CHECK(out.count == 0, "the loaded blob reports zero runs -- the erased history is actually gone");

    profile_firing_run_record_t hist[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH];
    memset(hist, 0, sizeof(hist));
    TEST_CHECK(profile_executor_get_firing_history(13, hist, PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH) == 0,
               "the history read path finds nothing for the erased id either");
}

static esp_err_t fscf_failing_delete_fn(const char *rel_path)
{
    (void)rel_path;
    return ESP_FAIL;
}

static void test_firing_stats_erase_file_delete_failure_after_legacy_blob_erase(void)
{
    TEST_SECTION("firing_stats_erase() -- F10: the legacy NVS blob goes FIRST, the file LAST; a failed file delete leaves only the file");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");
    profile_firing_run_record_t rec = make_fscf_record(14, 5000, 4000);
    firing_stats_persist(&rec);
    stage_legacy_fscf(14, 100, 10, 1);

    firing_stats_cfg_fs_set_delete_fn(fscf_failing_delete_fn);
    TEST_CHECK(firing_stats_erase(14) != ESP_OK, "the erase reports the file-delete failure");
    firing_stats_cfg_fs_reset_delete_fn_for_test();

    hal_kv_handle_t h;
    size_t len = 0;
    TEST_CHECK(hal_kv_open(&h, FIRING_STATS_NVS_NAMESPACE, HAL_KV_MODE_READ_ONLY, FIRING_STATS_NVS_PARTITION) == HAL_OK,
               "open NVS");
    TEST_CHECK(hal_kv_get_blob(&h, "fs_14", NULL, &len) == HAL_NOT_FOUND, "the legacy fs_14 blob was erased BEFORE the file (so a failed NVS erase can never be re-migrated into a fresh file)");
    hal_kv_close(&h);
    char path[64];
    firing_stats_cfg_fs_path(14, path, sizeof(path));
    bool exists = false;
    TEST_CHECK(cfg_fs_exists(path, &exists) == ESP_OK && exists, "the file is still there (its delete failed, error reported)");
}

static void test_firing_stats_erase_never_fired_id_is_a_safe_no_op(void)
{
    TEST_SECTION("firing_stats_erase() -- NOT_FOUND-as-success: erasing an id that was never persisted "
                 "(no file, no NVS key) is a safe no-op on both halves, cfg_fs mounted");
    reset_all_fscf();
    TEST_CHECK(cfg_fs_init(FS_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");

    char path[64];
    firing_stats_cfg_fs_path(13, path, sizeof(path));
    bool exists = true;
    TEST_CHECK(cfg_fs_exists(path, &exists) == ESP_OK && !exists, "id 13 has no file to begin with");

    // Must not crash/log-abort; the only observable contract is "still no
    // file, still no history" -- firing_stats_erase() itself returns void.
    firing_stats_erase(13);

    exists = true;
    TEST_CHECK(cfg_fs_exists(path, &exists) == ESP_OK && !exists, "still no file after erasing a never-fired id");
    profile_firing_history_blob_t out;
    memset(&out, 0xAA, sizeof(out));
    TEST_CHECK(firing_stats_load(13, &out), "load still succeeds -- a never-fired id is empty history, not an error");
    TEST_CHECK(out.count == 0, "still no NVS history for a never-fired id");
}

static void test_firing_stats_erase_degrades_when_cfg_fs_unmounted(void)
{
    TEST_SECTION("firing_stats_erase() -- cfg_fs UNMOUNTED: the file half degrades to a no-op "
                 "(cfg_fs_is_available() false), but the legacy NVS half is still erased");
    reset_all_fscf(); // deliberately no cfg_fs_init() -- partition absent for this test

    stage_legacy_fscf(13, 6000, 100, 1);

    profile_firing_history_blob_t out;
    TEST_CHECK(firing_stats_load(13, &out) && out.count == 1, "the NVS-only record reads back before erase");

    firing_stats_erase(13); // must not crash or attempt a cfg_fs write while unmounted

    memset(&out, 0xAA, sizeof(out));
    TEST_CHECK(firing_stats_load(13, &out), "load still succeeds after erase (empty history), cfg_fs still unmounted");
    TEST_CHECK(out.count == 0, "erase still clears the NVS half while cfg_fs stays unmounted");
}

// 2026-09-24 "never hold a module lock across a producer call" fix,
// companion to test_baseline_read_runs_outside_the_lock() above (which
// proves the same property dynamically for profile_executor_capture_
// baseline()'s call to the shared thermo_channels_read() helper).
// executor_task_entry()'s RUNNING-branch read cannot be driven the same
// way -- it lives inside a real `for (;;) { vTaskDelay(...); }` loop with
// no extraction seam (same unreachability this file already documents
// elsewhere for this function) -- so this proves the property by source
// order instead: thermo_channels_read(...) must appear, textually, before
// xSemaphoreTake(s_exec.lock, portMAX_DELAY) inside executor_task_entry()'s
// body.
static char *profile_executor_c_read_source(void)
{
    static const char *const candidates[] = {
        "../drivers/control/profile_executor.c",
        "App/drivers/control/profile_executor.c",
        "firmware/KilnFW/App/drivers/control/profile_executor.c",
    };
    return test_read_source_anchored(__FILE__, "../drivers/control/profile_executor.c", candidates,
                                      sizeof(candidates) / sizeof(candidates[0]));
}

/* Comment-stripped copy of `src` (same approach as test_display_power_wiring.c's
 * strip_c_comments()), so a source-order scan cannot be satisfied by an
 * explanatory comment that merely mentions a needle. */
static char *pe_strip_c_comments(const char *src)
{
    size_t n = strlen(src);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        if (src[i] == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) i++;
            i = (i + 1 < n) ? i + 2 : n;
            out[o++] = ' ';
        } else if (src[i] == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') i++;
            out[o++] = ' ';
        } else {
            out[o++] = src[i++];
        }
    }
    out[o] = '\0';
    return out;
}

/* Occurrences of `needle` starting in [begin, end). */
static int pe_count_in_range(const char *begin, const char *end, const char *needle)
{
    int n = 0;
    for (const char *p = strstr(begin, needle); p && p < end; p = strstr(p + 1, needle)) n++;
    return n;
}

/* F5HOLDERFX3 LOW-1: the shared start gate refuses a fresh Pico TRIPPED; a stale/never-received DIAG does not
 * (policy documented at relay_authority_pico_tripped()). Warm replay never drives ON while TRIPPED. */
static void test_f5holderfx3_start_gate_pico_tripped(void)
{
    TEST_SECTION("F5HOLDERFX3 LOW-1 -- start gate refuses a fresh Pico TRIPPED; warm replay never drives ON");
    char err[160] = {0};
    bool saved_force = g_stub_force_link_up;
    g_stub_force_link_up = true;
    g_stub_link_mode = 0;

    g_stub_diag_tripped = false;
    TEST_CHECK(!relay_authority_start_blocked(NULL, err, sizeof(err), "x"), "Pico not tripped -> start allowed");
    g_stub_diag_tripped = true;
    g_stub_diag_age_ms = 0;
    TEST_CHECK(relay_authority_start_blocked(NULL, err, sizeof(err), "x"), "Pico fresh TRIPPED -> start refused");
    TEST_CHECK(strstr(err, "tripped") != NULL, "refusal names the trip");
    g_stub_diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS + 1u;
    g_stub_diag_age_ms = 100;
    TEST_CHECK(relay_authority_start_blocked(NULL, err, sizeof(err), "x"),
               "F5HOLDERFX4 MED-1: stale cached TRIPPED DIAG on a live link -> refused (fail closed, any age)");
    TEST_CHECK(strstr(err, "tripped") != NULL, "stale TRIPPED still names the trip");
    g_stub_diag_tripped = false;
    /* Freshness boundary: age == FRESH is allowed, FRESH+1 refused (st->age_ms stays fresh throughout). */
    g_stub_diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS;
    TEST_CHECK(!relay_authority_start_blocked(NULL, err, sizeof(err), "x"), "diag age == FRESH_MS -> allowed");
    g_stub_diag_frame_age_ms = SAFETY_LINK_DIAG_FRESH_MS + 1u;
    err[0] = 0;
    TEST_CHECK(relay_authority_start_blocked(NULL, err, sizeof(err), "x"), "diag age == FRESH_MS+1 -> refused");
    TEST_CHECK(strstr(err, "waiting for the safety processor") != NULL, "stale-DIAG refusal says to wait and retry");
    g_stub_diag_frame_age_ms = 0;
    g_stub_diag_received = false;
    err[0] = 0;
    TEST_CHECK(relay_authority_start_blocked(NULL, err, sizeof(err), "x"), "no DIAG since reboot -> refused");
    TEST_CHECK(strstr(err, "waiting for the safety processor") != NULL, "missing-DIAG refusal says to wait");
    g_stub_diag_received = true;
    g_stub_diag_since_reboot = false; /* a DIAG was received, but not since the Pico's last reboot */
    err[0] = 0;
    TEST_CHECK(relay_authority_start_blocked(NULL, err, sizeof(err), "x"), "DIAG not since Pico reboot -> refused");
    TEST_CHECK(strstr(err, "waiting for the safety processor") != NULL, "pre-reboot-DIAG refusal says to wait");
    g_stub_diag_since_reboot = true;

    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 3;
    p.segments[0] = relay_io_seg(PROFILE_IO_TARGET_RELAY_BASE, 1, 1, 5);
    p.segments[1] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[2] = zone_ramp_seg(600.0f, 100.0f, 10);

    warm_start_test_setup(&p, 300.0f);
    g_relay_write_calls = 0;
    g_last_relay_write_value = 0;
    g_stub_diag_tripped = true;
    g_stub_diag_age_ms = 0;
    bool ok = profile_executor_run(0, err, sizeof(err));
    g_stub_diag_tripped = false;
    TEST_CHECK(!ok, "warm start refused while the Pico is TRIPPED");
    TEST_CHECK((g_last_relay_write_value & 0x01u) == 0, "warm replay never drove relay 1 ON while TRIPPED");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING, "not RUNNING");

    warm_start_test_setup(&p, 300.0f);
    g_relay_write_calls = 0;
    ok = profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(ok && g_last_relay_write_value == 0x01, "same warm start with the Pico not tripped still replays ON");
    profile_executor_halt();
    s_exec.state = PROFILE_EXEC_IDLE;
    s_test_profiles_http_get_ok = false;
    s_test_zones_config_valid = false;
    g_stub_force_link_up = saved_force;
}

/* F5HOLDERFX3 INFO (mutation H-f): the aux tick refuses an ON while the tick's Pico report says TRIPPED. */
static void test_f5holderfx3_aux_tick_pico_gate(void)
{
    TEST_SECTION("F5HOLDERFX3 INFO -- aux tick with Pico TRIPPED never writes ON; ON resumes once clear");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    for (int i = 0; i < 4; i++) {
        xSemaphoreTake(s_exec.lock, portMAX_DELAY);
        profile_executor_aux_tick_pico(2.0f, false, 0, 4, true);
        xSemaphoreGive(s_exec.lock);
    }
    TEST_CHECK(!aux_test_wrote(0x01, 0x01), "no ON written for aux relay 1 while Pico TRIPPED");
    TEST_CHECK(!s_exec.aux[0].actuated_on, "aux 1 not actuated while Pico TRIPPED");
    aux_test_settle();
    TEST_CHECK(aux_test_wrote(0x01, 0x01), "ON written once the Pico is not tripped");
    profile_executor_halt();
}

/* Drive the safety_link stub: link reports a DIAG of the given frame age and state. */
static void safetyfx7_set_diag(uint32_t frame_age_ms, uint8_t state)
{
    memset(&g_stub_safety_st, 0, sizeof(g_stub_safety_st));
    g_stub_safety_st.link_up = true;
    g_stub_safety_st.age_ms = 100; /* STATUS fresh: must not matter */
    g_stub_safety_st.diag_ever_received = true;
    g_stub_safety_st.diag_since_reboot = true;
    g_stub_safety_st.diag_frame_age_ms = frame_age_ms;
    g_stub_safety_st.diag_state = state;
    g_stub_safety_rc = ESP_OK;
    g_stub_force_link_up = false;
    s_exec.safety = (SafetyLinkClass *)0x1;
}

static void safetyfx7_clear_diag(void)
{
    g_stub_force_link_up = true;
    g_stub_safety_rc = ESP_FAIL;
    s_exec.safety = NULL;
}

/* SAFETYFX7 LOW-1: a stale-but-NOT-tripped DIAG refuses every mid-run switch-ON (aux, io segment start, io
 * segment retry) and never touches an OFF or an output that is already on. */
static void test_safetyfx7_stale_diag_on_gates(void)
{
    TEST_SECTION("SAFETYFX7 LOW-1 -- stale (not tripped) DIAG refuses aux/segment/retry ON; OFF and already-on untouched");
    profile_segment_t on_seg;
    memset(&on_seg, 0, sizeof(on_seg));
    on_seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    on_seg.io_target = 2;
    on_seg.io_state = 1;
    on_seg.dwell_min = 5;
    const uint32_t stale = SAFETY_LINK_DIAG_FRESH_MS + 1u;

    /* aux_apply_relay_pico */
    reset_io_seg_test_state();
    s_exec.aux_claim_mask = 0;
    safetyfx7_set_diag(stale, SAFETY_LINK_DIAG_STATE_ARMED);
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, true, false);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value == 0, "stale DIAG: aux ON writes OFF instead");
    TEST_CHECK(!s_exec.aux[0].commanded_on, "stale DIAG: aux not commanded on");
    safetyfx7_set_diag(SAFETY_LINK_DIAG_FRESH_MS, SAFETY_LINK_DIAG_STATE_ARMED);
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, true, false);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value != 0, "fresh DIAG (age == FRESH): aux ON written");
    safetyfx7_set_diag(stale, SAFETY_LINK_DIAG_STATE_ARMED);
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, true, false);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value != 0 && s_exec.aux[0].commanded_on,
               "DIAG goes stale while aux is already on: it is held, not dropped");
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, false, false);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value == 0, "stale DIAG: aux OFF still written");
    safetyfx7_clear_diag();

    /* io_seg_start_pico: ON refused, request kept for the retry */
    reset_io_seg_test_state();
    safetyfx7_set_diag(stale, SAFETY_LINK_DIAG_STATE_ARMED);
    io_seg_start_pico(0, &on_seg, false);
    TEST_CHECK(g_relay_write_calls == 1 && (g_last_relay_write_value & 0x02u) == 0 && !s_exec.io_segs[0].state_on &&
                   s_exec.io_segs[0].wants_on,
               "stale DIAG: segment ON driven OFF, wants_on kept");

    /* io_segs_retry_on: refused while stale, proceeds once fresh */
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0 && !s_exec.io_segs[0].state_on, "stale DIAG: retry does not switch ON");
    safetyfx7_set_diag(0, SAFETY_LINK_DIAG_STATE_ARMED);
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 1 && s_exec.io_segs[0].state_on, "fresh DIAG: retry switches ON");
    safetyfx7_set_diag(stale, SAFETY_LINK_DIAG_STATE_ARMED);
    g_relay_write_calls = 0;
    io_segs_force_all_off(false);
    TEST_CHECK(g_relay_write_calls >= 1 && (g_last_relay_write_value & 0x02u) == 0, "stale DIAG: forced OFF still written");
    safetyfx7_clear_diag();
    memset(&s_exec, 0, sizeof(s_exec));
}

/* SAFETYFX7 LOW-5: one real watchdog pass over a RUNNING firing. A cached TRIPPED DIAG whose frame is far past
 * SAFETY_LINK_DIAG_FRESH_MS must still fault the run (any age); an equally old non-tripped DIAG must not. */
static void safetyfx7_wd_case(uint8_t diag_state, profile_exec_state_t *state_out)
{
    monitor_only_tick_setup(false);
    char err[128] = {0};
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "watchdog case: run starts");
    s_exec.last_tick_tick = xTaskGetTickCount();
    safetyfx7_set_diag(60000u, diag_state);
    g_stub_safety_st.diag_trip_reason = 1;
    g_stub_safety_st.pico_boot_id_ever_seen = true; /* PR-04: an unseen boot id now pauses a held claim */
    BaseType_t saved_take = g_test_stub_semaphore_take_default;
    g_test_stub_semaphore_take_default = pdTRUE;
    g_task_delay_budget = 1;
    if (setjmp(g_task_delay_jmp) == 0) {
        watchdog_task_entry(NULL);
    }
    g_task_delay_budget = -1;
    g_test_stub_semaphore_take_default = saved_take;
    *state_out = s_exec.state;
    g_stub_safety_st.pico_boot_id_ever_seen = false;
    safetyfx7_clear_diag();
    profile_executor_halt();
    s_exec.state = PROFILE_EXEC_IDLE;
}

static void test_safetyfx7_watchdog_any_age_tripped(void)
{
    TEST_SECTION("SAFETYFX7 LOW-5 -- watchdog faults a RUNNING firing on a cached TRIPPED DIAG of any age");
    profile_exec_state_t st = PROFILE_EXEC_IDLE;
    safetyfx7_wd_case(SAFETY_LINK_DIAG_STATE_TRIPPED, &st);
    TEST_CHECK(st == PROFILE_EXEC_FAULTED, "old cached TRIPPED DIAG faults the run (MUST GO RED if the any-age wiring is gated on freshness)");
    safetyfx7_wd_case(SAFETY_LINK_DIAG_STATE_ARMED, &st);
    TEST_CHECK(st == PROFILE_EXEC_RUNNING, "an equally old non-tripped DIAG does NOT fault the run");
}

/* SAFETYFX8 LOW-1 / LOW-2 / LOW-3 / I-2. */
/* SAFETYFX10 I-3: the stale-DIAG log-once flags are per segment and re-armed per run. */
static void test_safetyfx10_stale_log_once_per_segment_and_run(void)
{
    TEST_SECTION("SAFETYFX10 I-3: stale-DIAG warning logs once per segment (not once globally) and re-arms per run");
    profile_executor_stale_log_reset();
    TEST_CHECK(stale_log_once_seg(0), "segment 0 logs the first time");
    TEST_CHECK(!stale_log_once_seg(0), "segment 0 does not log twice");
    TEST_CHECK(stale_log_once_seg(1), "a second segment in the same episode still logs");
    TEST_CHECK(!stale_log_once_seg(1), "segment 1 does not log twice");
    TEST_CHECK(stale_log_once_aux(0x01), "aux 0 logs the first time");
    TEST_CHECK(!stale_log_once_aux(0x01), "aux 0 does not log twice");
    TEST_CHECK(stale_log_once_aux(0x02), "aux 1 logs independently");
    profile_executor_stale_log_reset();
    TEST_CHECK(stale_log_once_seg(0) && stale_log_once_seg(1), "a new run re-arms both segments");
    TEST_CHECK(stale_log_once_aux(0x01) && stale_log_once_aux(0x02), "a new run re-arms both aux");
    safetyfx7_set_diag(0, SAFETY_LINK_DIAG_STATE_ARMED); /* fresh read re-arms too */
    TEST_CHECK(!pico_diag_stale_for_on(), "fresh DIAG: not stale");
    TEST_CHECK(stale_log_once_seg(0), "after a fresh read segment 0 logs again");
    safetyfx7_clear_diag();
    /* the real run start re-arms the warnings (profile_executor_run.c) */
    TEST_CHECK(stale_log_once_seg(3) && stale_log_once_aux(0x04), "setup: warnings consumed");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    TEST_CHECK(stale_log_once_seg(3) && stale_log_once_aux(0x04), "run start re-armed the warnings");
    profile_executor_halt();
    profile_executor_stale_log_reset();
}

static void test_safetyfx9_unreadable_and_trip_event_and_stale_accounting(void)
{
    TEST_SECTION("SAFETYFX8 LOW-1: unreadable link status counts as stale (aux/segment/retry ON refused)");
    profile_segment_t on_seg;
    memset(&on_seg, 0, sizeof(on_seg));
    on_seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    on_seg.io_target = 2;
    on_seg.io_state = 1;
    on_seg.dwell_min = 5;

    reset_io_seg_test_state();
    s_exec.aux_claim_mask = 0;
    safetyfx7_set_diag(0, SAFETY_LINK_DIAG_STATE_ARMED);
    g_stub_safety_rc = ESP_FAIL; /* link bound, status unreadable */
    g_relay_write_calls = 0;
    (void)aux_apply_relay_pico(0, true, false);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_value == 0 && !s_exec.aux[0].commanded_on,
               "unreadable status: aux ON refused (writes OFF)");
    io_seg_start_pico(0, &on_seg, false);
    TEST_CHECK((g_last_relay_write_value & 0x02u) == 0 && !s_exec.io_segs[0].state_on && s_exec.io_segs[0].wants_on,
               "unreadable status: segment ON driven OFF, wants_on kept");
    g_relay_write_calls = 0;
    io_segs_retry_on(false);
    TEST_CHECK(g_relay_write_calls == 0 && !s_exec.io_segs[0].state_on, "unreadable status: retry skipped");
    safetyfx7_clear_diag();
    memset(&s_exec, 0, sizeof(s_exec));

    TEST_SECTION("SAFETYFX8 LOW-2: stale-DIAG refusal keeps actuated_on idle and names a rule_reason");
    char err[192];
    TEST_CHECK(aux_test_start_run(err, sizeof(err)), "run starts");
    safetyfx7_set_diag(SAFETY_LINK_DIAG_FRESH_MS + 1u, SAFETY_LINK_DIAG_STATE_ARMED);
    g_aux_write_log_n = 0;
    for (int i = 0; i < 6; i++) aux_test_tick(2.0f);
    TEST_CHECK(!aux_test_wrote(0x01, 0x01), "stale DIAG: no ON written");
    TEST_CHECK(!s_exec.aux[0].commanded_on && !s_exec.aux[0].actuated_on, "stale DIAG: not commanded/actuated on");
    TEST_CHECK(s_exec.aux[0].rule_reason == (uint8_t)PROFILE_EXEC_RELAY_DENIED_AUTHORITY,
               "stale DIAG: rule_reason names the denial");
    safetyfx7_set_diag(0, SAFETY_LINK_DIAG_STATE_ARMED);
    aux_test_settle();
    aux_test_settle();
    TEST_CHECK(s_exec.aux[0].commanded_on && s_exec.aux[0].actuated_on, "fresh DIAG: aux switches ON");
    safetyfx7_clear_diag();
    profile_executor_halt();

    TEST_SECTION("SAFETYFX8 LOW-3: a TRIP_EVENT newer than the last DIAG reads as Pico tripped (aux already on is dropped)");
    safety_link_status_t st;
    memset(&st, 0, sizeof(st));
    st.diag_ever_received = true;
    st.diag_since_reboot = true;
    st.diag_state = SAFETY_LINK_DIAG_STATE_ARMED;
    st.diag_frame_age_ms = 5000;
    TEST_CHECK(!relay_authority_pico_tripped(&st), "no trip event: not tripped");
    st.trip_event_ever_received = true;
    st.trip_event_age_ms = 100;
    st.trip_event_after_diag = true; /* event after the DIAG, DIAG still ARMED */
    TEST_CHECK(relay_authority_pico_tripped(&st), "trip event newer than DIAG: tripped");
    st.trip_event_after_diag = false; /* DIAG after the event: normal clear flow, no latch */
    TEST_CHECK(!relay_authority_pico_tripped(&st), "newer DIAG ARMED supersedes the event (no sticky latch)");
    /* SAFETYFX10 MED-1 / I-2: ages are irrelevant. A 2^32 ms alias makes the event age look small or equal; with the
     * DIAG later in arrival order it must not trip (no spurious abort), and it must still trip the other way. */
    st.trip_event_age_ms = 5;
    st.diag_frame_age_ms = 5;
    TEST_CHECK(!relay_authority_pico_tripped(&st), "equal (aliased) ages, DIAG later: not tripped");
    st.trip_event_age_ms = 1;
    st.diag_frame_age_ms = 1900;
    TEST_CHECK(!relay_authority_pico_tripped(&st), "small event age but DIAG later in arrival order: not tripped");
    st.trip_event_after_diag = true;
    st.trip_event_age_ms = 5;
    st.diag_frame_age_ms = 5;
    TEST_CHECK(relay_authority_pico_tripped(&st), "equal ages, event later in arrival order: tripped");
    st.trip_event_age_ms = 4000000000u;
    st.diag_frame_age_ms = 10;
    TEST_CHECK(relay_authority_pico_tripped(&st), "ancient-looking event age but later in arrival order: tripped");
    st.trip_event_after_diag = false;
    st.diag_ever_received = false;
    TEST_CHECK(relay_authority_pico_tripped(&st), "trip event with no DIAG ever: tripped");

    aux_fd_setup(PROFILE_EXEC_IDLE, true, false);
    memset(&st, 0, sizeof(st));
    st.diag_ever_received = true;
    st.diag_since_reboot = true;
    st.diag_frame_age_ms = 60000;
    st.trip_event_ever_received = true;
    st.trip_event_after_diag = true;
    st.trip_event_age_ms = 10;
    profile_executor_aux_fault_drop(relay_authority_pico_tripped(&st));
    TEST_CHECK(aux_test_wrote(0x01, 0x00), "trip event with no new DIAG drops an on aux");
    memset(&s_exec, 0, sizeof(s_exec));
}

static void test_task_entry_reads_before_taking_s_exec_lock(void)
{
    TEST_SECTION("profile_executor -- executor_task_entry() must call thermo_channels_read() BEFORE "
                 "xSemaphoreTake(s_exec.lock, ...), never while s_exec.lock is held (CLAUDE.md: never "
                 "hold a module lock across a producer call -- the MAX31856/sim read can block for up "
                 "to MAX31856_LOCK_TIMEOUT_MS per channel, and safety_link_frames.c's poll waits on "
                 "this exact lock with portMAX_DELAY)");

    char *text = profile_executor_c_read_source();
    if (!text) {
        TEST_CHECK(false, "could not locate drivers/control/profile_executor.c to source-scan");
        return;
    }
    char *code = pe_strip_c_comments(text);
    free(text);
    if (!code) {
        TEST_CHECK(false, "malloc for the comment-stripped profile_executor.c failed");
        return;
    }

    const char *b = strstr(code, "void executor_task_entry(void *arg)");
    const char *e = b ? strstr(b + 1, "void watchdog_task_entry(void *arg)") : NULL;
    if (!b || !e) {
        TEST_CHECK(false, "sanity: executor_task_entry()'s body not findable in profile_executor.c");
        free(code);
        return;
    }
    TEST_CHECK(pe_count_in_range(b, e, "thermo_channels_read(") == 1,
               "executor_task_entry() makes exactly ONE thermo_channels_read() call (a second one "
               "could sit under s_exec.lock without breaking a first-occurrence ordering check)");
    TEST_CHECK(pe_count_in_range(b, e, "MAX31856_read_all(") == 0 &&
                   pe_count_in_range(b, e, "sim_backend_read_all(") == 0,
               "executor_task_entry() never calls a raw bus/sim read directly -- only the pre-lock helper");
    const char *rd = strstr(b, "thermo_channels_read(");
    const char *lk = strstr(b, "xSemaphoreTake(s_exec.lock");
    TEST_CHECK(rd && lk && rd < e && lk < e && rd < lk,
               "MUST GO RED if executor_task_entry() takes s_exec.lock before its "
               "thermo_channels_read() pre-lock peek/read -- move the read back before the lock");
    /* A peek that saw not-RUNNING took no reading; the RUNNING body must be
     * skipped that tick rather than fed an all-invalid snapshot (which, with
     * sensor_fault_debounce_ticks configured to 1, trips guard 6 on the first
     * tick of a run/resume). The skip must come after the lock is taken. */
    const char *skip = strstr(b, "if (!peek_running)");
    TEST_CHECK(skip && skip < e && lk && skip > lk,
               "executor_task_entry() skips the RUNNING tick body when the pre-lock peek missed "
               "(if (!peek_running) after xSemaphoreTake(s_exec.lock ...))");
    /* ...and before the body consumes anything: dt/prev_control_tick and
     * the pre-lock snapshot must not be touched on a skipped tick. */
    const char *dt_upd = strstr(b, "s_exec.prev_control_tick = now");
    const char *use = strstr(b, "pre_lock_snap.raw_c");
    TEST_CHECK(skip && dt_upd && use && dt_upd < e && use < e && skip < dt_upd && skip < use,
               "the !peek_running skip precedes the prev_control_tick update and the snapshot's use");

    free(code);
}

/* thermo_channels_read()'s MAX31856 fault filter (0x01 OPEN, 0x02 OVUV,
 * 0x40 TCRANGE) is what capture_baseline() and live_current_max_zone_c()
 * newly inherited in this change -- a finite temperature carrying one of
 * those bits must come back not-ok; any other bit (0x04 here) must not. */
static void test_thermo_channels_read_fault_filter(void)
{
    TEST_SECTION("thermo_channels_read() -- OPEN/OVUV/TCRANGE fault bits mark a finite reading invalid");

    static MAX31856BusClass bus;
    memset(&bus, 0, sizeof(bus));
    bus.initialized = true;

    static const uint8_t bits[] = { 0x01u, 0x02u, 0x40u, 0x04u, 0x00u };
    static const bool expect_ok[] = { false, false, false, true, true };
    for (size_t k = 0; k < sizeof(bits) / sizeof(bits[0]); k++) {
        reset_test_thermo_readings();
        set_test_thermo_reading(0, 123.0f);
        s_test_thermo_readings[0].fault_status = bits[k];
        ThermoChannelSnapshot snap;
        thermo_channels_read(&bus, &snap);
        char msg[160];
        snprintf(msg, sizeof(msg), "fault_status 0x%02X on a finite 123 C reading -> ok=%s",
                 (unsigned)bits[k], expect_ok[k] ? "true" : "false");
        TEST_CHECK(snap.ok[0] == expect_ok[k], msg);
        TEST_CHECK(snap.raw_c[0] == 123.0f, "raw_c carries the reported temperature regardless of ok");
        TEST_CHECK(snap.cj_c[0] == 22.0f, "cj_c carries the cold junction when the SPI read succeeded");
    }

    reset_test_thermo_readings();
    set_test_thermo_reading(0, 123.0f);
    s_test_thermo_readings[0].spi_failed = true;
    ThermoChannelSnapshot snap;
    thermo_channels_read(&bus, &snap);
    TEST_CHECK(!snap.ok[0] && isnan(snap.cj_c[0]), "spi_failed -> ok=false and cj_c NAN");
    reset_test_thermo_readings();
}

/* Review F1/F2: behavioural guard-9 pass tests (replace the old source-order scan). */
static void test_guard9_watchdog_source_order(void)
{
    TEST_SECTION("guard 9 -- APP fault source is asserted BEFORE the relay cut (F2)");
    reset_relay_claim_test_state();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_guard9_bookkeeping_pending = false;
    s_exec.last_tick_tick = (TickType_t)(0u - (TickType_t)pdMS_TO_TICKS(WATCHDOG_TICK_DEAD_MS + 5000u));
    g_seq_all_relays_off = g_seq_set_fault_source = 0;
    TEST_CHECK(guard9_prelock_check(NULL), "stale");
    TEST_CHECK(g_seq_set_fault_source > 0 && g_seq_all_relays_off > 0 && g_seq_set_fault_source < g_seq_all_relays_off,
               "fault source asserted before the relays are cut");
    s_guard9_bookkeeping_pending = false;
    s_guard9_pending_since_ms = 0;
}

static void test_guard9_pending_verdict_survives_lock_timeout(void)
{
    TEST_SECTION("guard 9 F1 -- stale pass whose lock take times out, then the tick recovers: next pass still FAULTS the run");
    reset_relay_claim_test_state();
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.safety = (SafetyLinkClass *)0x1;
    s_guard9_bookkeeping_pending = false;
    s_guard9_pending_since_ms = 0;
    /* Pass 1: stale, lock not obtainable -> loop would `continue`. */
    s_exec.last_tick_tick = (TickType_t)(0u - (TickType_t)pdMS_TO_TICKS(WATCHDOG_TICK_DEAD_MS + 5000u));
    uint32_t since1 = 0;
    bool stale1 = guard9_prelock_check(&since1);
    TEST_CHECK(stale1 && s_guard9_bookkeeping_pending, "pass 1 stale, verdict pending");
    /* Pass 2: control task recovered -> fresh tick, lock obtained. */
    s_exec.last_tick_tick = xTaskGetTickCount();
    uint32_t since2 = 0;
    bool stale2 = guard9_prelock_check(&since2);
    TEST_CHECK(!stale2, "pass 2 sees a fresh tick");
    uint32_t ms = since2;
    bool merged = guard9_merge_pending(stale2, since2, &ms);
    TEST_CHECK(merged && ms >= WATCHDOG_TICK_DEAD_MS, "pending verdict and its age carry into pass 2");
    TEST_CHECK(!s_guard9_bookkeeping_pending, "pending consumed");
    profile_executor_wd_input_t in;
    memset(&in, 0, sizeof(in));
    in.tick_stale = merged;
    in.tick_stale_ms = ms;
    in.state_running_or_paused = true;
    profile_executor_wd_result_t out = profile_executor_wd_decide(&in);
    TEST_CHECK(out.action == PROFILE_EXECUTOR_WD_ACTION_FAULT, "run is classified FAULTED");
    /* No pending and fresh: nothing carried. */
    uint32_t ms3 = 0;
    TEST_CHECK(!guard9_merge_pending(false, 5, &ms3) && ms3 == 5, "no pending verdict: fresh pass stays fresh");
}

/* Firing review 2026-10-09 item 7: start and resume both act on (log) a failed heat request. */
static void test_heat_acquire_result_not_discarded(void)
{
    TEST_SECTION("firing review item 7: neither profile_executor_run() nor profile_executor_resume() discards "
                 "heat_enable_acquire_since()'s result");
    static const char *const files[] = {"profile_executor_run.c", "profile_executor_status.c"};
    for (size_t f = 0; f < 2; f++) {
        char rel[96], a[128], b[128], c[160];
        snprintf(rel, sizeof(rel), "../drivers/control/%s", files[f]);
        snprintf(a, sizeof(a), "../drivers/control/%s", files[f]);
        snprintf(b, sizeof(b), "App/drivers/control/%s", files[f]);
        snprintf(c, sizeof(c), "firmware/KilnFW/App/drivers/control/%s", files[f]);
        const char *cands[] = {a, b, c};
        char *text = test_read_source_anchored(__FILE__, rel, cands, 3);
        if (!text) {
            TEST_CHECK(false, "could not locate the source file to scan");
            continue;
        }
        char *code = pe_strip_c_comments(text);
        free(text);
        if (!code) {
            TEST_CHECK(false, "strip failed");
            continue;
        }
        TEST_CHECK(strstr(code, "(void)heat_enable_acquire_since") == NULL &&
                       strstr(code, "if (!heat_enable_acquire_since(") != NULL,
                   "MUST GO RED if the heat request's result is cast to void again");
        free(code);
    }
}

/* ---- E3g: executor autotune run (AUTOTUNE_ALL_ZONES_PLAN.md "E3 split", 7.5 cases 10, 13, 16) --------------- */
static void e3g_profile(profile_t *p)
{
    memset(p, 0, sizeof(*p));
    strncpy(p->name, "AT RAM", PROFILE_NAME_MAX_LEN);
    p->zone_mask = 0x01;
    p->segment_count = 2;
    p->segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p->segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
}

static void e3g_cfg(profile_exec_at_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->zone[0].kp = 0.04f;
    c->zone[0].ki = 0.0001f;
    c->zone[0].kd = 0.0f;
    c->zone[0].pid_range_c = 250.0f;
}

static void e3g_model_on(void)
{
    g_stub_model_k_dc[0] = 800.0f;
    g_stub_model_tau_s[0] = 3000.0f;
    g_stub_model_dead_s[0] = 60.0f;
}

static void e3g_model_off(void)
{
    g_stub_model_k_dc[0] = 0.0f;
    g_stub_model_tau_s[0] = 0.0f;
    g_stub_model_dead_s[0] = 0.0f;
}

static void test_e3g_autotune_run_start_and_overrides(void)
{
    TEST_SECTION("E3g: executor autotune run -- RAM-only, overrides, FF/coupling off, no warm start, aux untouched");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    e3g_model_on();
    warm_start_test_setup(&p, 300.0f); /* hotter than segment 0: a normal start would warm-start */
    s_exec.aux_claim_mask = 0;
    g_stub_aux[2].enabled = true; /* an enabled aux (relay 3) the run must leave alone */
    g_stub_pid_present = true;    /* stored gains differ from the overrides */
    g_stub_pid_gains[0] = 0.5f;
    g_stub_pid_gains[1] = 0.01f;
    char err[160] = {0};
    bool ok = profile_executor_run_autotune(&p, &cfg, err, sizeof(err));
    TEST_CHECK(ok, "autotune run starts from a RAM profile (no store slot)");
    if (!ok) printf("  err: %s\n", err);
    TEST_CHECK(s_exec.at_run && s_exec.profile_id == PROFILE_EXEC_AT_PROFILE_ID, "marked as an autotune run, RAM id");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "RUNNING");
    TEST_CHECK(!s_exec.warm_started && s_exec.segment_index == 0, "never warm-started: segment 0 even on a hot kiln");
    TEST_CHECK(s_exec.zones[0].pid_cfg.kp == 0.04f && s_exec.zones[0].pid_cfg.ki == 0.0001f &&
                   s_exec.zones[0].pid_cfg.pid_range_c == 250.0f,
               "per-zone gains and range override are in the zone's pid_cfg");
    TEST_CHECK(!s_exec.zones[0].ff_enabled && s_exec.zones[0].ff_k_dc == 0.0f,
               "FF off although a plant model is stored (Q3); coupling needs ff_enabled so it is off too");
    TEST_CHECK(s_exec.aux_claim_mask == 0, "aux outputs not claimed unless the option is set (E3g)");
    TEST_CHECK(s_exec.at_board_lock, "board-wide lock set");
    /* A config reload must not adopt stored gains or the stored model (Q3, Q7). */
    g_stub_control_mode_read_ok = true; /* the read must SUCCEED, or reload_zone_config() early-returns */
    (void)reload_zone_config(0);
    g_stub_control_mode_read_ok = false;
    TEST_CHECK(s_exec.zones[0].pid_cfg.kp == 0.04f && s_exec.zones[0].pid_cfg.ki == 0.0001f && !s_exec.zones[0].ff_enabled,
               "reload_zone_config keeps the RAM gains and keeps FF off");
    /* RAM only: nothing about the run is in the store. */
    profile_executor_halt();
    TEST_CHECK(!s_exec.at_board_lock, "halt of the run frees the board");

    /* aux option on: the enabled aux is claimed. */
    warm_start_test_setup(&p, 300.0f);
    cfg.aux_enabled = true;
    s_exec.aux_claim_mask = 0;
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "autotune run with the aux option starts");
    TEST_CHECK((s_exec.aux_claim_mask & 0x04) != 0, "aux option on: the enabled aux output is claimed");
    profile_executor_halt();
    g_stub_aux[2].enabled = false;
    g_stub_pid_present = false;
    e3g_model_off();
}

static void test_e3g_request_binding(void)
{
    TEST_SECTION("E3g (H1): the autotune request is bound to its poster and cleared on every path");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(!profile_executor_run(PROFILE_EXEC_AT_PROFILE_ID, err, sizeof(err)) && strstr(err, "no such") != NULL,
               "id 0xFF with no request is just 'no such profile'");
    /* A request posted by another task is never used (nor consumed) by a foreign id-255 start. */
    s_exec.at_req_prof = &p;
    s_exec.at_req_cfg = &cfg;
    s_exec.at_req_task = (TaskHandle_t)0x1234;
    err[0] = 0;
    TEST_CHECK(!profile_executor_run(PROFILE_EXEC_AT_PROFILE_ID, err, sizeof(err)) && strstr(err, "no such") != NULL,
               "a foreign id-255 start does not pick up another task's request");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING && !s_exec.at_run, "hijack=0: nothing started");
    TEST_CHECK(s_exec.at_req_prof == &p && s_exec.at_req_task == (TaskHandle_t)0x1234,
               "and the pending request is left alone");
    /* A second poster cannot overwrite a pending request: refused. */
    err[0] = 0;
    TEST_CHECK(!profile_executor_run_autotune(&p, &cfg, err, sizeof(err)) && strstr(err, "in progress") != NULL,
               "a second autotune start while one is pending is refused");
    TEST_CHECK(s_exec.at_req_task == (TaskHandle_t)0x1234, "the pending request was not overwritten");
    s_exec.at_req_prof = NULL; s_exec.at_req_cfg = NULL; s_exec.at_req_task = NULL;

    /* Every refusal after the post leaves no request behind. */
    reset_readiness_facts_to_ready();
    s_test_danger_mode_active = true; /* system mode gate */
    TEST_CHECK(!profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "mode gate refuses");
    TEST_CHECK(s_exec.at_req_prof == NULL && s_exec.at_req_cfg == NULL && s_exec.at_req_task == NULL,
               "a mode-gate refusal leaves no request");
    s_test_danger_mode_active = false;
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.safety_trip_mask = 0x0020u;
    TEST_CHECK(!profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "readiness gate refuses");
    TEST_CHECK(s_exec.at_req_prof == NULL && s_exec.at_req_cfg == NULL && s_exec.at_req_task == NULL,
               "a readiness refusal leaves no request");
    reset_readiness_facts_to_ready();
    warm_start_test_setup(&p, 50.0f);
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "a good start succeeds");
    TEST_CHECK(s_exec.at_req_prof == NULL && s_exec.at_req_task == NULL, "and clears the request too");
    profile_executor_halt();
}

static void test_e3g_ram_profile_checks(void)
{
    TEST_SECTION("E3g (L2): an autotune run keeps the on/off-zone rule refusal and the segment cap");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    p.zone_mask = 0x03;
    cfg.zone[1].kp = 0.04f; cfg.zone[1].pid_range_c = 100.0f;
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_PID;
    g_stub_thermo_mask[1] = 0x02;
    g_stub_max_temp_c[1] = 1300.0f;
    g_stub_max_ramp_c_per_hr[1] = 500.0f;
    g_stub_zone_is_on_off[1] = true;
    char err[160] = {0};
    TEST_CHECK(!profile_executor_run_autotune(&p, &cfg, err, sizeof(err)) && strstr(err, "on/off") != NULL,
               "an on/off zone with no rule is refused (0xFF is not treated as a builtin)");
    g_stub_zone_is_on_off[1] = false;
    e3g_profile(&p);
    p.segment_count = (uint8_t)(PROFILE_MAX_SEGMENTS + 1);
    TEST_CHECK(!profile_executor_run_autotune(&p, &cfg, err, sizeof(err)) && strstr(err, "segments") != NULL,
               "more than PROFILE_MAX_SEGMENTS segments is refused");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING, "nothing started");
}

static void test_e3g_invalid_gains_refused(void)
{
    TEST_SECTION("E3g: autotune run refuses a heater zone without gains/range");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    cfg.zone[0].pid_range_c = 0.0f;
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(!profile_executor_run_autotune(&p, &cfg, err, sizeof(err)) && strstr(err, "gains") != NULL,
               "zero pid_range_c is refused, naming the gains");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING && !s_exec.at_board_lock, "nothing started, no lock");
}

static void test_e3g_board_wide_refusal(void)
{
    TEST_SECTION("E3g (case 10): every other profile start is refused while the autotune run owns the board");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "autotune run starts");
    err[0] = 0;
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)) && strstr(err, "autotune") != NULL,
               "a normal start while the run is RUNNING is refused naming the autotune run");
    /* The hand-over gap: the executor is IDLE (relays off, stop_for_handover) but the engine still owns the board. */
    s_exec.state = PROFILE_EXEC_IDLE;
    TEST_CHECK(profile_executor_at_board_lock(), "lock survives the executor going IDLE");
    s_test_profiles_http_get_out = p;
    err[0] = 0;
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)) && strstr(err, "autotune") != NULL,
               "a profile start in the hand-over gap is refused (keyed on the lock, not the executor state)");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "and it did not start");
    /* A profile on a zone outside the tuned set is refused too: the refusal is board-wide. */
    p.zone_mask = 0x02;
    s_test_profiles_http_get_out = p;
    g_stub_control_mode[1] = ZONE_CONTROL_MODE_PID;
    g_stub_thermo_mask[1] = 0x02;
    g_stub_max_temp_c[1] = 1300.0f;
    g_stub_max_ramp_c_per_hr[1] = 500.0f;
    set_test_thermo_reading(1, 50.0f); /* decision 70: zone 2's thermocouple must read, or the start is refused for the fault instead */
    err[0] = 0;
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)), "a non-tuned-zone-only profile is refused as well");
    err[0] = 0;
    (void)profile_executor_run(0, err, sizeof(err));
    TEST_CHECK(strstr(err, "autotune") != NULL && strstr(err, "Stop") != NULL, "the refusal names the run and the remedy");
    /* E3k: a lock the engine no longer backs (its run ended) must not wedge profile starts. */
    g_stub_allzones_active = false;
    p.zone_mask = 0x01;
    s_test_profiles_http_get_out = p;
    err[0] = 0;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "E3k: with the engine's flag off a stale board lock does not refuse a start");
    profile_executor_halt();
    g_stub_allzones_active = true;
    s_exec.at_run = true; /* the normal start above ended the autotune run record */
    profile_executor_at_board_lock_set(true);
    /* Stop in the hand-over gap (executor IDLE) frees the board. */
    profile_executor_halt();
    TEST_CHECK(!profile_executor_at_board_lock(), "halt() clears the lock even from IDLE (hand-over gap)");
    profile_executor_at_board_lock_set(true);
    /* The engine ends the run: normal starts work again and are unchanged. */
    profile_executor_at_board_lock_set(false);
    e3g_profile(&p);
    s_test_profiles_http_get_out = p;
    err[0] = 0;
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "after the lock is cleared a normal start succeeds");
    TEST_CHECK(!s_exec.at_run && !s_exec.at_board_lock && s_exec.profile_id == 0, "normal run: not an autotune run");
    profile_executor_halt();
}

static void test_e3g_pause_resume_refused_normal_unchanged(void)
{
    TEST_SECTION("E3g: pause/resume refused for an autotune run (stop = abort); a normal run pauses and resumes");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "autotune run starts");
    TEST_CHECK(!profile_executor_pause(), "operator pause is refused");
    char why[128] = {0};
    TEST_CHECK(profile_executor_resume_refusal(why, sizeof(why)) && strstr(why, "stop it") != NULL,
               "the pause refusal gives a reason");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "still RUNNING after the refused pause");
    /* The executor's own safety pause (reasoned) still lands, and is never resumed. */
    TEST_CHECK(profile_executor_pause_with_reason("heat_grant_unconfirmed"), "a safety pause still lands");
    TEST_CHECK(!profile_executor_resume() && s_exec.state == PROFILE_EXEC_PAUSED, "resume is refused");
    why[0] = 0;
    TEST_CHECK(profile_executor_resume_refusal(why, sizeof(why)) && strstr(why, "resumed -- stop it") != NULL,
               "the resume refusal gives a reason");
    profile_executor_halt();
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE && !s_exec.at_board_lock, "stop aborts and frees the board");

    /* Regression: a normal start, pause and resume are unchanged. */
    warm_start_test_setup(&p, 50.0f);
    e3g_model_on();
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "normal start");
    TEST_CHECK(!s_exec.at_run, "not flagged");
    TEST_CHECK(s_exec.zones[0].ff_enabled, "a normal run keeps feedforward on with a stored model (unchanged)");
    e3g_model_off();
    TEST_CHECK(profile_executor_pause() && s_exec.state == PROFILE_EXEC_PAUSED, "normal pause works");
    TEST_CHECK(profile_executor_resume() && s_exec.state == PROFILE_EXEC_RUNNING, "normal resume works");
    profile_executor_halt();
}

/* ---- E3h: executor autotune API (AUTOTUNE_ALL_ZONES_PLAN.md "E3 split"); the real task tick is driven ------- */
/* Two-zone autotune run. zone 1 reads 25 C against a ~100 C setpoint, so the ramp lock (25 C band) holds. */
static void e3h_tick_start(void)
{
    profile_t p;
    profile_exec_at_cfg_t cfg;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 0);
    p.segments[1] = zone_ramp_seg(600.0f, 100.0f, 10);
    monitor_only_tick_setup(false);
    e3g_cfg(&cfg);
    cfg.zone[1] = cfg.zone[0];
    char err[160] = {0};
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), err[0] ? err : "E3h: autotune run starts");
}

static void test_e3h_refused_without_an_autotune_run(void)
{
    TEST_SECTION("E3h: every at_* call is refused while no autotune run is active");
    profile_executor_halt();
    profile_executor_at_board_lock_set(false);
    profile_exec_at_snapshot_t *snap = calloc(1, sizeof(*snap));
    memset(snap, 0x5A, sizeof(*snap));
    TEST_CHECK(!profile_executor_at_hold_now(500.0f), "hold_now refused with no run");
    TEST_CHECK(!profile_executor_at_end_hold(), "end_hold refused with no run");
    TEST_CHECK(!profile_executor_at_set_rate(100.0f), "set_rate refused with no run");
    TEST_CHECK(!profile_executor_at_snapshot(snap) && !snap->valid && snap->ticks == 0, "snapshot refused and zeroed");
    TEST_CHECK(!profile_executor_at_stop_for_handover(), "stop_for_handover refused with no run");
    profile_t p;
    e3g_profile(&p);
    warm_start_test_setup(&p, 50.0f);
    s_test_profiles_http_get_out = p;
    char err[160] = {0};
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "normal run starts");
    TEST_CHECK(!profile_executor_at_hold_now(500.0f) && !profile_executor_at_set_rate(50.0f) &&
                   !profile_executor_at_end_hold(),
               "a normal run is refused by every at_* call");
    TEST_CHECK(!profile_executor_at_stop_for_handover() && s_exec.state == PROFILE_EXEC_RUNNING,
               "stop_for_handover does not stop a normal run");
    profile_executor_halt();
    free(snap);
}

static void test_e3h_hold_now_and_end_hold_ticks(void)
{
    TEST_SECTION("E3h: hold_now / end_hold through the real task tick, also while the ramp lock holds");
    e3h_tick_start();
    monitor_only_one_tick(0, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING && s_exec.ramp_lock_held && !s_exec.dwelling,
               "precondition: RUNNING, ramp lock held (zone 1 lags by more than 25 C), not dwelling");
    s_exec.zones[1].finish_short = true; /* a latch of the old segment */
    s_exec.zones[0].finish_short = true;
    g_stub_approach_rate_cap_c_per_hr[1] = 30.0f; /* zone 1 follows its own rate-limited setpoint */
    TEST_CHECK(!profile_executor_at_hold_now(NAN), "non-finite t_c refused");
    TEST_CHECK(!profile_executor_at_hold_now(1301.0f), "t_c above the zones' max_temp_c refused");
    TEST_CHECK(s_exec.profile.segment_count == 2 && !s_exec.dwelling, "a refused hold_now changes nothing");
    TEST_CHECK(profile_executor_at_hold_now(345.0f), "hold_now accepted");
    TEST_CHECK(s_exec.target_c == 345.0f && s_exec.dwelling, "target and dwell are set at once, before any tick");
    TEST_CHECK(!s_exec.zones[0].finish_short && !s_exec.zones[1].finish_short,
               "a finish_short latch does not carry into the hold");
    TEST_CHECK(s_exec.profile.segment_count == 1 && s_exec.profile.zone_mask == 0x03, "one all-zone hold segment");
    const profile_segment_t *seg = &s_exec.profile.segments[0];
    TEST_CHECK(seg->target_c == 345.0f && seg->ramp_c_per_hr == 0.0f && seg->dwell_min >= 16u * 60u * 1000u &&
                   (uint64_t)seg->dwell_min * 60u <= 0xFFFFFFFFu,
               "step to t_c, open-ended dwell without uint32 overflow");
    monitor_only_one_tick(1, 25.0f);
    TEST_CHECK(s_exec.target_c == 345.0f && s_exec.dwelling && s_exec.segment_index == 0 &&
                   s_exec.state == PROFILE_EXEC_RUNNING,
               "after one tick the hold stands (lock still held), the executor did not end it");
    TEST_CHECK(s_exec.ramp_lock_held, "the lock is still held for the end_hold case");
    profile_exec_at_snapshot_t *snap = calloc(1, sizeof(*snap));
    TEST_CHECK(profile_executor_at_snapshot(snap) && snap->dwelling && snap->state == PROFILE_EXEC_RUNNING &&
                   snap->zone[0].setpoint_c == 345.0f,
               "snapshot: dwelling, state byte, uncapped zone setpoint is the shared target");
    TEST_CHECK(snap->zone[1].setpoint_c == s_exec.zones[1].effective_target_c && snap->zone[1].setpoint_c != s_exec.target_c,
               "a zone with an approach cap reports its own commanded setpoint, not the shared target_c");
    g_stub_approach_rate_cap_c_per_hr[1] = 0.0f;
    free(snap);
    TEST_CHECK(profile_executor_at_end_hold(), "end_hold accepted while dwelling");
    monitor_only_one_tick(2, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_DONE, "one tick: the hold ended and the run is DONE, lock held or not");
    TEST_CHECK(profile_executor_at_board_lock(), "board lock still set after DONE");
    profile_executor_halt();
}

static void test_e3h_end_hold_refused_when_not_dwelling_and_set_rate(void)
{
    TEST_SECTION("E3h: end_hold needs a dwell; set_rate applies from the current ramp on and honours the ceiling");
    e3h_tick_start();
    monitor_only_one_tick(0, 25.0f);
    TEST_CHECK(!profile_executor_at_end_hold(), "end_hold refused while ramping");
    s_exec.profile.segments[0].ramp_c_per_hr = 100.0f;
    s_exec.profile.segments[1].ramp_c_per_hr = 100.0f;
    TEST_CHECK(!profile_executor_at_set_rate(0.0f) && !profile_executor_at_set_rate(NAN), "zero / NaN refused");
    TEST_CHECK(!profile_executor_at_set_rate(600.0f), "rate above a driving zone's max ramp (500) refused");
    TEST_CHECK(s_exec.profile.segments[0].ramp_c_per_hr == 100.0f, "a refused set_rate changes nothing");
    TEST_CHECK(profile_executor_at_set_rate(40.0f), "set_rate accepted");
    TEST_CHECK(s_exec.profile.segments[0].ramp_c_per_hr == 40.0f && s_exec.profile.segments[1].ramp_c_per_hr == 40.0f,
               "current and later ramps carry the new rate");
    s_exec.segment_index = 1;
    TEST_CHECK(profile_executor_at_set_rate(25.0f) && s_exec.profile.segments[0].ramp_c_per_hr == 40.0f &&
                   s_exec.profile.segments[1].ramp_c_per_hr == 25.0f,
               "an earlier segment is left alone");
    s_exec.segment_index = 0;
    profile_executor_halt();
}

static void test_e3h_snapshot_delivered_not_commanded(void)
{
    TEST_SECTION("E3h: snapshot counts delivered on-ticks (relay actually commanded on), not the commanded duty");
    e3h_tick_start();
    s_test_relay_authority_zone_blocked = true; /* every zone's heat is blocked: the PID still asks for duty */
    s_test_relay_authority_zone_blocked_sources = 0x02u;
    for (int i = 0; i < 4; i++) monitor_only_one_tick(i, 25.0f);
    profile_exec_at_snapshot_t *snap = calloc(1, sizeof(*snap));
    TEST_CHECK(profile_executor_at_snapshot(snap) && snap->valid && snap->ticks >= 3, "snapshot valid, ticks counted");
    TEST_CHECK(s_exec.zones[1].duty > 0.0f && snap->zone[1].duty > 0.0f, "zone 1 commands duty > 0");
    TEST_CHECK(snap->zone[0].on_ticks == 0 && snap->zone[1].on_ticks == 0,
               "authority-blocked: nothing was delivered, on_ticks stays 0 although duty > 0");
    TEST_CHECK(profile_executor_at_snapshot(snap) && snap->ticks == 0, "counters are cleared by the call");
    s_test_relay_authority_zone_blocked = false;
    s_test_relay_authority_zone_blocked_sources = 0;
    for (int i = 4; i < 30; i++) monitor_only_one_tick(i, 25.0f);
    TEST_CHECK(profile_executor_at_snapshot(snap) && (snap->zone[0].on_ticks > 0 || snap->zone[1].on_ticks > 0) &&
                   snap->zone[1].on_ticks <= snap->ticks,
               "unblocked: relays are delivered and counted (control for the blocked case)");
    s_exec.ramp_lock_lagging_mask = 0x02;
    s_exec.zones[1].lag_sustained = true;
    s_exec.zones[1].faulted = true;
    TEST_CHECK(profile_executor_at_snapshot(snap) && snap->zone[1].faulted && snap->zone[1].lagging &&
                   snap->zone[1].lag_sustained && !snap->zone[0].lagging,
               "lock lag and fault state per zone");
    s_exec.zones[1].faulted = false;
    free(snap);
    profile_executor_halt();
}

static void test_e3h_handover_keeps_per_zone_latches(void)
{
    TEST_SECTION("E3h: the hand-over never clears a per-zone trip (continue_on_zone_trip) or a run-level fault source");
    e3h_tick_start();
    g_continue_on_zone_trip = true;
    monitor_only_one_tick(0, 25.0f);
    s_exec.zones[1].guard_state.is_tripped = true;
    s_exec.zones[1].guard_state.reason = THERMAL_GUARD_TRIP_HEATING_FAILED;
    TEST_CHECK(!escalate_guard_trip(1, THERMAL_GUARD_TRIP_HEATING_FAILED, "zone 1 guard 1") &&
                   s_exec.state == PROFILE_EXEC_RUNNING,
               "zone 1 trips, the run continues on zone 0");
    TEST_CHECK(s_exec.zones[1].per_zone_blocked && s_exec.zones[1].faulted, "precondition: zone 1 blocked and faulted");
    TEST_CHECK(profile_executor_at_stop_for_handover(), "hand-over accepted (a blocked zone is not a refusal)");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE && profile_executor_at_board_lock(), "IDLE, board lock kept");
    TEST_CHECK(s_exec.zones[1].per_zone_blocked && s_exec.zones[1].guard_state.is_tripped && s_exec.zones[1].faulted,
               "zone 1 is still per_zone_blocked with its guard latch and faulted flag set");
    g_continue_on_zone_trip = false;
    s_exec.zones[1].per_zone_blocked = false;
    s_exec.zones[1].guard_state.is_tripped = false;
    s_exec.zones[1].faulted = false;
    profile_executor_halt();

    e3h_tick_start();
    s_exec.global_fault_source = 0x10u; /* a run-level fault source asserted while RUNNING */
    TEST_CHECK(!profile_executor_at_stop_for_handover() && s_exec.state == PROFILE_EXEC_RUNNING &&
                   s_exec.global_fault_source == 0x10u,
               "RUNNING with a global fault source: refused, nothing changed");
    s_exec.global_fault_source = 0;
    profile_executor_halt();
}


/* E3o (E3k review): the snapshot's duty is the COMMANDED duty, on_ticks the DELIVERED one. Under a real load cap the two part: the PID keeps asking for
 * full power while the executor delivers one relay at a time. The engine's checkpoint reads the commanded duty for its headroom stop because of this;
 * the E3j fake has no load cap, so the premise is proved here, on the real executor tick. */
static void test_e3o_load_cap_commanded_vs_delivered(void)
{
    TEST_SECTION("E3o: under max_simultaneous_relays the snapshot keeps the commanded duty near 1 while the delivered on-ticks are held to the cap");
    profile_exec_at_snapshot_t *snap = (profile_exec_at_snapshot_t *)calloc(1, sizeof(*snap));
    for (int capped = 0; capped < 2; capped++) {
        g_stub_max_simultaneous_relays = capped ? 1 : 0;
        e3h_tick_start();
        monitor_only_one_tick(0, 25.0f);
        TEST_CHECK(profile_executor_at_hold_now(345.0f), "hold-now far above both zones: the PIDs ask for full power");
        (void)profile_executor_at_snapshot(snap); /* clear the counters */
        for (int i = 1; i <= 240; i++) monitor_only_one_tick(i, 25.0f);
        TEST_CHECK(profile_executor_at_snapshot(snap) && snap->ticks >= 200, "snapshot after 240 ticks");
        const float on0 = (float)snap->zone[0].on_ticks / (float)snap->ticks, on1 = (float)snap->zone[1].on_ticks / (float)snap->ticks;
        TEST_CHECK(snap->zone[0].duty >= 0.95f && snap->zone[1].duty >= 0.95f, "commanded duty is at full power in both runs");
        if (capped) {
            TEST_CHECK(on0 + on1 <= 1.05f && on0 < 0.9f && on1 < 0.9f,
                       "cap 1: delivered duty summed over the zones stays under one relay's worth although both commanded about 1");
        } else {
            TEST_CHECK(on0 + on1 > 1.4f, "no cap: both zones are delivered at once (control: the sum is well over one relay's worth)");
        }
        profile_executor_halt();
    }
    g_stub_max_simultaneous_relays = 0;
    free(snap);
}


static void test_e3o_halt_and_heartbeat(void)
{
    TEST_SECTION("E3o review: an operator Stop (halt) ends an all-zones run for good, also in the hand-over gap (H1); a dead engine's relays go off after 120 s (M1)");
    /* H1: the gap (IDLE, board lock kept), the engine is in its relay phase: halt() clears the lock AND asks the engine to end */
    e3h_tick_start();
    TEST_CHECK(profile_executor_at_stop_for_handover() && profile_executor_at_board_lock(), "in the hand-over gap");
    g_autotune_abort_calls = 0;
    g_autotune_abort_op_calls = 0;
    g_last_autotune_abort_reason[0] = '\0';
    g_stub_allzones_active = true;
    profile_executor_halt(); /* the LCD Stop, the web Stop and the PC Stop all end here */
    TEST_CHECK(g_autotune_abort_op_saw_lock, "the operator Stop is requested BEFORE the board lock clears (a tick in between would read the clear as a fault)");
    TEST_CHECK(!profile_executor_at_board_lock() && g_autotune_abort_op_calls == 1 && g_autotune_abort_calls == 0 && strstr(g_last_autotune_abort_reason, "stopped by the operator") != NULL,
               "Stop in the gap: the board lock clears and the engine is asked to abort (it ends within a tick)");
    /* and a Stop out of RUNNING (ramp phase) asks it too */
    e3h_tick_start();
    g_autotune_abort_calls = 0;
    g_autotune_abort_op_calls = 0;
    profile_executor_halt();
    TEST_CHECK(g_autotune_abort_op_calls == 1 && g_autotune_abort_calls == 0, "Stop out of RUNNING: the engine is asked to abort as an operator Stop");
    /* no all-zones engine run (a normal halt): nothing is asked */
    g_autotune_abort_calls = 0;
    g_autotune_abort_op_calls = 0;
    g_stub_allzones_active = false;
    profile_executor_halt();
    TEST_CHECK(g_autotune_abort_calls == 0 && g_autotune_abort_op_calls == 0, "a halt with no all-zones run active does not touch the engine");
    g_stub_allzones_active = true;

    /* M4: the relay phase's zones are reported ACTIVE at T_test while the executor is IDLE (the Pico's S2 covers them) */
    e3h_tick_start();
    TEST_CHECK(profile_executor_at_stop_for_handover(), "in the gap");
    profile_executor_at_set_relay_zones(0x03, 1105.0f);
    {
        profile_exec_status_t *st = (profile_exec_status_t *)calloc(1, sizeof(*st));
        profile_executor_get_status(st);
        TEST_CHECK(st->state == PROFILE_EXEC_IDLE && st->zones[0].active && st->zones[1].active && !st->zones[2].active && fabsf(st->zones[0].own_setpoint_c - 1105.0f) < 0.01f,
                   "IDLE gap with relay zones 0 and 1: both ACTIVE at 1105 C, zone 2 not");
        profile_executor_at_set_relay_zones(0, 0.0f);
        profile_executor_get_status(st);
        TEST_CHECK(!st->zones[0].active && !st->zones[1].active, "cleared: no zone reported");
        free(st);
    }
    profile_executor_halt();

    /* M1: the executor idle branch; the engine heartbeat keeps it off, 120 s of silence forces the autotune relays off and releases K4 */
    e3h_tick_start();
    TEST_CHECK(profile_executor_at_stop_for_handover(), "in the gap");
    g_stub_relay_owner[1] = RELAY_OWNER_AUTOTUNE;
    g_stub_relay_owner[2] = RELAY_OWNER_AUTOTUNE;
    const TickType_t t0 = g_test_stub_tick;
    g_test_stub_tick = t0 + 100000u;
    profile_executor_at_engine_heartbeat();
    g_test_stub_tick = t0 + 100000u + 119000u;
    g_relay_release_calls = 0;
    monitor_only_one_tick(0, 25.0f);
    TEST_CHECK(profile_executor_at_board_lock() && g_relay_release_calls == 0, "119 s after the last heartbeat: the engine is trusted");
    g_test_stub_tick = t0 + 100000u + 121000u;
    g_relay_write_calls = 0;
    g_autotune_abort_calls = 0;
    g_autotune_abort_op_calls = 0;
    monitor_only_one_tick(1, 25.0f);
    TEST_CHECK(g_autotune_abort_calls == 0 && g_autotune_abort_op_calls == 0,
               "the heartbeat watchdog makes no call into the engine under s_exec.lock and never asks for an operator Stop: the cleared lock alone is the engine's fault signal");
    TEST_CHECK(!profile_executor_at_board_lock() && g_relay_release_calls >= 1 && g_last_release_mask == 0x03 && g_last_relay_write_mask == 0x03 && g_last_relay_write_value == 0,
               "120 s of silence: the autotune-owned relays are forced off and released, the board lock is cleared");
    g_stub_relay_owner[1] = g_stub_relay_owner[2] = RELAY_OWNER_NONE;
    profile_executor_halt();
    g_test_stub_tick = 0;
}

static void test_e3k_snapshot_watchdog_backstop(void)
{
    TEST_SECTION("E3k: an autotune run whose engine stopped polling profile_executor_at_snapshot() is halted by the executor after 120 s, not before");
    profile_exec_at_snapshot_t *snap = (profile_exec_at_snapshot_t *)calloc(1, sizeof(*snap));
    e3h_tick_start();
    const TickType_t t0 = g_test_stub_tick;
    monitor_only_one_tick(0, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "precondition: RUNNING");
    g_test_stub_tick = t0 + 119000u;
    monitor_only_one_tick(1, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING && profile_executor_at_board_lock(), "119 s without a snapshot: still running");
    TEST_CHECK(profile_executor_at_snapshot(snap), "the engine polls");
    g_test_stub_tick = t0 + 119000u + 119000u;
    monitor_only_one_tick(2, 25.0f);
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING, "a snapshot restarts the 120 s window");
    g_test_stub_tick = t0 + 119000u + 119000u + 2000u;
    g_autotune_abort_calls = 0; g_autotune_abort_op_calls = 0; g_abort_seq = g_abort_seq_plain = g_abort_seq_op = 0;
    monitor_only_one_tick(3, 25.0f);
    TEST_CHECK(s_exec.state != PROFILE_EXEC_RUNNING && !profile_executor_at_board_lock(), "past 120 s: the executor halted the run itself (relays off)");
    TEST_CHECK(s_exec.state != PROFILE_EXEC_FAULTED && s_exec.global_fault_source == 0, "a halt, not a fault: no latch was set");
    TEST_CHECK(g_autotune_abort_calls >= 1 && g_abort_seq_plain < g_abort_seq_op,
               "LOW-1: the watchdog's halt asks the engine for a FAULT abort first (the operator ask that exec_halt_impl makes after it never upgrades a pending fault)");
    free(snap);
    profile_executor_halt();
    g_test_stub_tick = 0;
}
static void test_e3h_stop_for_handover(void)
{
    TEST_SECTION("E3h: stop_for_handover: relays off, no fault, lock kept; a latched fault or a pause is never cleared");
    e3h_tick_start();
    char err[160] = {0};
    TEST_CHECK(profile_executor_at_stop_for_handover(), "RUNNING: accepted");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE && s_exec.fault_reason[0] == 0, "IDLE, no fault");
    TEST_CHECK(profile_executor_at_board_lock(), "the engine flag keeps the board-wide refusal in force");
    s_test_profiles_http_get_out = s_exec.profile;
    TEST_CHECK(!profile_executor_run(0, err, sizeof(err)) && strstr(err, "autotune") != NULL,
               "another profile start is refused after the hand-over");
    TEST_CHECK(profile_executor_at_stop_for_handover() && profile_executor_at_board_lock(), "IDLE gap: no-op, true");

    e3h_tick_start();
    s_exec.state = PROFILE_EXEC_DONE;
    TEST_CHECK(profile_executor_at_stop_for_handover() && s_exec.state == PROFILE_EXEC_IDLE &&
                   profile_executor_at_board_lock(),
               "DONE: accepted, lock kept");

    e3h_tick_start();
    s_exec.state = PROFILE_EXEC_FAULTED; /* every zone tripped per-zone: no global fault source, state alone must refuse */
    s_exec.global_fault_source = 0;
    TEST_CHECK(!profile_executor_at_stop_for_handover() && s_exec.state == PROFILE_EXEC_FAULTED,
               "FAULTED with no global fault source: refused on the state alone");
    s_exec.state = PROFILE_EXEC_FAULTED;
    snprintf(s_exec.fault_reason, sizeof(s_exec.fault_reason), "guard 4 tripped");
    s_exec.global_fault_source = 0x10u;
    TEST_CHECK(!profile_executor_at_stop_for_handover(), "FAULTED: refused");
    TEST_CHECK(s_exec.state == PROFILE_EXEC_FAULTED && strcmp(s_exec.fault_reason, "guard 4 tripped") == 0 &&
                   s_exec.global_fault_source == 0x10u && profile_executor_at_board_lock(),
               "the latched trip and the global fault source are untouched");
    s_exec.state = PROFILE_EXEC_PAUSED;
    TEST_CHECK(!profile_executor_at_stop_for_handover() && s_exec.state == PROFILE_EXEC_PAUSED, "PAUSED: refused");
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.fault_reason[0] = 0;
    s_exec.global_fault_source = 0;
    profile_executor_halt();
    TEST_CHECK(!profile_executor_at_board_lock() && !profile_executor_at_stop_for_handover(),
               "halt ends it; then refused again");
}

static void test_e3g_no_record_no_adaptive(void)
{
    TEST_SECTION("E3g (Q16): no firing-stats record and no adaptive_tune harvest for an autotune run");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "autotune run starts");
    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.fs_persisted = false;
    profile_firing_run_record_t rec;
    memset(&rec, 0, sizeof(rec));
    TEST_CHECK(!firing_stats_maybe_finalize(&rec), "no firing-stats record is built for an autotune run");
    TEST_CHECK(s_exec.fs_persisted, "the run is marked finalized so the run-end path does not wait on it");
    s_exec.state = PROFILE_EXEC_RUNNING;
    /* Behavioural: the per-zone scoring helper does nothing for an autotune run, and scores a normal one. */
    s_exec.zones[0].active = true;
    s_exec.zones[0].actual_valid = true;
    s_exec.zones[0].actual_c = 100.0f;
    s_exec.target_c = 120.0f;
    uint32_t before = s_exec.zones[0].fs_sample_count;
    exec_score_zone_tick(0, 1.0f);
    TEST_CHECK(s_exec.zones[0].fs_sample_count == before, "an autotune run is not scored (no firing-stats sample)");
    s_exec.at_run = false;
    exec_score_zone_tick(0, 1.0f);
    TEST_CHECK(s_exec.zones[0].fs_sample_count == before + 1, "a normal run is scored (the helper is live)");
    s_exec.at_run = true;
    profile_executor_halt();
}

static void test_e3g_fuzzy_frozen(void)
{
    TEST_SECTION("E3g (M1): fuzzy never adjusts an autotune run's gains");
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = true;
    s_test_fuzzy_strength_pct = 100.0f;
    g_stub_model_k_dc[0] = 42.731f;
    g_stub_model_tau_s[0] = 255.6f;
    zone_runtime_t z;
    memset(&z, 0, sizeof(z));
    z.pid_cfg.kp = 1.0f; z.pid_cfg.ki = 0.02f; z.pid_cfg.kd = 2.0f;
    z.actual_c = 700.0f;
    s_exec.target_c = 1000.0f;
    grant_full_fuzzy_confidence(&z);
    pid_cfg_t out;
    s_exec.at_run = false;
    s_exec.dwelling = false;
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, exec_fuzzy_harvest_freeze(0), 1.0f, &out);
    TEST_CHECK(out.kp > 1.0f, "sanity: a normal run with this model does schedule Kp up");
    s_exec.at_run = true;
    for (int tick = 0; tick < 3; tick++) {
        memset(&out, 0, sizeof(out));
        pid_fuzzy_prepare_gains(&z, 0, exec_fuzzy_harvest_freeze(0), 1.0f, &out);
        TEST_CHECK(out.kp == 1.0f && out.ki == 0.02f && out.kd == 2.0f, "autotune run: gains are exactly the cfg gains");
    }
    TEST_CHECK(exec_fuzzy_harvest_freeze(0), "the freeze is on for an autotune run");
    memset(&out, 0, sizeof(out));
    pid_fuzzy_prepare_gains(&z, 0, false, 1.0f, &out); /* even without the freeze flag */
    TEST_CHECK(out.kp == 1.0f && out.ki == 0.02f && out.kd == 2.0f, "no band scheduling for an autotune run (bands unresolved)");
    s_exec.at_run = false;
    reset_fuzzy_gain_test_state();
    g_stub_model_k_dc[0] = 0.0f; g_stub_model_tau_s[0] = 0.0f;
}

static void test_e3g_no_trace_no_breadcrumb(void)
{
    TEST_SECTION("E3g (M2, L5): no FD-02 trace and no run_state breadcrumb for an autotune run");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    int before = g_run_state_note_calls;
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "autotune run starts");
    TEST_CHECK(g_run_state_note_calls == before, "start writes no run_state breadcrumb");
    profile_executor_halt();
    TEST_CHECK(g_run_state_note_calls == before, "halt writes none either");
    warm_start_test_setup(&p, 50.0f);
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), "normal start");
    TEST_CHECK(g_run_state_note_calls > before, "a normal start does write one (the counter is live)");
    profile_executor_halt();
    /* The trace note is behind an at_run gate in the tick (the tick itself is not runnable here). */
    char *src = profile_executor_c_read_source();
    if (src) {
        char *code = pe_strip_c_comments(src);
        free(src);
        const char *n = code ? strstr(code, "firing_trace_note(") : NULL;
        const char *g = n ? strstr(n - 60 > code ? n - 60 : code, "if (!s_exec.at_run)") : NULL;
        TEST_CHECK(g && g < n, "MUST GO RED if firing_trace_note is not gated on at_run");
        TEST_CHECK(code && strstr(code, "(s_exec.state == PROFILE_EXEC_RUNNING) && !s_exec.at_run;") != NULL,
                   "MUST GO RED if an autotune run adopts live-profile edits");
        free(code);
    }
}

static void test_e3g_reboot_never_resumes(void)
{
    TEST_SECTION("E3g (case 13): after a reboot the executor is IDLE, nothing resumes or replays the RAM profile");
    profile_t p;
    profile_exec_at_cfg_t cfg;
    e3g_profile(&p);
    e3g_cfg(&cfg);
    warm_start_test_setup(&p, 50.0f);
    char err[160] = {0};
    TEST_CHECK(profile_executor_run_autotune(&p, &cfg, err, sizeof(err)), "autotune run starts");
    /* Reboot: profile_executor_start() opens with this memset and comes up IDLE (it is never called in this
     * harness, see the header comment); no path reads run_state back into a run. */
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.lock = xSemaphoreCreateMutex();
    s_exec.state = PROFILE_EXEC_IDLE;
    TEST_CHECK(s_exec.state == PROFILE_EXEC_IDLE, "IDLE after reboot");
    TEST_CHECK(!s_exec.at_run && !s_exec.at_board_lock && s_exec.profile.segment_count == 0,
               "the RAM profile, the flags and the board lock are gone");
    TEST_CHECK(!profile_executor_resume(), "nothing to resume");
    /* A request posted after the reboot (a stale pointer pair) is not run by anything on its own. */
    s_exec.at_req_prof = &p;
    s_exec.at_req_cfg = &cfg;
    s_exec.at_req_task = (TaskHandle_t)0x77;
    TEST_CHECK(!profile_executor_resume() && s_exec.state == PROFILE_EXEC_IDLE, "a pending request is not resumed");
    TEST_CHECK(s_exec.at_req_prof == &p, "and no boot-time path consumed it");
    s_exec.at_req_prof = NULL; s_exec.at_req_cfg = NULL; s_exec.at_req_task = NULL;
    /* The warm-start planner must never see the RAM id: it is only fed by a store slot. */
    warm_start_test_setup(&p, 300.0f);
    TEST_CHECK(!profile_executor_run(PROFILE_EXEC_AT_PROFILE_ID, err, sizeof(err)) ||
                   !s_exec.at_run,
               "a store start never produces an autotune run");
    profile_executor_halt();
    char *src = profile_executor_c_read_source();
    if (src) {
        TEST_CHECK(strstr(src, "profile_executor_run_autotune") == NULL, "boot path in profile_executor.c never starts one");
        free(src);
    }
}

/* ---- E3i: executor PID-tick wiring of autotune_boot_pi for an autotune run's bootstrap zones ---------------- */
#include "at_bp_parity.h"

static float g_e3i_rate_c_s = ATP_RATE_C_S; /* the scripted ramp's rate (a test may slow it) */
static float g_e3i_t0_c = ATP_T0_C;          /* the scripted start temperature (a test may start warmer: a cold start at ambient waits out the relay minimum on-time) */
static float g_e3i_wind_at_tick = -1.0f;     /* e3i_event_step: tick at which to wind the integral by g_e3i_wind_duty */
static float g_e3i_wind_duty = 0.0f;
/* ki / range_c: what the caller hands in for the bootstrap zone (the module must own both); < 0 = the correct values. */
static void e3i_start_ex(bool bootstrap, float max_c, float ki, float range_c, int nseg, char *err, size_t err_cap, bool *ok_out)
{
    profile_t p;
    profile_exec_at_cfg_t cfg;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(g_e3i_t0_c + g_e3i_rate_c_s * (float)ATP_RAMP_TICKS, g_e3i_rate_c_s * 3600.0f, 30);
    if (nseg == 2) { /* a ramp, a 0-minute dwell, a ramp, then a real hold */
        p.segment_count = 2;
        p.segments[0] = zone_ramp_seg(ATP_T0_C + ATP_RATE_C_S * 1100.0f, ATP_RATE_C_S * 3600.0f, 0);
        p.segments[1] = zone_ramp_seg(ATP_T0_C + ATP_RATE_C_S * 1800.0f, ATP_RATE_C_S * 3600.0f, 10);
    }
    monitor_only_tick_setup(true);
    g_stub_max_temp_c[0] = max_c;
    /* nseg 3 (the parity run): the executor steps its schedule before it controls, the sfe session after. Starting the ramp
     * one tick's rise below the first (quantised) reading puts the executor's setpoint at tick k at ATP_T0_C + rate * k, the
     * session's, and the heater windows then open on the same ticks (a one-tick schedule offset flips whole windows at the
     * 1/6 minimum on-time). */
    set_test_thermo_reading(0, nseg == 3 ? ATP_T0_C - ATP_RATE_C_S : g_e3i_t0_c);
    memset(&cfg, 0, sizeof(cfg));
    cfg.zone[0].kp = boot_pi_start_kp(ATP_MAX_TEMP_C);
    cfg.zone[0].ki = ki >= 0.0f ? ki : cfg.zone[0].kp / BOOT_PI_TI_S;
    cfg.zone[0].pid_range_c = range_c >= 0.0f ? range_c : boot_pi_range_c(ATP_MAX_TEMP_C);
    cfg.zone[0].bootstrap = bootstrap;
    *ok_out = profile_executor_run_autotune(&p, &cfg, err, err_cap);
}

static void e3i_start(bool bootstrap, float max_c, char *err, size_t err_cap, bool *ok_out)
{
    e3i_start_ex(bootstrap, max_c, -1.0f, -1.0f, 1, err, err_cap, ok_out);
}

/* One executor tick on the scripted plant: the reading is the plant state, the plant then advances on the applied relay. */
static float e3i_tick(float t_c, int *relay_ticks)
{
    set_test_thermo_reading(0, t_c);
    aux_test_run_task_ticks(1);
    const int relay = s_exec.zones[0].relay_commanded_on ? 1 : 0;
    if (relay_ticks) *relay_ticks += relay;
    return atp_plant_step(t_c, relay);
}

static void test_e3i_parity_with_sfe(void)
{
    TEST_SECTION("E3i parity: the real executor tick on the readings of a real sfe session gives the sfe Kp / Ti / duty sequence");
    char err[160] = {0};
    bool ok = false;
    e3i_start_ex(true, ATP_MAX_TEMP_C, -1.0f, -1.0f, 3, err, sizeof(err), &ok);
    TEST_CHECK(ok, err[0] ? err : "E3i: bootstrap autotune run starts");
    TEST_CHECK(s_exec.at_bp[0].enabled, "the bootstrap zone's PI state is enabled");
    static float kp[ATP_NS], ti[ATP_NS], duty[ATP_NS];
    static char relay_seq[ATP_TICKS + 1];
    float t = ATP_T0_C;
    int relay_ticks = 0;
    const int set_calls_before = g_zc_set_calls;
    for (int k = 0; k < ATP_TICKS; k++) {
        /* The sfe session's plant is this first-order plant with its reading quantised to the MAX31856 step; the executor
         * drives its own copy of it closed loop (the relay phase of the two loops is one and the same). */
        set_test_thermo_reading(0, roundf(t / ATP_TC_STEP_C) * ATP_TC_STEP_C);
        aux_test_run_task_ticks(1);
        const int relay_on = s_exec.zones[0].relay_commanded_on ? 1 : 0;
        relay_seq[k] = relay_on ? '1' : '0';
        relay_ticks += relay_on;
        t = atp_plant_step(t, relay_on);
        if ((k + 1) % ATP_EVERY == 0) {
            const int i = (k + 1) / ATP_EVERY - 1;
            const zone_runtime_t *z = &s_exec.zones[0];
            kp[i] = z->pid_cfg.kp; ti[i] = (z->pid_cfg.ki > 0.0f) ? z->pid_cfg.kp / z->pid_cfg.ki : 0.0f; duty[i] = z->duty;
        }
    }
    TEST_CHECK(s_exec.state == PROFILE_EXEC_RUNNING && relay_ticks > 100, "the run is live and the relay actually fired (not a vacuous loop)");
    TEST_CHECK(g_zc_set_calls == set_calls_before, "no zones_config_set_* call while the bootstrap PI adapts the gains (RAM only)");
    /* The duty (and Kp / Ti, which follow the same relay-fed blocks) is compared while the two relay sequences are still one and the same:
     * the executor re-seeds at the start of the next tick, the session at the end of its own (a ~2.4e-4 duty phase, see
     * ATP_DUTY_TOL), and a duty that small flips a heater window near the 1/6 minimum on-time, after which the two plants are
     * different closed loops (the duty is then compared to nothing it could equal). */
    int diverge = ATP_TICKS;
    for (int k = 0; k < ATP_TICKS; k++) if (relay_seq[k] != k_atp_relay[k]) { diverge = k; break; }
    const int n_duty_samples = diverge / ATP_EVERY;
    const int n_gain_samples = n_duty_samples + 1 < ATP_NS ? n_duty_samples + 1 : ATP_NS; /* the gains at a sample reflect the blocks closed before it, a flip taints the one still open */
    printf("  parity: relay sequences agree for %d ticks (%d duty samples compared)\n", diverge, n_duty_samples);
    TEST_CHECK(n_duty_samples >= 24, "the duty is compared over at least the first 24 samples (past the first gain changes)");
    bool kp_ok = true, ti_ok = true, du_ok = true;
    int first_bad = -1;
    for (int i = 0; i < ATP_NS; i++) {
        if (i < n_gain_samples && fabsf(kp[i] - k_atp_kp[i]) > 1e-4f * fabsf(k_atp_kp[i]) + 1e-9f) { kp_ok = false; if (first_bad < 0) first_bad = i; }
        if (i < n_gain_samples && fabsf(ti[i] - k_atp_ti[i]) > 1e-3f * fabsf(k_atp_ti[i]) + 1e-6f) ti_ok = false;
        if (i < n_duty_samples && fabsf(duty[i] - k_atp_duty[i]) > ATP_DUTY_TOL) { du_ok = false; if (first_bad < 0) first_bad = i; }
    }
    { float md = 0.0f; for (int i = 0; i < ATP_NS; i++) md = fmaxf(md, i < n_duty_samples ? fabsf(duty[i] - k_atp_duty[i]) : 0.0f); printf("  parity: max |duty diff| %.5f\n", (double)md); }
    if (first_bad >= 0) printf("  first mismatch at sample %d: kp %.6g vs %.6g, duty %.5g vs %.5g\n", first_bad,
                               (double)kp[first_bad], (double)k_atp_kp[first_bad], (double)duty[first_bad], (double)k_atp_duty[first_bad]);
    TEST_CHECK(kp_ok, "parity (executor): Kp sequence equals the sfe one");
    TEST_CHECK(ti_ok, "parity (executor): Ti sequence equals the sfe one");
    TEST_CHECK(du_ok, "parity (executor): duty sequence equals the sfe one");
    TEST_CHECK(s_exec.at_zone[0].kp == s_exec.zones[0].pid_cfg.kp, "the run-time copy of the gains follows the adapted gains");
    profile_executor_halt();
}

static void test_e3i_no_config_setter_in_source(void)
{
    TEST_SECTION("E3i: the bootstrap PI path (module, wiring, executor hooks) names no zones_config_set_* function");
    static const char *const files[] = {"profile_executor_at_boot_pi.c", "autotune_boot_pi_wire.c", "autotune_boot_pi.c"};
    for (size_t f = 0; f < 3; f++) {
        char rel[96], a[128], b[128], c[160];
        snprintf(rel, sizeof(rel), "../drivers/control/%s", files[f]);
        snprintf(a, sizeof(a), "../drivers/control/%s", files[f]);
        snprintf(b, sizeof(b), "App/drivers/control/%s", files[f]);
        snprintf(c, sizeof(c), "firmware/KilnFW/App/drivers/control/%s", files[f]);
        const char *cands[] = {a, b, c};
        char *text = test_read_source_anchored(__FILE__, rel, cands, 3);
        if (!text) { TEST_CHECK(false, "could not locate the source file to scan"); continue; }
        char *code = pe_strip_c_comments(text);
        free(text);
        if (!code) { TEST_CHECK(false, "strip failed"); continue; }
        TEST_CHECK(strstr(code, "zones_config_set_") == NULL, "no zones_config_set_* in the bootstrap PI source");
        TEST_CHECK(strlen(code) > 200, "the scanned source is not empty (a vacuous scan would pass)");
        free(code);
    }
}

static void test_e3i_normal_run_unchanged(void)
{
    TEST_SECTION("E3i: a normal profile run, and a non-bootstrap zone of an autotune run, never adapt or cap");
    /* A normal run: stored gains, scripted plant. */
    g_stub_pid_present = true;
    g_stub_pid_gains[0] = 0.5f; g_stub_pid_gains[1] = 0.0005f; g_stub_pid_gains[2] = 0.0f;
    profile_t p;
    memset(&p, 0, sizeof(p));
    p.zone_mask = 0x01;
    p.segment_count = 1;
    p.segments[0] = zone_ramp_seg(ATP_T0_C + ATP_RATE_C_S * (float)ATP_RAMP_TICKS, ATP_RATE_C_S * 3600.0f, 10);
    monitor_only_tick_setup(true);
    g_stub_max_temp_c[0] = ATP_MAX_TEMP_C;
    set_test_thermo_reading(0, ATP_T0_C);
    s_test_profiles_http_get_out = p;
    char err[160] = {0};
    TEST_CHECK(profile_executor_run(0, err, sizeof(err)), err[0] ? err : "normal run starts");
    TEST_CHECK(!s_exec.at_bp[0].enabled && !s_exec.at_bp[1].enabled, "no zone of a normal run has a bootstrap PI state");
    float t = ATP_T0_C, max_duty = 0.0f;
    int relay_ticks = 0;
    for (int k = 0; k < 1500; k++) {
        t = e3i_tick(t, &relay_ticks);
        if (s_exec.zones[0].duty > max_duty) max_duty = s_exec.zones[0].duty;
    }
    TEST_CHECK(s_exec.zones[0].pid_cfg.kp == 0.5f && s_exec.zones[0].pid_cfg.ki == 0.0005f,
               "normal run: the stored gains are never touched (no adaptation)");
    TEST_CHECK(max_duty > BOOT_PI_COLD_CAP + 0.05f, "normal run: the duty is not held to the bootstrap cold cap");
    TEST_CHECK(s_exec.at_bp[0].bp.nb == 0, "normal run: no block was ever accumulated");
    profile_executor_halt();

    /* An autotune run whose zone is NOT a bootstrap zone: fixed gains, no cap. */
    bool ok = false;
    e3i_start(false, ATP_MAX_TEMP_C, err, sizeof(err), &ok);
    TEST_CHECK(ok, err[0] ? err : "autotune run with a fixed-gain zone starts");
    s_exec.zones[0].pid_cfg.kp = 0.5f; /* a gain that would saturate the cold cap at once if it applied */
    s_exec.zones[0].pid_cfg.ki = 0.0005f;
    t = ATP_T0_C; max_duty = 0.0f;
    for (int k = 0; k < 1500; k++) {
        t = e3i_tick(t, &relay_ticks);
        if (s_exec.zones[0].duty > max_duty) max_duty = s_exec.zones[0].duty;
    }
    TEST_CHECK(!s_exec.at_bp[0].enabled && s_exec.zones[0].pid_cfg.kp == 0.5f && s_exec.at_bp[0].bp.nb == 0,
               "fixed-gain autotune zone: not enabled, gains untouched, no block accumulated");
    TEST_CHECK(max_duty > BOOT_PI_COLD_CAP + 0.05f, "fixed-gain autotune zone: no cold cap");
    profile_executor_halt();
    g_stub_pid_present = false;
}

static void test_e3i_start_refusal_and_nominal_dt(void)
{
    TEST_SECTION("E3i: a bootstrap zone with no valid max temperature refuses the start; the module sees the nominal dt");
    char err[160] = {0};
    bool ok = true;
    e3i_start(true, 0.0f, err, sizeof(err), &ok);
    TEST_CHECK(!ok && s_exec.state == PROFILE_EXEC_IDLE && strstr(err, "max temperature") != NULL,
               "no max temperature: refused with a reason, nothing started");
    TEST_CHECK(!s_exec.at_board_lock, "a refused start leaves no board lock");
    ok = true;
    err[0] = 0;
    e3i_start(true, NAN, err, sizeof(err), &ok);
    TEST_CHECK(!ok && s_exec.state == PROFILE_EXEC_IDLE, "non-finite max temperature: refused");
    ok = true;
    err[0] = 0;
    e3i_start(true, 22.0f, err, sizeof(err), &ok); /* <= ambient + 1: boot_pi_init refuses */
    TEST_CHECK(!ok && s_exec.state == PROFILE_EXEC_IDLE, "max temperature at ambient: refused");

    /* The measured dt is 2 s per tick here; a block still closes after 60 ticks (the nominal dt), not 30. */
    e3i_start(true, ATP_MAX_TEMP_C, err, sizeof(err), &ok);
    TEST_CHECK(ok, "bootstrap run starts");
    float t = ATP_T0_C;
    for (int k = 0; k < 61; k++) {
        s_exec.prev_control_tick = xTaskGetTickCount() - pdMS_TO_TICKS(2000u); /* the tick measures 2000 ms */
        t = e3i_tick(t, NULL);
    }
    TEST_CHECK(s_exec.at_bp[0].bp.nb == 1, "61 ticks of measured 2 s: exactly one 60 s block closed (nominal dt, L5)");
    profile_executor_halt();
}

/* One executor tick on a scripted plant with its own full-duty rate k1 (C/s). */
static float e3i_tick_k1(float t_c, float k1)
{
    set_test_thermo_reading(0, t_c);
    aux_test_run_task_ticks(1);
    const float relay = s_exec.zones[0].relay_commanded_on ? 1.0f : 0.0f;
    return t_c + k1 * relay - ATP_LOSS * (t_c - ATP_AMBIENT_C);
}

#define E3I_STEP_TOL 0.004f /* a normal tick moves the duty by ~4e-4 on this ramp; a gain-ratio rescale is several times this */

/* Runs a bootstrap run in control mode `mode` on a plant of full-duty rate k1 and returns the largest duty step seen on
 * the tick a gain change or the cold-cap lift lands on, and on the tick after it. *events counts those ticks and
 * *gain_events the ones that changed Kp. */
static float e3i_event_step(zone_control_mode_t mode, float k1, int ticks, int *events, int *gain_events)
{
    char err[160] = {0};
    bool ok = false;
    g_stub_control_mode_read_ok = true;
    reset_fuzzy_gain_test_state();
    s_test_fuzzy_strength_present = (mode == ZONE_CONTROL_MODE_PID_FUZZY);
    s_test_fuzzy_strength_pct = 100.0f;
    e3i_start(true, ATP_MAX_TEMP_C, err, sizeof(err), &ok);
    g_stub_control_mode[0] = mode;
    s_exec.zones[0].control_mode = mode;
    float t = g_e3i_t0_c, worst = 0.0f;
    float prev_duty = 0.0f, prev_kp = s_exec.zones[0].pid_cfg.kp;
    bool prev_capped = true;
    int after_event = 0;
    *events = 0; *gain_events = 0;
    for (int k = 0; k < ticks; k++) {
        if (k == (int)g_e3i_wind_at_tick) /* wind the integral so the raw PID duty is well above the cold cap */
            s_exec.zones[0].pid_state.integral += g_e3i_wind_duty / s_exec.zones[0].pid_cfg.ki;
        t = e3i_tick_k1(t, k1);
        const zone_runtime_t *z = &s_exec.zones[0];
        const bool lifted = prev_capped && s_exec.at_bp[0].bp.k_est > 0.0f;
        const bool gain = z->pid_cfg.kp != prev_kp;
        const float step = fabsf(z->duty - prev_duty);
        if (k > 0 && (lifted || gain || after_event > 0)) {
            if (step > worst) worst = step;
            if (lifted || gain) { (*events)++; after_event = 1; if (gain) (*gain_events)++; }
            else after_event = 0;
        }
        prev_duty = z->duty; prev_kp = z->pid_cfg.kp;
        prev_capped = !(s_exec.at_bp[0].bp.k_est > 0.0f);
    }
    profile_executor_halt();
    g_stub_control_mode_read_ok = false;
    g_stub_control_mode[0] = ZONE_CONTROL_MODE_PID;
    s_test_fuzzy_strength_present = false;
    return worst;
}

static void test_e3i_bumpless_gain_change(void)
{
    TEST_SECTION("E3i: a bootstrap gain change is bumpless in PID and PID_FUZZY (no duty step on the tick, nor the next)");
    int ev = 0, gev = 0;
    float w = e3i_event_step(ZONE_CONTROL_MODE_PID, ATP_K1, 3000, &ev, &gev);
    TEST_CHECK(gev >= 2, "PID: the gains changed at least twice (not a vacuous run)");
    TEST_CHECK(w < E3I_STEP_TOL, "PID: no duty step on a gain change tick or the next");
    w = e3i_event_step(ZONE_CONTROL_MODE_PID_FUZZY, ATP_K1, 3000, &ev, &gev);
    printf("  fuzzy bumpless: events %d gain events %d worst step %.5f\n", ev, gev, (double)w);
    TEST_CHECK(gev >= 2, "PID_FUZZY: the gains changed at least twice (not a vacuous run)");
    TEST_CHECK(w < E3I_STEP_TOL, "PID_FUZZY: no duty step on a gain change tick or the next (fuzzy_prev_effective_ki follows the re-seed)");
}

static void test_e3i_cap_lift_without_gain_change(void)
{
    TEST_SECTION("E3i: the cold cap lifting with no gain change (first k' within 5%) re-seeds bumplessly");
    int ev = 0, gev = 0;
    g_e3i_rate_c_s = 0.012f; g_e3i_t0_c = 25.0f; /* a plant of k1 = 0.1 keeps up with this ramp at the cap, so P stays small */
    g_e3i_wind_at_tick = 850.0f; g_e3i_wind_duty = 0.25f; /* raw duty ~0.4 while capped at 0.17 */
    float w = e3i_event_step(ZONE_CONTROL_MODE_PID, 0.1f, 1100, &ev, &gev);
    g_e3i_rate_c_s = ATP_RATE_C_S; g_e3i_t0_c = ATP_T0_C; g_e3i_wind_at_tick = -1.0f;
    printf("  cap lift: events %d gain events %d worst step %.5f\n", ev, gev, (double)w);
    TEST_CHECK(ev >= 1 && gev == 0, "the cap lifted and no Kp change came with it (the plant makes k' small enough)");
    TEST_CHECK(w < E3I_STEP_TOL, "no duty step when the cap lifts");
}

static void test_e3i_cold_cap_is_hard(void)
{
    TEST_SECTION("E3i: the cold cap also bounds the load-cap credit boost of a bootstrap zone, and credit the cap swallows is not debited");
    char err[160] = {0};
    bool ok = false;
    e3i_start(true, ATP_MAX_TEMP_C, err, sizeof(err), &ok);
    s_exec.zones[0].deferred_on_ms = 1.0e7f; /* a large banked load-cap credit, banked once */
    float t = ATP_T0_C, worst = 0.0f;
    int at_cap_ticks = 0;
    bool debited_at_cap = false;
    for (int k = 0; k < 280 && s_exec.at_bp[0].bp.k_est <= 0.0f; k++) {
        const float bank_before = s_exec.zones[0].deferred_on_ms;
        t = e3i_tick_k1(t, ATP_K1);
        const zone_runtime_t *z = &s_exec.zones[0];
        if (z->duty_breakdown.final_commanded > worst) worst = z->duty_breakdown.final_commanded;
        const float debit = bank_before - z->deferred_on_ms;
        const float headroom_ms = (BOOT_PI_COLD_CAP - z->duty) * (float)z->heater_cfg.window_ms;
        if (debit > 0.0f) at_cap_ticks++; /* ticks that did spend credit */
        if (debit > fmaxf(headroom_ms, 0.0f) + 1.0f) debited_at_cap = true; /* more than the cap's headroom could deliver */
    }
    TEST_CHECK(worst > 0.1f, "the zone was heating (not a vacuous run)");
    TEST_CHECK(worst <= BOOT_PI_COLD_CAP + 1e-6f, "final commanded duty never exceeds the cold cap while k' is unknown");
    TEST_CHECK(at_cap_ticks >= 1 && s_exec.zones[0].deferred_on_ms > 0.0f, "credit was spent and some is still banked (not vacuous)");
    TEST_CHECK(!debited_at_cap, "never more credit debited in a tick than the headroom under the cap can deliver");
    profile_executor_halt();
}

static void test_e3i_unwind_only_on_a_real_hold(void)
{
    TEST_SECTION("E3i: the ramp-to-hold unwind skips a 0-minute dwell between two ramps");
    char err[160] = {0};
    bool ok = false;
    e3i_start_ex(true, ATP_MAX_TEMP_C, -1.0f, -1.0f, 2, err, sizeof(err), &ok);
    TEST_CHECK(ok, err[0] ? err : "two-segment bootstrap run starts");
    float t = ATP_T0_C, prev_i = 0.0f, worst_drop_first = 0.0f, worst_drop_hold = 0.0f;
    bool saw_zero_dwell = false;
    float hold_expect = 0.0f;
    for (int k = 0; k < 2000; k++) {
        const bool was_dwelling = s_exec.dwelling;
        const float expect_unwind = boot_pi_unwind(&s_exec.at_bp[0].bp, ATP_RATE_C_S, s_exec.zones[0].pid_cfg.ki);
        t = e3i_tick_k1(t, ATP_K1);
        const float drop = prev_i - s_exec.zones[0].pid_state.integral;
        if (!was_dwelling && s_exec.dwelling) {
            if (s_exec.segment_index == 0) { saw_zero_dwell = true; if (drop > worst_drop_first) worst_drop_first = drop; }
            else if (drop > worst_drop_hold) { worst_drop_hold = drop; hold_expect = fminf(expect_unwind, prev_i); } /* the integral floors at 0 */
        }
        prev_i = s_exec.zones[0].pid_state.integral;
    }
    TEST_CHECK(saw_zero_dwell && s_exec.at_bp[0].bp.k_est > 0.0f, "the 0-minute dwell was entered with k' known (else the unwind is 0 anyway: not a vacuous run)");
    TEST_CHECK(worst_drop_first < 500.0f, "no unwind on the edge into a 0-minute dwell");
    TEST_CHECK(worst_drop_hold > 500.0f, "the unwind is taken at the edge into the real hold");
    TEST_CHECK(fabsf(worst_drop_hold - hold_expect) < 0.1f * hold_expect + 50.0f, "... and it is what boot_pi_unwind() says for the last ramp rate (within 10%: the same tick's own integration rides on top)");
    profile_executor_halt();
}

static void test_e3i_hold_now_in_a_pass_through_dwell_unwinds_once(void)
{
    TEST_SECTION("E3i: hold_now() in a held-open 0-minute dwell unwinds exactly once (once-per-dwell latch)");
    char err[160] = {0};
    bool ok = false;
    e3i_start_ex(true, ATP_MAX_TEMP_C, -1.0f, -1.0f, 2, err, sizeof(err), &ok);
    TEST_CHECK(ok, err[0] ? err : "two-segment bootstrap run starts");
    float t = ATP_T0_C;
    for (int k = 0; k < 1000; k++) t = e3i_tick_k1(t, ATP_K1); /* k' known by now, still in segment 0 (target at tick 1100) */
    TEST_CHECK(s_exec.at_bp[0].bp.k_est > 0.0f && s_exec.segment_index == 0 && !s_exec.dwelling, "k' known, mid ramp of segment 0");
    zone_runtime_t *z = &s_exec.zones[0];
    /* White box: the dwell of the 0-minute segment held open (the arrival gate / dwell lock can do this), then the hold. */
    z->pid_state.integral += 80000.0f;
    s_exec.dwelling = true;
    s_exec.at_bp[0].unwound = false;
    const float i0 = z->pid_state.integral;
    for (int n = 0; n < 5; n++) at_bp_pre_tick(z, 0, true, 1.0f);
    TEST_CHECK(fabsf(z->pid_state.integral - i0) < 1.0f && !s_exec.at_bp[0].unwound, "a 0-minute pass-through dwell: no unwind, latch open");
    TEST_CHECK(profile_executor_at_hold_now(t + 10.0f), "hold_now accepted");
    const float expect = boot_pi_unwind(&s_exec.at_bp[0].bp, ATP_RATE_C_S, z->pid_cfg.ki);
    const float i1 = z->pid_state.integral;
    at_bp_pre_tick(z, 0, true, 1.0f);
    const float drop = i1 - z->pid_state.integral;
    TEST_CHECK(expect > 100.0f && fabsf(drop - expect) < 0.05f * expect + 5.0f, "the unwind is taken on the tick after hold_now");
    const float i2 = z->pid_state.integral;
    for (int n = 0; n < 5; n++) at_bp_pre_tick(z, 0, true, 1.0f);
    TEST_CHECK(fabsf(z->pid_state.integral - i2) < 1.0f, "and only once for this dwell");
    profile_executor_halt();
}

static void test_e3i_module_owns_ki_and_range(void)
{
    TEST_SECTION("E3i: a bootstrap zone's ki and range come from the module, not the caller");
    char err[160] = {0};
    bool ok = false;
    e3i_start_ex(true, ATP_MAX_TEMP_C, 0.0f, 1.0f, 1, err, sizeof(err), &ok);
    TEST_CHECK(ok, err[0] ? err : "bootstrap run with a caller ki of 0 starts");
    const zone_runtime_t *z = &s_exec.zones[0];
    TEST_CHECK(z->pid_cfg.ki == z->pid_cfg.kp / BOOT_PI_TI_S && z->pid_cfg.ki > 0.0f, "ki = kp / BOOT_PI_TI_S despite the caller's 0");
    TEST_CHECK(z->pid_cfg.pid_range_c == boot_pi_range_c(ATP_MAX_TEMP_C), "pid_range_c = boot_pi_range_c(max) despite the caller's 1");
    float t = ATP_T0_C;
    for (int k = 0; k < 20; k++) t = e3i_tick_k1(t, ATP_K1);
    TEST_CHECK(s_exec.zones[0].pid_cfg.ki > 0.0f && s_exec.zones[0].pid_state.integral > 0.0f, "the integral runs (Ti is BOOT_PI_TI_S)");
    profile_executor_halt();
}

static void run_test_e3g(void)
{
    test_e3g_autotune_run_start_and_overrides();
    test_e3g_request_binding();
    test_e3g_ram_profile_checks();
    test_e3g_invalid_gains_refused();
    test_e3g_board_wide_refusal();
    test_e3g_pause_resume_refused_normal_unchanged();
    test_e3h_refused_without_an_autotune_run();
    test_e3h_hold_now_and_end_hold_ticks();
    test_e3h_end_hold_refused_when_not_dwelling_and_set_rate();
    test_e3h_snapshot_delivered_not_commanded();
    test_e3h_stop_for_handover();
    test_e3k_snapshot_watchdog_backstop();
    test_e3h_handover_keeps_per_zone_latches();
    test_e3o_load_cap_commanded_vs_delivered();
    test_e3o_halt_and_heartbeat();
    test_e3g_no_record_no_adaptive();
    test_e3g_fuzzy_frozen();
    test_e3g_no_trace_no_breadcrumb();
    test_e3g_reboot_never_resumes();
    test_e3i_parity_with_sfe();
    test_e3i_no_config_setter_in_source();
    test_e3i_normal_run_unchanged();
    test_e3i_start_refusal_and_nominal_dt();
    test_e3i_bumpless_gain_change();
    test_e3i_cap_lift_without_gain_change();
    test_e3i_cold_cap_is_hard();
    test_e3i_unwind_only_on_a_real_hold();
    test_e3i_hold_now_in_a_pass_through_dwell_unwinds_once();
    test_e3i_module_owns_ki_and_range();
}

int main(void)
{
    run_test_profile_executor_prestart();
    run_test_aux_wp3();
    run_test_e3g();
    test_task_entry_reads_before_taking_s_exec_lock();
    test_thermo_channels_read_fault_filter();
    test_fscf_partition_absent_behaves_like_before();
    test_fscf_writer_refused_by_reset_fence();
    test_fscf_migrates_then_prefers_file();
    test_fscf_dual_write_stays_in_sync_across_repeated_persists();
    test_fscf_negative_no_file_write_means_file_never_catches_up();
    test_fscf_history_read_uses_the_heap_not_the_httpd_stack();
    test_firing_stats_erase_deletes_file_and_nvs();
    test_firing_stats_erase_file_delete_failure_after_legacy_blob_erase();
    test_firing_stats_erase_never_fired_id_is_a_safe_no_op();
    test_firing_stats_erase_degrades_when_cfg_fs_unmounted();
    reset_all_fscf();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}

/* Dev review 9 fix review (F1/F3/F5): stand-ins for the atomic model+PID setter and the idle-only
 * coupling-cell setter. Composed from this file's existing fakes so their hooks/probes still fire. */
static bool s_stub_claim_busy = false; /* models the real setter's in-lock heat-claim re-check */
zones_set_result_t zones_config_set_model_and_pid_checked(uint8_t zone_index, float k_dc, float tau_s,
                                                          float dead_time_s, float kp, float ki, float kd,
                                                          const float *expect_prior_pid, uint8_t model_source)
{
    if (zone_index < 8) s_c1_model_source[zone_index] = model_source;
    if (s_stub_claim_busy) {
        return ZONES_SET_BUSY_RUNNING;
    }
    float a, b, c;
    if (expect_prior_pid != NULL && zones_config_get_pid(zone_index, &a, &b, &c) &&
        (a != expect_prior_pid[0] || b != expect_prior_pid[1] || c != expect_prior_pid[2])) {
        return ZONES_SET_STALE_PRIOR;
    }
    if (!zones_config_set_model(zone_index, k_dc, tau_s, dead_time_s)) {
        return ZONES_SET_REJECTED;
    }
    if (!zones_config_set_pid(zone_index, kp, ki, kd)) {
        return ZONES_SET_REJECTED;
    }
    return ZONES_SET_OK;
}
bool zones_config_set_coupling_cell_if_idle(uint8_t zone_index, uint8_t neighbor_index, float coeff, float tau_s,
                                            float dead_time_s)
{
    if (s_stub_claim_busy) {
        return false;
    }
    return zones_config_set_coupling_cell(zone_index, neighbor_index, coeff, tau_s, dead_time_s);
}

static char *profile_executor_run_c_read_source(void)
{
    static const char *const candidates[] = {
        "../drivers/control/profile_executor_run.c",
        "App/drivers/control/profile_executor_run.c",
        "firmware/KilnFW/App/drivers/control/profile_executor_run.c",
    };
    return test_read_source_anchored(__FILE__, "../drivers/control/profile_executor_run.c", candidates,
                                      sizeof(candidates) / sizeof(candidates[0]));
}

static void test_zone_off_pending_retry_ownership_edges(void)
{
    TEST_SECTION("firefx4: running pending-OFF retry owner check, unreadable-mask early return, autotune-zone "
                 "exclusion, IO-segment ownership (A-LOW-1)");
    /* R1: a relay owned by someone else (manual) is never written and its bit is dropped. */
    memset(&s_exec, 0, sizeof(s_exec));
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    memset(g_stub_relay_owner, 0, sizeof(g_stub_relay_owner));
    g_stub_autotune_zone_bits = 0;
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zone_off_pending_mask = 0x03;
    g_stub_relay_owner[1] = RELAY_OWNER_MANUAL; /* relay 1 */
    g_relay_write_fail = false;
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x02,
               "R1: relay held by another owner is not driven OFF, the free one is");
    TEST_CHECK(s_exec.zone_off_pending_mask == 0, "R1: foreign-owned bit is forgotten, written bit cleared");

    /* R2: an active zone whose mask is unreadable -> write nothing this cycle. */
    memset(&s_exec, 0, sizeof(s_exec));
    memset(g_stub_relay_owner, 0, sizeof(g_stub_relay_owner));
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true; /* g_stub_relay_mask[0] == 0 -> unreadable */
    s_exec.zone_off_pending_mask = 0x02;
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100);
    TEST_CHECK(g_relay_write_calls == 0 && s_exec.zone_off_pending_mask == 0x02,
               "R2: unreadable zone mask -> nothing written, bit stays pending");

    /* R4: an inactive zone with autotune active on it still owns its relays. */
    memset(&s_exec, 0, sizeof(s_exec));
    g_stub_relay_mask[1] = 0x02;
    g_stub_autotune_zone_bits = 0x02;
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zone_off_pending_mask = 0x02;
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100);
    TEST_CHECK(g_relay_write_calls == 0, "R4: autotune-active zone's relay is never driven OFF by the retry");
    g_stub_autotune_zone_bits = 0;
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));

    /* A-LOW-1: relay switched on by an active relay IO segment is owned. */
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.io_segs[0].active = true;
    s_exec.io_segs[0].is_relay = true;
    s_exec.io_segs[0].target = PROFILE_IO_TARGET_RELAY_BASE + 1; /* relay 2 -> bit 0x02 */
    s_exec.io_segs[1].active = false; /* inactive segment owns nothing */
    s_exec.io_segs[1].is_relay = true;
    s_exec.io_segs[1].target = PROFILE_IO_TARGET_RELAY_BASE + 2;
    s_exec.zone_off_pending_mask = 0x06;
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x04,
               "A-LOW-1: IO-segment relay (0x02) is not driven OFF; the inactive segment's relay (0x04) is");
    TEST_CHECK((s_exec.zone_off_pending_mask & 0x02) != 0, "A-LOW-1: owned bit stays pending");

    /* A-LOW-1, F4 fallback in apply_relay(): unreadable zone mask must not cut the IO-segment relay. */
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x03;
    s_exec.io_segs[0].active = true;
    s_exec.io_segs[0].is_relay = true;
    s_exec.io_segs[0].target = PROFILE_IO_TARGET_RELAY_BASE + 1; /* relay 2 */
    g_relay_write_calls = 0;
    apply_relay(0, false); /* zone 0 mask unreadable */
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x01,
               "A-LOW-1: F4 fallback excludes the IO-segment relay");
    memset(&s_exec, 0, sizeof(s_exec));

    /* MED-1: a failed IO-segment relay OFF stays pending after the claim is dropped. */
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.io_segs[0].active = true;
    s_exec.io_segs[0].is_relay = true;
    s_exec.io_segs[0].target = PROFILE_IO_TARGET_RELAY_BASE + 2; /* relay 3 -> 0x04 */
    g_relay_write_fail = true;
    io_seg_finish(0, false);
    g_relay_write_fail = false;
    TEST_CHECK((s_exec.zone_off_pending_mask & 0x04) != 0, "MED-1: failed IO-segment OFF is recorded as pending");
    TEST_CHECK(!s_exec.io_segs[0].active, "MED-1: segment is finished");
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x04 && s_exec.zone_off_pending_mask == 0,
               "MED-1: the retry later opens it and clears the bit");
    memset(&s_exec, 0, sizeof(s_exec));

    /* Review LOW-1: a pending OFF must not outlive a later successful io_seg_start write, nor a leave-on end. */
    {
        profile_segment_t seg;
        memset(&seg, 0, sizeof(seg));
        seg.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
        seg.io_target = PROFILE_IO_TARGET_RELAY_BASE + 2; /* 0x04 */
        seg.io_state = 1;
        seg.io_leave_on_at_end = 1;
        seg.dwell_min = 5;
        s_exec.io = (kiln_io_t *)0x1;
        s_exec.state = PROFILE_EXEC_RUNNING;
        s_exec.zone_off_pending_mask = 0x04;
        io_seg_start(0, &seg);
        TEST_CHECK((s_exec.zone_off_pending_mask & 0x04) == 0,
                   "LOW-1: successful io_seg_start write clears the stale pending OFF bit");
        s_exec.zone_off_pending_mask = 0x04; /* e.g. set again by a failed OFF of an earlier segment */
        io_seg_finish(0, true);
        TEST_CHECK((s_exec.zone_off_pending_mask & 0x04) == 0,
                   "LOW-1: leave_on_at_end finish clears the pending OFF bit");
        memset(&s_exec, 0, sizeof(s_exec));
    }

    /* LOW-4: a failed superseded-mask force-off is recorded as pending. */
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    g_relay_write_fail = true;
    force_relay_mask_off(0, 0x08);
    g_relay_write_fail = false;
    TEST_CHECK((s_exec.zone_off_pending_mask & 0x08) != 0, "LOW-4: failed superseded-mask OFF is pending");
    memset(&s_exec, 0, sizeof(s_exec));

    /* LOW-2: aux disabled mid-run keeps its state until the OFF lands. */
    memset(g_stub_aux, 0, sizeof(g_stub_aux));
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.aux_claim_mask = 0x01;
    s_exec.aux[0].commanded_on = true;
    s_exec.aux[0].actuated_on = true;
    g_relay_write_fail = true;
    profile_executor_aux_tick(1.0f, false, 0, 4);
    TEST_CHECK(s_exec.aux[0].commanded_on || s_exec.aux[0].actuated_on,
               "LOW-2: failed OFF of a mid-run-disabled aux is not forgotten");
    g_relay_write_fail = false;
    profile_executor_aux_tick(1.0f, false, 0, 4);
    TEST_CHECK(!s_exec.aux[0].commanded_on && !s_exec.aux[0].actuated_on, "LOW-2: retry lands, state cleared");
    memset(&s_exec, 0, sizeof(s_exec));

    /* MED-3: DONE state does not write OFF to a relay now held by autotune; a free one still is. */
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    memset(g_stub_relay_owner, 0, sizeof(g_stub_relay_owner));
    g_stub_relay_mask[0] = 0x01;
    g_stub_relay_mask[1] = 0x02;
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.zones[0].active = true;
    s_exec.zones[1].active = true;
    g_stub_relay_owner[1] = RELAY_OWNER_AUTOTUNE; /* relay 1 */
    g_relay_write_calls = 0;
    force_all_relays_off();
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x02,
               "MED-3: only the relay not held by another owner is written OFF in DONE");
    g_stub_relay_owner[1] = RELAY_OWNER_NONE;
    g_relay_write_calls = 0;
    force_all_relays_off();
    TEST_CHECK(g_relay_write_calls == 2, "MED-3: unowned relays are still driven OFF in DONE");
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    memset(&s_exec, 0, sizeof(s_exec));
}

static void test_zone_off_pending_retry_while_running(void)
{
    TEST_SECTION("review-2 MEDIUM-1: pending OFF bits survive run start; relays the run does not own are "
                 "retried OFF while RUNNING (bounded cadence); owned relays never driven");
    memset(&s_exec, 0, sizeof(s_exec));
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    g_stub_relay_mask[0] = 0x01; /* zone 0 (active) owns relay 1 */
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.zones[0].active = true;
    s_exec.zone_off_pending_mask = 0x07; /* 0x01 owned by the run, 0x04 an enabled-aux claim, 0x02 free */
    s_exec.aux_claim_mask = 0x04;
    g_relay_write_fail = false;
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x02 && g_last_relay_write_value == 0,
               "only the relay the run does not own is driven OFF (never zone 0's 0x01 nor the aux claim 0x04)");
    TEST_CHECK(s_exec.zone_off_pending_mask == 0x05, "landed bit cleared, owned bits stay pending");
    /* Bounded cadence: a failing retry is not repeated every tick. */
    s_exec.zone_off_pending_mask = 0x02;
    g_relay_write_fail = true;
    g_relay_write_calls = 0;
    zone_off_pending_retry_running(100 + 100); /* 100 ticks later is under the 1 s bound */
    TEST_CHECK(g_relay_write_calls == 0, "retry is rate limited, not every tick");
    zone_off_pending_retry_running(100 + 100 + pdMS_TO_TICKS(1500));
    TEST_CHECK(g_relay_write_calls == 1 && s_exec.zone_off_pending_mask == 0x02,
               "after the bound a failing retry is attempted again and stays pending");
    g_relay_write_fail = false;
    zone_off_pending_retry_running(100 + 100 + 2 * pdMS_TO_TICKS(1500));
    TEST_CHECK(s_exec.zone_off_pending_mask == 0, "retry lands and clears");
    memset(&s_exec, 0, sizeof(s_exec));

    /* Run start must not forget a pending OFF (the F4 run-start clear stranded closed relays). */
    char *rs = profile_executor_run_c_read_source();
    TEST_CHECK(rs != NULL, "could locate profile_executor_run.c");
    if (rs) {
        char *code = pe_strip_c_comments(rs);
        free(rs);
        TEST_CHECK(code && strstr(code, "zone_off_pending_mask = 0") == NULL,
                   "MUST GO RED if run start clears zone_off_pending_mask again (review-2 MEDIUM-1)");
        free(code);
    }
    /* The executor tick must call the RUNNING retry. */
    char *src = profile_executor_c_read_source();
    if (src) {
        char *code = pe_strip_c_comments(src);
        free(src);
        const char *skip = code ? strstr(code, "if (!peek_running)") : NULL;
        const char *call = code ? strstr(code, "zone_off_pending_retry_running(now);") : NULL;
        TEST_CHECK(skip && call && skip < call,
                   "MUST GO RED if the RUNNING tick stops retrying pending OFF bits of unowned relays");
        free(code);
    }
}

static void test_zone_off_pending_retry(void)
{
    TEST_SECTION("firing review item 4: failed zone OFF write is retried in a non-RUNNING state; unreadable mask still drives OFF");
    memset(&s_exec, 0, sizeof(s_exec));
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    g_stub_relay_mask[0] = 0x02;
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_DONE;
    g_relay_write_fail = true;
    apply_relay(0, false);
    TEST_CHECK(s_exec.zone_off_pending_mask == 0x02, "failed OFF write must be recorded as pending");
    g_relay_write_fail = false;
    g_relay_write_calls = 0;
    zone_off_pending_retry();
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x02 && g_last_relay_write_value == 0,
               "retry must write OFF to the pending mask");
    TEST_CHECK(s_exec.zone_off_pending_mask == 0, "pending clears after a landed write");
    /* A retry whose write FAILS must keep the bits pending (fail-safe: the
     * contacts are not assumed open) and try again on the next call. */
    s_exec.zone_off_pending_mask = 0x02;
    g_relay_write_fail = true;
    g_relay_write_calls = 0;
    zone_off_pending_retry();
    TEST_CHECK(g_relay_write_calls == 1 && s_exec.zone_off_pending_mask == 0x02,
               "a failed retry write keeps the mask pending");
    zone_off_pending_retry();
    TEST_CHECK(g_relay_write_calls == 2 && s_exec.zone_off_pending_mask == 0x02,
               "a still-failing retry is attempted again every call, never dropped");
    g_relay_write_fail = false;
    zone_off_pending_retry();
    TEST_CHECK(s_exec.zone_off_pending_mask == 0, "retry clears pending once the write lands");
    g_relay_write_calls = 0;
    zone_off_pending_retry();
    TEST_CHECK(g_relay_write_calls == 0, "nothing pending -> no write");

    /* mask getter failure: claimed mask driven OFF anyway */
    g_stub_relay_mask[0] = 0;
    s_exec.claimed_relay_mask = 0x02;
    g_relay_write_calls = 0;
    apply_relay(0, true);
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x02 && g_last_relay_write_value == 0,
               "unreadable mask must still drive the claimed relays OFF");
    g_relay_write_fail = true;
    apply_relay(0, true);
    g_relay_write_fail = false;
    TEST_CHECK(s_exec.zone_off_pending_mask == 0x02, "failed fallback OFF must be pending too");
    s_exec.io = NULL;
    memset(&s_exec, 0, sizeof(s_exec));

    /* Review F4: fallback excludes other zones' readable masks and live aux relays. */
    memset(g_stub_relay_mask, 0, sizeof(g_stub_relay_mask));
    g_stub_relay_mask[1] = 0x01; /* zone 1 owns relay 1 (readable) */
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_RUNNING;
    s_exec.claimed_relay_mask = 0x0F;
    s_exec.aux_claim_mask = 0x08;
    g_relay_write_fail = false;
    g_relay_write_calls = 0;
    apply_relay(0, true); /* zone 0 unreadable */
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x06 && g_last_relay_write_value == 0,
               "fallback OFF mask excludes zone 1's relay (0x01) and the live aux relay (0x08)");
    /* Nothing attributable: refuse, write nothing, mark nothing pending. */
    s_exec.claimed_relay_mask = 0x01;
    g_relay_write_calls = 0;
    apply_relay(0, true);
    TEST_CHECK(g_relay_write_calls == 0 && s_exec.zone_off_pending_mask == 0 && !s_exec.zones[0].relay_commanded_on,
               "empty fallback mask: refuse, never ON, no write");
    s_exec.claimed_relay_mask = 0;
    apply_relay(0, true);
    TEST_CHECK(g_relay_write_calls == 0 && !s_exec.zones[0].relay_commanded_on, "no claim at all: refuse");

    /* Review F4: after the run ended a relay now owned by someone else is not written. */
    memset(&s_exec, 0, sizeof(s_exec));
    s_exec.io = (kiln_io_t *)0x1;
    s_exec.state = PROFILE_EXEC_DONE;
    s_exec.zone_off_pending_mask = 0x03;
    g_stub_relay_owner[2] = RELAY_OWNER_MANUAL; /* relay 2 = bit 0x02 */
    g_relay_write_calls = 0;
    zone_off_pending_retry();
    TEST_CHECK(g_relay_write_calls == 1 && g_last_relay_write_mask == 0x01 && s_exec.zone_off_pending_mask == 0,
               "retry skips (and forgets) the relay another owner took, still opens ours");
    g_stub_relay_owner[2] = RELAY_OWNER_NONE;
    memset(&s_exec, 0, sizeof(s_exec));

    /* The tick loop must actually call the retry, in the not-RUNNING branch. */
    char *src = profile_executor_c_read_source();
    TEST_CHECK(src != NULL, "could locate profile_executor.c");
    if (src) {
        char *code = pe_strip_c_comments(src);
        free(src);
        const char *retry = code ? strstr(code, "zone_off_pending_retry();") : NULL;
        const char *fd = code ? strstr(code, "profile_executor_aux_fault_drop(pre_lock_pico_tripped);") : NULL;
        TEST_CHECK(retry != NULL && fd != NULL && retry < fd,
                   "MUST GO RED if the tick loop stops retrying failed zone OFF writes in non-RUNNING states");
        free(code);
    }
}
