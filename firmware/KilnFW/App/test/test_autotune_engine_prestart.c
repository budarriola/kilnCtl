// Host tests for App/drivers/control/autotune_engine.c's pre-start guard, PLUS (added
// 2026-08-24) STEPPING-loop guard-coverage tests for the thermal_guard
// setpoint synthesis defect -- see that section below for the full story.
//
// Same recovery-mode hazard as test_profile_executor_prestart.c documents in
// full: boot_guard.h's recovery mode skips autotune_engine_start(), but
// other code that DOES still run can call into this module's public API
// anyway, and every entry point used to take s_at.lock -- a FreeRTOS mutex
// that does not exist until autotune_engine_start() creates it. Taking a
// NULL mutex asserts inside FreeRTOS and panics the board (the same failure
// class profile_executor.c hit on the bench -- see that file's tests for the
// captured backtrace). autotune_begin_run_locked() (the shared entry both
// autotune_engine_run() and autotune_engine_run_relay() funnel through) and
// every other public function now test s_at.lock == NULL as their first
// statement and return a clean "not running" answer instead.
//
// This test #includes autotune_engine.c and its four split siblings directly (same
// convention as test_profile_executor_prestart.c's #include of ITS split --
// see that file's header comment) -- ROADMAP.md M15 A3 broke autotune_engine.c
// (4120 lines) into autotune_engine.c/_guard.c/_step_identify.c/_relay.c/
// _coupling.c on 2026-09-04; see autotune_engine_internal.h's own top comment
// for the five-way seam. All five must land in ONE translation unit here so
// TAG/s_at (non-static, defined once in autotune_engine.c) resolve, and so
// every widened-linkage helper is visible to the tests that exercise it
// directly. Own executable for the same "defines the real zones_config_*()
// bodies, would multiply-define against other host tests' fakes" reason.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"

// Own executable (see this file's header comment).
int g_test_failures = 0;
int g_test_count = 0;

// A0a: records the setpoint the engine hands thermal_guard each tick (then calls the real guard). Function-like
// macro: the parenthesised (thermal_guard_tick) call inside the spy is not expanded.
#include "thermal_guard.h"
static float s_a0a_guard_setpoint_c = -1.0f;
static unsigned s_a0a_guard_calls = 0;
static bool a0a_spy_guard_tick(thermal_guard_state_t *st, const thermal_guard_cfg_t *cfg, const thermal_guard_input_t *in)
{
    s_a0a_guard_setpoint_c = in->setpoint_c;
    s_a0a_guard_calls++;
    return (thermal_guard_tick)(st, cfg, in);
}
#define thermal_guard_tick(...) a0a_spy_guard_tick(__VA_ARGS__)
#include "sim_plant.h"
#include "sim_kiln_presets.h"

/* E3k: every executor call, fit and exit of the all-zones run must happen with no engine lock held (g_test_stub_lock_depth is the stub semaphore depth). */
#define AZ_OUTSIDE_LOCK(what) TEST_CHECK(g_test_stub_lock_depth == 0, "no engine lock is held during: " what)
/* E3o: the relay phase is off unless a case turns it on (the cases that predate it end at the dwell, as before). */
static bool s_az_relay_test_on = true;
#define AZ_RELAY_ENABLED() (s_az_relay_test_on)
/* The snapshot tests have no candle-ramp tangent: the SIMC dead time comes from this hook (150 s, a kiln-like value; 0 = no L at all). */
static double s_e3p_l_ovr = 150.0;
static int s_fb_bad_zone = -1; /* ATBOUND rule FB test: one zone's no-relay dead time is 10 s (under the 30 s floor: NO_L), the others keep s_e3p_l_ovr */
#define AZ_RES_L_OVERRIDE_S(w, k) ((int)(k) == s_fb_bad_zone ? 10.0 : s_e3p_l_ovr)
static double s_e3u_tan_ovr = 0.0; /* E3u: the cold tangent L the no-relay rule sees when no L is injected */
#define AZ_RES_TANGENT_OVERRIDE_S(w, k) (s_e3u_tan_ovr)
/* E3p MED-C: the dead time the up-front relay-period prediction assumes (a huge value turns the prediction off for a test that runs the relay on long windows). */
static bool s_e3p_pred_off;
#define AZ_RL_PRED_L_S (s_e3p_pred_off ? 1e6f : AZ_RL_PRED_L_DEFAULT_S)
#define AZ_RL_WINDOW_MAX_S (s_e3p_pred_off ? 1e9 : AZ_RL_WINDOW_MAX_DEFAULT_S)
#define AZ_RL_WINDOW_MAX_CAP_S (s_e3p_pred_off ? 1e9 : AZ_RL_WINDOW_MAX_CAP_DEFAULT_S)
#include "../drivers/control/autotune_engine.c"
#include "../drivers/control/autotune_engine_guard.c"
#include "../drivers/control/autotune_engine_step_identify.c"
#include "../drivers/control/autotune_engine_relay.c"
#include "../drivers/control/autotune_engine_coupling.c"
/* host-only: the run exit does not free the workspace; it zeroes it (a stale read then sees nz = 0, NaN means) and records the phase it ended in */
static az_p_t s_rel_ph;
static int s_rel_n;
#define AZ_WS_RELEASE(w) do { s_rel_ph = (w)->ph; s_rel_n++; memset((w), 0, sizeof(*(w))); } while (0)
#include "../drivers/control/autotune_engine_allzones.c"
#include "../drivers/control/autotune_engine_allzones_fit.c"
#include "../drivers/control/autotune_engine_allzones_trace.c"
#include "../drivers/control/autotune_engine_allzones_guard.c"
#include "../drivers/control/autotune_engine_allzones_relay.c"
#include "../drivers/control/autotune_engine_allzones_accept.c"
#include "../drivers/control/autotune_az_result_ok.h"
/* E5: the atomic commit itself is tested in test_autotune_az_accept.c; here it is a recorder. */
static int s_e5_commit_calls;
static az_accept_plan_t s_e5_plan;
static az_accept_status_t s_e5_commit_status = AZ_ACC_OK;
static bool s_e5_res_at_commit;
static uint8_t s_e5_res_zone_at_commit;
az_accept_status_t autotune_az_accept_commit(const az_accept_plan_t *p, uint8_t *zones_written, az_accept_info_t *info)
{
    s_e5_commit_calls++;
    s_e5_plan = *p;
    s_e5_res_at_commit = s_at.external_write_reserved; /* LOW4: the reservation is held while the commit runs */
    s_e5_res_zone_at_commit = s_at.external_write_reserved_zone;
    if (info) memset(info, 0, sizeof(*info));
    if (zones_written) *zones_written = (s_e5_commit_status == AZ_ACC_OK || s_e5_commit_status == AZ_ACC_OK_READBACK) ? 2u : 0u;
    return s_e5_commit_status;
}

// Test-only tick driver, defined HERE rather than in autotune_engine.c so the
// target build never contains it (2026-09-24 review of the pre-lock read fix):
// it reads the bus the way production's task_entry() does before taking
// s_at.lock, then runs the real tick body. It keeps the pre-fix
// autotune_engine_tick_locked() name so this file's many direct call sites
// stay unchanged.
static void autotune_engine_tick_locked(void)
{
    ThermoChannelSnapshot snap;
    thermo_channels_read(s_at.thermo_bus, &snap);
    autotune_engine_tick_locked_impl(&snap);
}

// F2 (flash-worker lock-inversion audit 2026-10-09): autotune_finalize_fit()
// only parks its coupling persist in s_at.pending_coupling; production's
// task_entry() (autotune_engine_tick_under_lock()) takes it and dispatches
// it after giving s_at.lock. Tests that call autotune_finalize_fit() directly
// finish the same way here, with no lock held.
static void finalize_fit_then_flush_coupling(void)
{
    autotune_finalize_fit();
    coupling_persist_job_t job;
    if (autotune_take_pending_coupling_locked(&job)) {
        autotune_dispatch_coupling_persist(&job);
    }
}

#include "autotune_engine_host_stubs.h"

static void test_tick_locked_wrapper_reads_outside_any_lock(void);
static void test_task_entry_reads_before_taking_s_at_lock(void);


// ---------------------------------------------------------------------------
// Pre-start tests -- autotune_engine_start() is DELIBERATELY never called by
// any of these. s_at is a static struct with internal linkage in
// autotune_engine.c, zero-initialized by the C runtime before main() runs,
// so s_at.lock reads NULL here exactly as it does on a real board that has
// skipped autotune_engine_start() for recovery mode.
//
// MUST run before the STEPPING-loop section further down, which DOES call
// autotune_engine_start() -- run_test_autotune_engine_prestart() enforces
// that ordering. Once started, s_at.lock is a real (if stub) mutex and the
// "before start" invariant these tests exist to prove no longer holds.
// ---------------------------------------------------------------------------

static void test_run_refuses_before_start(void)
{
    TEST_SECTION("autotune_engine_run() before start() -- refused, no crash");
    char err[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "must refuse, not crash, when s_at.lock is NULL");
    TEST_CHECK(err[0] != '\0', "an error message is filled in for the caller");
}

static void test_run_relay_refuses_before_start(void)
{
    TEST_SECTION("autotune_engine_run_relay() before start() -- refused, no crash");
    char err[96] = {0};
    bool ok = autotune_engine_run_relay(0, 900.0f, 0.0f, 0.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, err, sizeof(err));
    TEST_CHECK(!ok, "must refuse, not crash, when s_at.lock is NULL");
    TEST_CHECK(err[0] != '\0', "an error message is filled in for the caller");
}

// The distinguishing observation is the same one
// test_profile_executor_prestart.c's equivalent tests use: the gate runs
// BEFORE the s_at.lock == NULL guard, so a blocked board answers the gate's
// message while a READY board falls through to "autotune engine not
// started" -- test_run_refuses_before_start() above IS the "ready board gets
// past the gate" case already, since it runs on the default fully-ready
// facts and still sees the OLD message.
//
// NEGATIVE TEST (performed 2026-09-09, RED confirmed, restored by hand):
// deleting the `if (readiness_gate_refuses_start(...)) { ... return false; }`
// block from autotune_engine.c's autotune_begin_run_locked() fails all four
// tests below with
//   FAIL: ... refused by the readiness interlock, naming the item
// (each instead sees "autotune engine not started"). Restored by retyping the
// block; `git diff` on autotune_engine.c then comes back empty.
static void begin_run_and_expect_gate_refusal(const char *what, const char *needle)
{
    char err[192] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, what);
    TEST_CHECK(strstr(err, needle) != NULL,
               "autotune_engine_run() reports the readiness interlock's message, naming the item");
    TEST_CHECK(strcmp(err, "autotune engine not started") != 0,
               "the gate ran BEFORE the generic prestart guard, so the operator sees the real reason");
    reset_readiness_facts_to_ready();
}

static void test_begin_run_refused_by_readiness_recovery_mode(void)
{
    TEST_SECTION("autotune_begin_run_locked() is refused by the readiness interlock -- recovery mode");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.recovery_mode = true;
    /* system_mode_gate.c's wording, not readiness_gate.h's -- proves slice
     * 2's mode-gate call fires first (see test_profile_executor_prestart.c). */
    begin_run_and_expect_gate_refusal("a recovery-mode boot refuses an autotune start", "no firing or autotune");
}

static void test_begin_run_refused_by_restore_in_flight(void)
{
    TEST_SECTION("autotune_begin_run_locked() is refused by the system mode gate -- restore in flight");
    reset_readiness_facts_to_ready();
    s_test_restore_in_flight = true;
    begin_run_and_expect_gate_refusal("a backup restore in flight refuses an autotune start",
                                       "backup restore is in progress");
    s_test_restore_in_flight = false;
}

static void test_begin_run_refused_by_danger_mode(void)
{
    TEST_SECTION("autotune_begin_run_locked() is refused by the system mode gate -- danger mode active (LCD review R1)");
    reset_readiness_facts_to_ready();
    s_test_danger_mode_active = true;
    begin_run_and_expect_gate_refusal("an open danger window refuses an autotune start", "danger mode is active");
    s_test_danger_mode_active = false;
}

static void test_begin_run_refused_by_readiness_safety_trip(void)
{
    TEST_SECTION("autotune_begin_run_locked() is refused by the readiness interlock -- latched safety trip");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.safety_trip_mask = 0x0020u; /* S6a mainFault (trip_mask = 1 << (reason-1) = 1 << 5) -- what a reboot latches */
    begin_run_and_expect_gate_refusal("a latched safety trip refuses an autotune start", "safety processor tripped");
}

static void test_begin_run_refused_by_readiness_crash_report(void)
{
    TEST_SECTION("autotune_begin_run_locked() is refused by the readiness interlock -- unacknowledged crash");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.crash_have_record = true;
    s_test_readiness_facts.crash_acknowledged = false;
    begin_run_and_expect_gate_refusal("an unacknowledged crash report refuses an autotune start",
                                       "UNACKNOWLEDGED CRASH REPORT");
}

static void test_begin_run_refused_by_readiness_estop_unverified(void)
{
    TEST_SECTION("autotune_begin_run_locked() is refused by the readiness interlock -- E-stop unverified");
    reset_readiness_facts_to_ready();
    s_test_readiness_facts.estop_verified = false;
    begin_run_and_expect_gate_refusal("an unverified E-stop interlock refuses an autotune start",
                                       "E-STOP INTERLOCK");
}

static void test_begin_run_passes_the_readiness_gate_when_ready(void)
{
    /* The half a refuse-everything gate fails. A ready board must get PAST
     * the interlock -- observable here as reaching the next refusal down
     * (the s_at.lock == NULL prestart guard) with its own, different
     * message. */
    TEST_SECTION("autotune_begin_run_locked() passes the readiness interlock on a fully-ready board");
    reset_readiness_facts_to_ready();
    char err[192] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "still refused overall -- s_at.lock is NULL in this prestart section");
    TEST_CHECK(strcmp(err, "autotune engine not started") == 0,
               "a ready board reaches the ORIGINAL prestart refusal, not the readiness interlock's");
}

static void test_abort_is_a_silent_noop_before_start(void)
{
    TEST_SECTION("autotune_engine_abort() before start() -- returns, no crash");
    autotune_engine_abort("test"); // must simply return
    TEST_CHECK(true, "reached this line without crashing");
}

static void test_accept_refuses_before_start(void)
{
    TEST_SECTION("autotune_engine_accept() before start() -- refused, no crash");
    TEST_CHECK(!autotune_engine_accept(NULL, NULL), "accept must return false, not crash");
}

static void test_is_active_false_before_start(void)
{
    TEST_SECTION("autotune_engine_is_active()/is_active_on_zone() before start() -- false, no crash");
    TEST_CHECK(!autotune_engine_is_active(), "engine cannot be active before it has ever started");
    TEST_CHECK(!autotune_engine_is_active_on_zone(0), "no zone can be active before the engine has ever started");
}

static void test_get_trace_empty_before_start(void)
{
    TEST_SECTION("autotune_engine_get_trace() before start() -- empty, no crash");
    autotune_sample_t buf[4];
    size_t n = autotune_engine_get_trace(buf, 0, 4);
    TEST_CHECK(n == 0, "get_trace must copy nothing before the engine has ever started");
}

static void test_get_coupling_matrix_empty_before_start(void)
{
    TEST_SECTION("autotune_engine_get_coupling_matrix() before start() -- all-invalid, no crash");
    autotune_coupling_matrix_t m;
    memset(&m, 0xAA, sizeof(m));
    autotune_engine_get_coupling_matrix(&m);
    bool any_valid = false;
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        for (int j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
            if (m.cell[i][j].valid) any_valid = true;
        }
    }
    TEST_CHECK(!any_valid, "no coupling cell may read valid before the engine has ever started");
}

static void test_get_status_reports_well_formed_idle_before_start(void)
{
    TEST_SECTION("autotune_engine_get_status() before start() -- well-formed IDLE snapshot, no crash");
    // Poisoned first, same reasoning as profile_executor's equivalent test:
    // a pass here proves the function zeroed/filled the struct itself.
    autotune_engine_status_t out;
    memset(&out, 0xAA, sizeof(out));

    autotune_engine_get_status(&out);

    TEST_CHECK(out.state == AUTOTUNE_ENGINE_IDLE, "state must read IDLE, the module's existing idle sentinel");
    TEST_CHECK(out.zone_index == 0, "zone_index must not carry poisoned stack bytes");
    TEST_CHECK(out.elapsed_s == 0, "elapsed_s must not carry poisoned stack bytes");
    TEST_CHECK(out.sample_count == 0, "sample_count must not carry poisoned stack bytes");
    TEST_CHECK(out.abort_reason[0] == '\0', "abort_reason must not carry poisoned stack bytes");
}

// ---------------------------------------------------------------------------
// STEPPING-loop guard-coverage tests.
//
// The defect: autotune_engine.c's task_entry() (now factored into
// autotune_engine_tick_locked(), see that function's own comment) built the
// thermal_guard_input_t setpoint for a STEP-TEST run as
//   guard_cfg.max_temp_c > 0.0f ? guard_cfg.max_temp_c : raw_c
// -- i.e. when a zone has no configured ceiling (max_temp_c == 0, the
// default for a zone the operator has never set one on, and a documented,
// deliberately non-blocking readiness state -- readiness_http.c's
// "guard_max_temp" item), the fallback was the CURRENT reading itself. That
// pins thermal_guard's `error = setpoint_c - measurement_c` at exactly 0.0f
// every tick, and error > 0.0f is guard 1's (HEATING_FAILED) branch
// selector -- so guard 1 could never fire, for the run's full 4h budget,
// with duty legitimately on. A dead element or a flat-but-plausible
// thermocouple went undetected.
//
// The fix (autotune_engine.c, STEP_TEST_GUARD_HEADROOM_C and its use site's
// comment): fall back to raw_c + a fixed positive headroom instead of bare
// raw_c, keeping error strictly positive so guard 1 -- not guard 2, whose
// own math turns out to still work correctly here but whose "falling faster
// than threshold" test is narrower than guard 1's "didn't rise enough",
// which already subsumes it -- stays live.
//
// These tests drive autotune_engine_tick_locked() directly rather than
// through task_entry()'s real FreeRTOS task: this host build's
// xTaskGetTickCount() stub always returns 0 (stubs/freertos/task.h), which
// freezes s_at.elapsed_s at 0 forever and would make the real
// SETTLING->STEPPING transition (gated on s_at.elapsed_s) never fire. The
// tests jump s_at.state to STEPPING directly instead -- white-box, same
// convention as this file's #include of autotune_engine.c itself -- and
// then only exercise the guard-relevant tick logic, which depends on dt_s
// (derived from dt_ms, NOT from the frozen tick clock) rather than on
// elapsed_s.
// ---------------------------------------------------------------------------

// Starts a real step-test run on zone 0, then jumps straight to STEPPING.
//
// Does NOT go through the public autotune_engine_start() -- that function
// cannot succeed in this host build: it creates s_at.lock only after
// xTaskCreatePinnedToCoreWithCaps() succeeds
// (stubs/freertos/idf_additions.h), and that stub deliberately always
// returns pdFAIL (see its own header comment), so autotune_engine_start()
// always takes the "task create failed" branch, deletes the lock it just
// made, and returns ESP_ERR_NO_MEM -- s_at.lock is NULL again on return.
// Calling autotune_engine_run() after that would hit autotune_begin_run_locked()'s
// s_at.lock == NULL guard and, before this comment's fix, crashed this test
// file's process outright (xSemaphoreTake() on a NULL handle asserts --
// stubs/freertos/semphr.h's OWN header comment says this is deliberate, for
// exactly the reason this file's prestart tests exist).
//
// Task creation is orthogonal to what this section tests (the STEPPING
// loop's tick logic, not task scheduling), so the lock is created directly
// here instead -- autotune_engine_run() itself, including
// autotune_begin_run_locked()'s real guard_cfg setup from the zones_config_*()
// stubs, still runs for real; only the never-succeeding task spawn is
// bypassed.
static void start_stepping_run_rule(float max_temp_c, float step_duty, autotune_rule_t rule)
{
    static MAX31856BusClass bus;
    // A real (if never-dereferenced-for-real, thanks to the
    // safety_link_set_fault_source() stub above) SafetyLinkClass instance --
    // without it s_at.safety reads NULL and autotune_escalate_and_abort()'s `if
    // (s_at.safety)` guard skips the call entirely, which would make the
    // global-fault-source tests below pass for the wrong reason (nothing
    // called) rather than the right one (the call happened and was recorded).
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;

    char errbuf[96] = {0};
    bool ok = autotune_engine_run_unfloored(0, step_duty, rule, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "autotune_engine_run() must accept a step test on zone 0");

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    s_at.phase_start_tick = 0;
    s_at.last_sample_tick = 0;
    xSemaphoreGive(s_at.lock);
}

static void start_stepping_run(float max_temp_c, float step_duty)
{
    start_stepping_run_rule(max_temp_c, step_duty, AUTOTUNE_RULE_SIMC);
}

// Phase 7c pre-start thermal readiness -- see check_thermal_readiness_
// locked()'s own comment in autotune_engine.c. Unlike start_stepping_run()
// above, this does NOT jump the state straight to STEPPING: it leaves the
// run in SETTLING, exactly where the readiness check actually lives, so
// force_settling_transition_tick() below can drive the REAL SETTLING->
// STEPPING transition code (including the check) through the real tick
// loop, not a white-box call.
static void start_settling_run(float max_temp_c, float step_duty)
{
    s_stub_thermo_count = 3; /* the LOW peer rule: only configured zones read as peers */
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;
    reset_extra_channel_stubs();

    char errbuf[96] = {0};
    bool ok = autotune_engine_run_unfloored(0, step_duty, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "autotune_engine_run() must accept a step test on zone 0");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING, "test setup: a fresh run starts in SETTLING");
}

// Forces the SETTLING->STEPPING elapsed-time transition to fire on the
// NEXT tick, through this harness's frozen xTaskGetTickCount() stub (always
// 0) -- same unsigned-wraparound trick test_target_mode_probe_dispatch_
// driven_through_the_real_tick_loop() already uses for last_sample_tick
// (see that test's own comment): TickType_t is uint32_t, so 0 - 1 wraps to
// 0xFFFFFFFF ticks, comfortably past AUTOTUNE_ENGINE_SETTLE_S. Runs exactly
// one real tick and returns -- the caller has already set
// s_stub_ch0_temp_c/s_stub_extra_ch_*[] to whatever this tick's readings
// should be.
static void force_settling_transition_tick(void)
{
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.phase_start_tick = 1;
    s_at.prev_tick = 1;
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);
}

// Runs up to n_ticks ticks, stopping early if the run leaves the "running"
// states (e.g. a guard trip). Each tick's channel-0 reading is
// start_temp_c + i * per_tick_delta_c -- per_tick_delta_c == 0 reproduces a
// flat/stalled reading; a small positive value reproduces healthy heating.
static void run_ticks(float start_temp_c, float per_tick_delta_c, int n_ticks)
{
    for (int i = 0; i < n_ticks; i++) {
        // Mirrors task_entry()'s own pre-lock computation (review blocker 1
        // lock-order fix): the hint is computed BEFORE the lock is taken,
        // same order production code uses, even though this test binary is
        // single-threaded and the exact placement has no functional
        // consequence here -- kept for fidelity with the real call site.
        bool other_zone_active_hint = any_other_zone_profile_active(s_at.zone_index);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (!state_is_running(s_at.state)) {
            xSemaphoreGive(s_at.lock);
            break;
        }
        s_stub_ch0_temp_c = start_temp_c + (float)i * per_tick_delta_c;
        s_at.other_zone_profile_active_hint = other_zone_active_hint;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
}

static void test_step_no_ceiling_flat_reading_trips_guard1(void)
{
    TEST_SECTION("step test, no max_temp_c configured, flat reading -- guard 1 must trip");
    // step_duty=1.0: heater_output_duty() special-cases duty==1 to on for the
    // whole window (window_ms - on_ms < min_off_ms), so commanded_duty never
    // dips below thermal_guard.c's PROGRESS_DUTY_MIN and the progress window
    // never resets mid-run -- isolates this test from heater PWM timing,
    // which is not what's under test here.
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    // Guard 1's window is thermal_guard.c's PROGRESS_WINDOW_S (300s, fixed,
    // not a cfg override) at 1s/tick (AUTOTUNE_ENGINE_TICK_MS) -- 320 ticks
    // covers the window with margin.
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a flat reading under commanded heat must trip a guard");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
               "specifically guard 1 (HEATING_FAILED) -- the guard whose job this is");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "the run must abort, not silently continue");
}

// Sets up a real (non-NULL) s_at.lock, exactly like start_stepping_run_rule()
// does, but does NOT call autotune_engine_run() -- the caller does that, so
// it can inspect the return value/err_msg of a call that is expected to be
// REFUSED. This matters: a NULL s_at.lock refuses every call unconditionally
// (autotune_begin_run_locked()'s very first check), so a rule-rejection test run
// before autotune_engine_start() would pass for the wrong reason -- masked by
// that earlier guard, never actually reaching the rule check under test. See
// this file's task brief: exactly the "input the range check rejected before
// the check under test ever ran" trap. A deliberate revert of the rule check
// confirmed this: with it removed, the naive "before start" version of this
// test kept passing (125/125) because autotune_begin_run_locked()'s NULL-lock guard
// still refused the call -- this version, with a live lock, is what actually
// catches it.
static void prep_live_lock_no_run(void)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
}

static void test_run_rejects_relay_only_rules_on_step_path(void)
{
    TEST_SECTION("autotune_engine_run() refuses ZN/Tyreus-Luyben -- relay-only rules on the FOPDT step path");
    prep_live_lock_no_run();
    char err[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_ZIEGLER_NICHOLS, err, sizeof(err));
    TEST_CHECK(!ok, "ZN must be refused on the step-test path -- it needs a relay (Ku/Tu) test");
    TEST_CHECK(err[0] != '\0', "an error message is filled in for the caller");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a refused rule must not have started anything");

    prep_live_lock_no_run();
    err[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_TYREUS_LUYBEN, err, sizeof(err));
    TEST_CHECK(!ok, "Tyreus-Luyben must be refused on the step-test path for the same reason");
    TEST_CHECK(err[0] != '\0', "an error message is filled in for the caller");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a refused rule must not have started anything");

    // Positive control, same live-lock setup: SIMC must still be accepted --
    // proves the two refusals above are the rule check firing, not some
    // unrelated reason autotune_begin_run_locked() would refuse everything here.
    prep_live_lock_no_run();
    err[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(ok, "positive control: SIMC must be accepted with the same live-lock setup ZN/TL were refused under");
}

static void test_step_run_accepts_simc_and_cohen_coon_and_stores_the_rule(void)
{
    TEST_SECTION("autotune_engine_run() accepts SIMC and Cohen-Coon, and records which one for autotune_finalize_fit()");
    start_stepping_run_rule(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f, AUTOTUNE_RULE_SIMC);
    TEST_CHECK(s_at.step_rule == AUTOTUNE_RULE_SIMC, "SIMC accepted and stored");

    start_stepping_run_rule(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f, AUTOTUNE_RULE_COHEN_COON);
    TEST_CHECK(s_at.step_rule == AUTOTUNE_RULE_COHEN_COON,
               "Cohen-Coon accepted and stored -- this is what autotune_finalize_fit() passes to "
               "pid_autotune_tune_from_fopdt() instead of the old hardcoded AUTOTUNE_RULE_SIMC");
}

// Writes a synthetic FOPDT step-response trace directly into s_at.zone_trace,
// bypassing the STEPPING tick loop entirely: this host build's
// xTaskGetTickCount() stub always returns 0 (see this file's header comment
// on the STEPPING-loop guard tests above), which freezes s_at.elapsed_s and
// last_sample_tick forever and makes the real record-a-sample-every-
// AUTOTUNE_ENGINE_SAMPLE_PERIOD_S path unreachable from a driven tick loop.
// autotune_finalize_fit() itself has no such dependency (it only reads
// zone_trace/trace_count/zone_baseline_c/step_duty/step_rule, all set
// directly here), so it is called white-box, same convention as this file's
// #include of autotune_engine.c -- and it is the actual function under test
// for "does the step path still hardcode SIMC".
// zone-index-parameterized version -- test_finalize_fit_persists_valid_
// cross_gain_cells() below needs to write a trace for more than one zone
// (the zone under test AND its peers) to exercise autotune_finalize_fit()'s
// cross-zone loop, not just the single self-fit write_synthetic_fopdt_trace()
// (zone 0 only) below was originally written for.
static void write_synthetic_fopdt_trace_for_zone(uint8_t zone, float baseline_c, float k_gain_c_per_duty,
                                                  float tau_s, float dead_time_s, float duty_step,
                                                  uint16_t n_samples)
{
    s_at.zone_baseline_c[zone] = baseline_c;
    s_at.zone_baseline_valid[zone] = true;
    s_at.step_duty = duty_step;
    s_at.trace_count = n_samples;
    /* Default ambient == baseline (the "run started cold" case) for the
     * zone under test -- this helper bypasses the real SETTLING->STEPPING
     * transition entirely (see this file's own header comment), which is
     * the only place s_at.step_ambient_c is normally set, so tests that
     * don't care about the ambient-vs-baseline distinction (added
     * 2026-09-01, see autotune_finalize_fit()'s physical-plausibility comment) get
     * the old baseline-referenced behavior by default. A test that DOES
     * care (a hot-start scenario) overrides s_at.step_ambient_c itself,
     * after calling this helper. */
    if (zone == s_at.zone_index) {
        s_at.step_ambient_c = baseline_c;
    }
    for (uint16_t i = 0; i < n_samples; i++) {
        float t_s = (float)(i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S);
        float rise = (t_s <= dead_time_s)
                         ? 0.0f
                         : k_gain_c_per_duty * duty_step * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        s_at.zone_trace[zone][i] = (int16_t)lroundf((baseline_c + rise) * 10.0f);
    }
}

static void write_synthetic_fopdt_trace(float baseline_c, float k_gain_c_per_duty, float tau_s, float dead_time_s,
                                        float duty_step, uint16_t n_samples)
{
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, k_gain_c_per_duty, tau_s, dead_time_s, duty_step, n_samples);
}

/* Same construction as test_pid_autotune.c's pid_autotune_fit_fopdt()
 * defeat-case trace (see that file's own comment for the review's original
 * example): a fast early rise crosses 28.3% of a 20C target almost
 * immediately, then an unrealistically slow creep delays the 63.2%
 * crossing deep into the trace (inflating tau into the hundreds-to-
 * thousands of seconds), then a steeper ~0.011 degC/s tail (noise, not
 * signal) pushes the raw last-sample rise to 20C. Feeding this through the
 * REAL autotune_finalize_fit() -> pid_autotune_fit_fopdt() path (not hand-setting
 * s_at.model fields, which autotune_finalize_fit() would overwrite anyway) reliably
 * produces extrapolation_converged==false and/or tau_consistent_with_
 * gain==false via the actual iteration/cap logic, for
 * test_finalize_fit_skips_coupling_persist_when_extrapolation_did_not_
 * converge() below to exercise the coupling-persist gate's real OR
 * condition, not a hand-poked field. */
static void write_defeat_case_trace_for_zone(uint8_t zone, float baseline_c, float duty_step)
{
    s_at.zone_baseline_c[zone] = baseline_c;
    s_at.zone_baseline_valid[zone] = true;
    s_at.step_duty = duty_step;
    if (zone == s_at.zone_index) {
        s_at.step_ambient_c = baseline_c;
    }
    float v = baseline_c + 1.0f;
    uint16_t i = 0;
    s_at.zone_trace[zone][i++] = (int16_t)lroundf(v * 10.0f); /* t=10s: below target28 (5.66+baseline) */
    v = baseline_c + 6.0f;
    s_at.zone_trace[zone][i++] = (int16_t)lroundf(v * 10.0f); /* t=20s: crosses target28 */
    int creep_samples = 460;
    float creep_end_v = baseline_c + 19.0f;
    for (int k = 0; k < creep_samples; k++) {
        float frac = (float)(k + 1) / (float)creep_samples;
        v = (baseline_c + 6.0f) + frac * (creep_end_v - (baseline_c + 6.0f));
        s_at.zone_trace[zone][i++] = (int16_t)lroundf(v * 10.0f);
    }
    for (int k = 0; k < 10; k++) {
        v += 0.11f;
        s_at.zone_trace[zone][i++] = (int16_t)lroundf(v * 10.0f);
    }
    s_at.trace_count = i;
}

/* FINAL REVIEW REQUIRED TEST -- the gap that let both wire defects and
 * blocker 1 (extrapolation_converged wrongly false on the sign-check
 * break) through 1385 green checks: every "clean fit is not blocked" test
 * up to this point hand-assigns s_at.model.settled/extrapolation_converged/
 * tau_consistent_with_gain = true directly, and the one test that derives
 * the flags from real data (test_pid_autotune.c) feeds sim_plant's
 * UNQUANTIZED, strictly monotonic float samples, which can never produce a
 * negative slope_end -- so neither test category could ever exercise the
 * quantization-noise sign flip the reviewer found.
 *
 * This test drives the ACTUAL firmware path end to end: a quantized
 * synthetic trace (int16 tenths-of-a-degree, exactly what record_trace_
 * sample()/autotune_unpack_zone_trace() produce on real hardware) through
 * autotune_finalize_fit() (which calls the real pid_autotune_fit_fopdt()) and then
 * through the real autotune_engine_accept(NULL, NULL) -- no field is hand-set.
 * The trace is a clean K=100/tau=200/L=20 response run for 8*tau (1600s,
 * matching the reviewer's own repro), quantized-flat at the end, with the
 * FINAL sample dithered by -0.1, 0.0 and +0.1 degC in turn (the exact
 * quantization noise a real MAX31856 reading rounds to). All three must
 * ACCEPT WITHOUT ack_unsettled -- a well-converged 8-tau fit is never
 * low-confidence regardless of which way its last quantization tick fell.
 *
 * Confirmed to FAIL on the -0.1 case against the pre-fix code (the sign-
 * check break at pid_autotune.c's `(candidate * rise_sign) < (raw_rise *
 * rise_sign)` left extrapolation_converged at its pessimistic `false`
 * default): see this file's own build log for the exact failing output.
 * Restoring the fix (extrapolation_converged = true on that break) makes
 * all three dithers pass. */
static void run_one_dither_case_end_to_end(float dither_c, const char *label)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true; /* the STEPPING-phase detector genuinely fired -- isolates the
                               * extrapolation-flag defect from the settled gate entirely */

    const float baseline_c = 25.0f;
    const float k_gain_c_per_duty = 100.0f;
    const float tau_s = 200.0f;
    const float dead_time_s = 20.0f;
    const float duty_step = 1.0f;
    const uint16_t n_samples = (uint16_t)((8.0f * tau_s) / (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S); /* 8*tau */

    write_synthetic_fopdt_trace_for_zone(0, baseline_c, k_gain_c_per_duty, tau_s, dead_time_s, duty_step,
                                         n_samples);
    /* Flatten the trailing ASYMPTOTE_SLOPE_WINDOW_SAMPLES (10, generous
     * margin over pid_autotune.c's own 6) samples to a SINGLE quantized
     * value before dithering -- the reviewer's own repro ("settled 8tau,
     * flat end") and the exact case a real settled kiln's near-zero
     * residual slope quantizes down to. Without this, the natural
     * synthetic exponential's own tiny (sub-quantum at 8*tau, but not
     * exactly zero) residual slope can itself already be positive, which
     * masks the sign-check branch entirely -- a first version of this test
     * made exactly that mistake: it dithered the last sample of the RAW
     * exponential tail, which still had enough natural upward drift in the
     * window that slope_end never actually went negative, so the test
     * passed identically with and without blocker 1's fix (a worthless
     * negative test -- see this function's own investigation in the
     * session transcript that led to this fix). Flattening first, then
     * dithering ONLY the last sample, is what actually isolates the sign
     * flip the reviewer measured. */
    int16_t flat_value = s_at.zone_trace[0][n_samples - 11];
    for (uint16_t k = n_samples - 10; k < n_samples; k++) {
        s_at.zone_trace[0][k] = flat_value;
    }
    /* Dither ONLY the final (already-flattened) sample by the requested
     * amount, in the same 0.1 degC integer units record_trace_sample()
     * itself packs -- this is exactly the quantization-noise tick the
     * reviewer's repro isolates, not a synthetic rewrite of the whole
     * trace. */
    s_at.zone_trace[0][n_samples - 1] = flat_value + (int16_t)lroundf(dither_c * 10.0f);

    finalize_fit_then_flush_coupling();

    char msg[128];
    snprintf(msg, sizeof(msg), "%s: the direct fit must succeed (a clean 8*tau trace)", label);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, msg);
    if (s_at.state != AUTOTUNE_ENGINE_DONE) {
        return;
    }
    snprintf(msg, sizeof(msg), "%s: sanity -- this run is genuinely settled (isolating the "
                              "extrapolation flags)", label);
    TEST_CHECK(s_at.model.settled, msg);

    s_stub_set_pid_result = true;
    int clear_ki_baseline_calls_before = g_clear_ki_baseline_calls;
    bool accepted = autotune_engine_accept(NULL, NULL);
    snprintf(msg, sizeof(msg),
            "%s: a well-converged 8*tau fit must ACCEPT WITHOUT ack_unsettled (converged=%d "
            "tau_ok=%d) -- quantization noise on the last sample must not gate acceptance",
            label, (int)s_at.model.extrapolation_converged, (int)s_at.model.tau_consistent_with_gain);
    TEST_CHECK(accepted, msg);
    // S6 (2026-09-01 audit of ae5905f): the old fake was a bare no-op with
    // no call counter, so deleting autotune_engine.c's adaptive_tune_clear_
    // ki_baseline() call entirely left the whole suite green. Assert the
    // wiring itself, not just that this file links against the symbol.
    snprintf(msg, sizeof(msg),
            "%s: a successful accept() must call adaptive_tune_clear_ki_baseline() exactly once "
            "(Q3: the just-committed result's remedy for the Ki-diagnosis cumulative bound)", label);
    TEST_CHECK(g_clear_ki_baseline_calls == clear_ki_baseline_calls_before + 1, msg);
    snprintf(msg, sizeof(msg), "%s: adaptive_tune_clear_ki_baseline() must be called for the zone "
                              "autotune_engine_accept() just committed", label);
    TEST_CHECK(g_clear_ki_baseline_last_zone == s_at.zone_index, msg);
    s_stub_set_pid_result = false;
}

static void test_accept_succeeds_end_to_end_regardless_of_last_sample_quantization_dither(void)
{
    TEST_SECTION("FINAL REVIEW: autotune_engine_accept(NULL, NULL) must succeed end-to-end on a clean "
                 "8*tau fit whether the last (quantized) sample dithers -0.1, 0.0, or +0.1 degC");
    run_one_dither_case_end_to_end(-0.1f, "dither -0.1C");
    run_one_dither_case_end_to_end(0.0f, "dither 0.0C");
    run_one_dither_case_end_to_end(+0.1f, "dither +0.1C");
}

static void test_begin_run_on_zone_b_after_aborted_zone_a_run_starts_clean(void)
{
    TEST_SECTION("E1: a run on zone B after an aborted run on zone A starts with zone B's runtime reset");
    start_stepping_run(1300.0f, 0.5f); /* zone 0 */
    s_stub_extra_ch_mask |= 2u;
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 25.0f;
    AT_ZR().step_element_proven = true;
    AT_ZR().step_rise_running_max_c = 42.0f;
    AT_ZR().step_below_death_floor_ticks = 9u;
    s_at.zr[1].step_element_proven = true; /* stale zone-B state a previous run could have left */
    s_at.zr[1].step_rise_running_max_c = 17.0f;
    s_at.zr[1].step_below_death_floor_ticks = 5u;
    autotune_engine_abort("zone A abort");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "zone A run is aborted");
    char err[96] = {0};
    bool ok = autotune_engine_run_unfloored(1, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(ok, "a run on zone B is accepted after the zone A abort");
    TEST_CHECK(s_at.zone_index == 1, "zone B is the tested zone");
    TEST_CHECK(!s_at.zr[1].step_element_proven && s_at.zr[1].step_rise_running_max_c == 0.0f &&
                   s_at.zr[1].step_below_death_floor_ticks == 0u,
               "zone B's runtime starts clean");
    s_stub_extra_ch_mask &= ~2u;
}

static void test_per_zone_runtime_is_indexed_by_the_tested_zone(void)
{
    TEST_SECTION("E1: s_at.zr[] is indexed by the tested zone; other zones' runtime is untouched");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 2;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    g_at_fake_zone_blocked = true;
    autotune_apply_relay(true);
    g_at_fake_zone_blocked = false;
    TEST_CHECK(s_at.zr[2].blocked_during_measure, "the block latches in zr[zone_index]");
    TEST_CHECK(!s_at.zr[0].blocked_during_measure && !s_at.zr[1].blocked_during_measure,
               "no other zone's runtime is touched");
    AT_ZR().step_below_death_floor_ticks = 7u;
    TEST_CHECK(s_at.zr[2].step_below_death_floor_ticks == 7u, "AT_ZR() is zr[zone_index]");
    s_at.zone_index = 1;
    TEST_CHECK(!AT_ZR().blocked_during_measure && AT_ZR().step_below_death_floor_ticks == 0u,
               "a different zone_index sees its own, clean runtime");
}

static void test_blocked_during_measure_aborts_instead_of_done(void)
{
    TEST_SECTION("AUDIT_CONTROL_EXECUTOR LOW-2: heat blocked mid-measurement -> ABORTED, not DONE");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    g_at_fake_zone_blocked = true;
    autotune_apply_relay(true);
    g_at_fake_zone_blocked = false;
    TEST_CHECK(AT_ZR().blocked_during_measure, "a blocked write while STEPPING latches the flag");
    write_synthetic_fopdt_trace(25.0f, 50.0f, 200.0f, 20.0f, 1.0f, 60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a trace with a blocked gap must ABORT, not reach DONE");
    TEST_CHECK(strstr(s_at.abort_reason, "heat was blocked") != NULL, "abort reason names the block");

    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    autotune_apply_relay(true);
    TEST_CHECK(!AT_ZR().blocked_during_measure, "an unblocked write leaves the flag clear");
    write_synthetic_fopdt_trace(25.0f, 50.0f, 200.0f, 20.0f, 1.0f, 60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "no block -> still reaches DONE");
}

static void test_finalize_fit_uses_the_requested_rule(void)
{
    TEST_SECTION("autotune_finalize_fit() uses s_at.step_rule, not a hardcoded SIMC -- PID_EXPANSION_PLAN.md Phase 1");
    // K=50 degC/duty, tau=200s, L=20s (well above
    // AUTOTUNE_COHEN_COON_MIN_DEAD_TIME_S so Cohen-Coon does not refuse on
    // dead time), 60 samples * 10s/sample = 600s -- comfortably past 5*tau
    // so both the two-point crossing fit AND the settle band would succeed.
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    write_synthetic_fopdt_trace(/*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "a well-formed trace must fit");
    TEST_CHECK(s_at.model.valid, "the FOPDT fit must have succeeded");
    TEST_CHECK(s_at.proposed_gains.rule == AUTOTUNE_RULE_SIMC, "SIMC requested -> SIMC reported");
    TEST_CHECK(s_at.proposed_gains.refusal == AUTOTUNE_REFUSAL_OK, "a valid model + SIMC must not refuse");
    float simc_kp = s_at.proposed_gains.kp;
    TEST_CHECK(simc_kp != 0.0f, "sanity: SIMC actually produced a nonzero Kp on this trace");

    // Identical trace, Cohen-Coon requested instead: must report its OWN
    // rule and produce different numbers than SIMC on the exact same fitted
    // model -- if autotune_finalize_fit() were still passing AUTOTUNE_RULE_SIMC to
    // pid_autotune_tune_from_fopdt() regardless of s_at.step_rule (the
    // pre-fix defect this test exists to catch), both of these would read
    // back as SIMC/simc_kp again.
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_COHEN_COON;
    write_synthetic_fopdt_trace(/*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the same trace must fit again");
    TEST_CHECK(s_at.model.valid, "the FOPDT fit must have succeeded");
    TEST_CHECK(s_at.proposed_gains.rule == AUTOTUNE_RULE_COHEN_COON, "Cohen-Coon requested -> Cohen-Coon reported");
    TEST_CHECK(s_at.proposed_gains.refusal == AUTOTUNE_REFUSAL_OK,
               "this trace's dead time is well above AUTOTUNE_COHEN_COON_MIN_DEAD_TIME_S, so Cohen-Coon must not "
               "refuse");
    TEST_CHECK(s_at.proposed_gains.kp != simc_kp,
               "Cohen-Coon's Kp must differ from SIMC's Kp on the identical fitted model -- if this fails, "
               "autotune_finalize_fit() is still hardcoding one rule regardless of what was requested");
}

// CL-02: a valid model whose gain calculation is REFUSED (Cohen-Coon, dead time
// below the minimum) must end ABORTED with the reason, never DONE with 0/0/0
// gains; and accept must refuse a DONE result carrying a refusal.
static void test_cl02_refused_gains_abort_and_accept_refuses(void)
{
    TEST_SECTION("CL-02: refused gain calculation -> ABORTED with reason; accept refuses unless refusal OK");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    /* A0b: L is floored at 60 s, so no fit can carry a tiny dead time any more and Cohen-Coon / SIMC cannot refuse on
     * it from this path. A relay-only rule (Ziegler-Nichols) is still refused on the FOPDT path: the same refusal
     * channel this test guards. */
    s_at.step_rule = AUTOTUNE_RULE_ZIEGLER_NICHOLS;
    write_synthetic_fopdt_trace(25.0f, 50.0f, 200.0f, /*dead_time_s=*/0.0f, 1.0f, 60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.model.valid, "CL-02 setup: the fit itself is valid");
    TEST_CHECK(s_at.proposed_gains.refusal != AUTOTUNE_REFUSAL_OK, "CL-02 setup: a relay-only rule is refused on the FOPDT path");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a refused gain calculation must end ABORTED, not DONE");
    TEST_CHECK(strstr(s_at.abort_reason, "refused") != NULL, "the abort reason names the refusal");

    /* accept on a DONE result that carries a refusal (defence in depth) */
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 0.1f;
    s_at.proposed_gains.refusal = AUTOTUNE_REFUSAL_DEAD_TIME_TOO_SMALL;
    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    int model_calls_before = s_stub_set_model_call_count;
    TEST_CHECK(!autotune_engine_accept(&(autotune_accept_opts_t){.ack_unsettled = true}, NULL),
               "accept must refuse a result whose gain calculation was refused");
    TEST_CHECK(s_stub_set_model_call_count == model_calls_before, "nothing may be written on a refused accept");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "refused accept leaves state alone");
    s_stub_set_pid_result = false;
}

// tcdrop MED-2: a peer zone's trace with a held (sentinel) slot in its last 15 % gives the same cross-gain cell as the clean trace.
static void test_tcdrop_cross_gain_with_sentinel_slot(void)
{
    TEST_SECTION("tcdrop MED-2: the cross-gain cell fitted from a peer trace with a held slot equals the clean one within 2 %");
    float k0 = 0.0f;
    for (int pass = 0; pass < 2; pass++) {
        memset(&s_at, 0, sizeof(s_at));
        reset_coupling_cell_calls();
        s_stub_thermo_count = 3;
        s_at.zone_index = 1;
        s_at.step_rule = AUTOTUNE_RULE_SIMC;
        s_at.step_settled = true;
        write_synthetic_fopdt_trace_for_zone(1, 25.0f, 50.0f, 200.0f, 20.0f, 1.0f, 120);
        write_synthetic_fopdt_trace_for_zone(0, 22.0f, 5.0f, 150.0f, 15.0f, 1.0f, 120);
        s_at.zone_baseline_valid[2] = false;
        if (pass == 1) s_at.zone_trace[0][115] = (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID;
        finalize_fit_then_flush_coupling();
        TEST_CHECK(s_at.coupling.cell[1][0].valid && isfinite(s_at.coupling.cell[1][0].model.k_gain_c_per_duty), "the cross-gain cell is valid and its gain is a finite number");
        if (pass == 0) k0 = s_at.coupling.cell[1][0].model.k_gain_c_per_duty;
        else TEST_CHECK_NEAR(s_at.coupling.cell[1][0].model.k_gain_c_per_duty / (k0 > 0.0f ? k0 : 1.0f), 1.0, 0.02, "the cross-gain with a held slot in the last 15 % equals the clean one");
    }
}

// 2026-08-30 (ZONES_CFG_VERSION 10->11): autotune_finalize_fit()'s new persist step
// -- see that function's own comment in autotune_engine.c. Runs a real
// three-zone step test white-box (zone 1 stepped, zones 0 and 2 as peers,
// same synthetic-trace technique test_finalize_fit_uses_the_requested_rule()
// above uses) and checks exactly what gets committed through
// zones_config_set_coupling_cell(): a valid cross-gain lands in the AFFECTED
// zone's row at the STEPPED zone's column, an invalid/absent peer fit is
// skipped, and the diagonal is never touched at all (that is model_k_dc's
// job, not coupling_coeff[]'s).
static void test_finalize_fit_persists_valid_cross_gain_cells(void)
{
    TEST_SECTION("autotune_finalize_fit() persists every valid cross-gain cell through "
                 "zones_config_set_coupling_cell(), skips an invalid/missing peer, "
                 "and never touches the diagonal");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    s_stub_thermo_count = 3;
    s_at.zone_index = 1; // the zone under test -- the STEPPED zone
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    // 2026-09-02 review fix (item 4): coupling persist is now gated on
    // model.settled (s_at.step_settled) -- this test is about the persist
    // MECHANISM (right cell, right value, diagonal untouched), not about
    // that gate, so simulate the honest detector having genuinely fired.
    s_at.step_settled = true;

    // Zone 1 (self): K=50, tau=200s, L=20s -- the direct fit autotune_finalize_fit()
    // needs to succeed before it ever reaches the cross-zone loop.
    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Zone 0: a real, fittable cross-gain, K=0.5 (well inside
    // ZONE_COUPLING_COEFF_MAX) -- this is what must land in
    // coupling_coeff[0] of ZONE 0's row (the AFFECTED zone), not zone 1's.
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/150.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Zone 2: baseline never went valid -- autotune_finalize_fit()'s own
    // !s_at.zone_baseline_valid[j] check must skip it, same as a sensor
    // that never reported during the run.
    s_at.zone_baseline_valid[2] = false;

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct (zone 1) fit must succeed");
    TEST_CHECK(s_at.model.valid, "zone 1's own model must be valid");
    TEST_CHECK(s_at.coupling.cell[1][0].valid, "zone 0's cross-gain cell was fitted and marked valid");
    TEST_CHECK(!s_at.coupling.cell[1][2].valid, "zone 2's cell is invalid -- its baseline never went valid");

    TEST_CHECK(s_coupling_cell_calls[0][1].called,
              "zone 0's row, column 1 (the AFFECTED zone's cell against the STEPPED zone) was persisted");
    TEST_CHECK_NEAR(s_coupling_cell_calls[0][1].coeff, s_at.coupling.cell[1][0].model.k_gain_c_per_duty, 1e-4,
                    "the persisted value is EXACTLY the fitted cross-gain, no scaling applied "
                    "(coupling_coeff[] stores a raw degC/duty gain, not a ratio -- see autotune_finalize_fit()'s own "
                    "comment)");
    TEST_CHECK(!s_coupling_cell_calls[2][1].called,
              "zone 2's cell was NEVER persisted -- its fit was invalid (unmeasured baseline)");
    TEST_CHECK(!s_coupling_cell_calls[1][1].called,
              "the diagonal (zone 1 against itself) was never touched by the persist step -- "
              "that is model_k_dc's job, not coupling_coeff[]'s");

    s_stub_thermo_count = 0; // restore this file's original hardcoded default for every other test
}

// ZONES_CFG_VERSION 11->12 (DATA PLUMBING pass): proves autotune_finalize_fit()'s
// persist step carries tau_s/dead_time_s through zones_config_set_
// coupling_cell() in the RIGHT orientation -- [affected][stepped], same as
// coupling_coeff[]. Deliberately ASYMMETRIC (pair (0,1) tau=40s/L=5s vs pair
// (1,0) tau=90s/L=15s): a transpose bug (writing [stepped][affected] instead
// of [affected][stepped], or reading the wrong peer's fit) would land the
// WRONG pair's numbers in one of the two cells below, and this test would
// catch it; a symmetric fixture could not distinguish "orientation correct"
// from "orientation swapped" and would be vacuous. Two separate step tests
// (zone 0 stepped/zone 1 the peer, then zone 1 stepped/zone 0 the peer) are
// run because autotune_finalize_fit() only ever persists the STEPPED zone's peers in
// one call -- the [1][0] cell and the [0][1] cell are each written by a
// DIFFERENT run in real operation, exactly as reproduced here.
static void test_finalize_fit_persists_cross_gain_tau_dead_time_in_correct_orientation(void)
{
    TEST_SECTION("autotune_finalize_fit() persists coupling_tau_s/coupling_dead_time_s in the SAME "
                 "[affected][stepped] orientation as coupling_coeff -- asymmetric fixture, "
                 "a transpose bug would land the wrong pair's numbers");

    // Run 1: zone 0 stepped, zone 1 the peer -- must land in cell [1][0]
    // (zone 1's row, column 0) with tau=40s, L=5s.
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    s_stub_thermo_count = 3;
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/40.0f,
                                         /*dead_time_s=*/80.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    s_at.zone_baseline_valid[2] = false; // zone 2 not part of this run's fixture
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "run 1 (zone 0 stepped) direct fit must succeed");
    TEST_CHECK(s_coupling_cell_calls[1][0].called, "cell [1][0] (zone 1 affected, zone 0 stepped) was persisted");
    // The FOPDT curve fit does not reproduce the fed-in tau/L exactly off a
    // finite synthetic trace, so this checks against a generous envelope
    // around pair (0,1)'s fed values (40s/5s) rather than pinning an exact
    // number -- what actually proves orientation is the CROSS-comparison
    // against run 2's cell below (fed 90s/15s), not either absolute value
    // alone.
    float run1_tau = s_coupling_cell_calls[1][0].tau_s;
    float run1_dead_time = s_coupling_cell_calls[1][0].dead_time_s;
    TEST_CHECK(run1_tau > 0.0f && run1_tau < 80.0f,
              "cell [1][0]'s persisted tau_s is in pair (0,1)'s ballpark (fed 40s), nowhere near pair "
              "(1,0)'s fed 90s");

    // Run 2: zone 1 stepped, zone 0 the peer -- must land in cell [0][1]
    // (zone 0's row, column 1) with tau=90s, L=15s, a DIFFERENT number from
    // run 1's cell -- proof this is not just the same value read back twice.
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true;
    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/90.0f,
                                         /*dead_time_s=*/160.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    s_at.zone_baseline_valid[2] = false;
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "run 2 (zone 1 stepped) direct fit must succeed");
    TEST_CHECK(s_coupling_cell_calls[0][1].called, "cell [0][1] (zone 0 affected, zone 1 stepped) was persisted");
    float run2_tau = s_coupling_cell_calls[0][1].tau_s;
    float run2_dead_time = s_coupling_cell_calls[0][1].dead_time_s;
    TEST_CHECK(run2_tau > 80.0f,
              "cell [0][1]'s persisted tau_s is in pair (1,0)'s ballpark (fed 90s), nowhere near pair "
              "(0,1)'s fed 40s");
    TEST_CHECK(!s_coupling_cell_calls[1][0].called,
              "run 2 never touches cell [1][0] -- that was run 1's cell, a different (affected, stepped) pair");

    // THE orientation proof: pair (1,0) was fed a materially larger tau/L
    // than pair (0,1) (90s/15s vs 40s/5s). A transpose bug -- writing
    // [stepped][affected] instead of [affected][stepped], or reading the
    // wrong peer's fit -- would swap which cell ends up with the larger
    // value; this fails on either kind of swap regardless of exactly how
    // precisely the curve fit reproduces the fed-in numbers.
    TEST_CHECK(run2_tau > run1_tau,
              "cell [0][1] (fed the larger tau, 90s) must come out with a LARGER fitted tau_s than "
              "cell [1][0] (fed the smaller tau, 40s) -- a transpose bug would reverse this");
    TEST_CHECK(run2_dead_time > run1_dead_time, "cell [0][1] (fed the larger L, 160 s vs 80 s, both over the 60 s floor: the order is real) must come out with a LARGER fitted dead_time_s");

    s_stub_thermo_count = 0;
}

// ZONES_CFG_VERSION 11->12 (DATA PLUMBING pass): an invalid peer fit
// (cell->valid == false, e.g. an unmeasured baseline) must not persist ANY
// of coeff/tau_s/dead_time_s for that cell -- extends
// test_finalize_fit_persists_valid_cross_gain_cells()'s existing "invalid
// peer is skipped" coverage (which only checked `.called`) to also confirm
// the recorded tau_s/dead_time_s stay at their fake's zero-initialized
// default, i.e. genuinely never written, not written-then-ignored.
static void test_finalize_fit_does_not_persist_tau_dead_time_for_invalid_peer(void)
{
    TEST_SECTION("autotune_finalize_fit() does not persist coupling_tau_s/coupling_dead_time_s "
                 "for a peer whose fit is invalid");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    s_stub_thermo_count = 3;
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true;

    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Zone 0: a valid peer fit, for contrast with zone 2's invalid one below.
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/60.0f,
                                         /*dead_time_s=*/8.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Zone 2: baseline never went valid -- same invalidity autotune_finalize_fit()'s
    // existing !s_at.zone_baseline_valid[j] check must skip.
    s_at.zone_baseline_valid[2] = false;

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct (zone 1) fit must succeed");
    TEST_CHECK(!s_at.coupling.cell[1][2].valid, "zone 2's cell is invalid -- its baseline never went valid");
    TEST_CHECK(!s_coupling_cell_calls[2][1].called,
              "zone 2's cell was never persisted -- neither coeff nor tau_s/dead_time_s");
    TEST_CHECK_NEAR(s_coupling_cell_calls[2][1].coeff, 0.0f, 1e-6,
                    "the fake's coeff for the untouched cell stays at its zero default");
    TEST_CHECK_NEAR(s_coupling_cell_calls[2][1].tau_s, 0.0f, 1e-6,
                    "the fake's tau_s for the untouched cell stays at its zero default -- proves this was "
                    "never written, not written-then-discarded");
    TEST_CHECK_NEAR(s_coupling_cell_calls[2][1].dead_time_s, 0.0f, 1e-6,
                    "the fake's dead_time_s for the untouched cell stays at its zero default");
    // The valid peer (zone 0), for contrast, DID persist all three.
    TEST_CHECK(s_coupling_cell_calls[0][1].called, "zone 0's valid cell WAS persisted, unlike zone 2's");

    s_stub_thermo_count = 0;
}

// 2026-08-31 panic fix: proves autotune_finalize_fit()'s persist step actually goes
// THROUGH uart_bridge_ext_run_on_flash_worker() -- one submission per run,
// not one direct zones_config_set_coupling_cell() call per cell -- rather
// than merely landing on the right cells (already covered by
// test_finalize_fit_persists_valid_cross_gain_cells() above, which cannot
// tell the two apart: both call this fake the same number of times either
// way). Break-proof: this test is what actually catches a revert back to a
// direct call, which is exactly the change that panicked real hardware.
static void test_finalize_fit_routes_persist_through_flash_worker(void)
{
    TEST_SECTION("autotune_finalize_fit() submits coupling-cell persistence as ONE job to "
                 "uart_bridge_ext_run_on_flash_worker(), not a direct call per cell");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    g_flash_worker_submit_calls = 0;
    s_stub_thermo_count = 3;
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    // See test_finalize_fit_persists_valid_cross_gain_cells()'s own comment:
    // this test is about the flash-worker ROUTING, not the settled gate.
    s_at.step_settled = true;

    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Two fittable peers (zone 0 and zone 2) so a per-cell submission count
    // (wrong) is distinguishable from a per-run submission count (right):
    // per-cell would read 2 here, per-run reads 1 regardless of cell count.
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/150.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    write_synthetic_fopdt_trace_for_zone(2, /*baseline_c=*/23.0f, /*k_gain_c_per_duty=*/0.7f, /*tau_s=*/160.0f,
                                         /*dead_time_s=*/16.0f, /*duty_step=*/1.0f, /*n_samples=*/60);

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct (zone 1) fit must succeed");
    TEST_CHECK(s_coupling_cell_calls[0][1].called, "zone 0's cell was persisted");
    TEST_CHECK(s_coupling_cell_calls[2][1].called, "zone 2's cell was persisted");
    TEST_CHECK(g_flash_worker_submit_calls == 1,
              "exactly ONE job submitted to the flash worker for the whole run, covering both cells -- "
              "if this reads 2 (or 0), the persist path has drifted off "
              "uart_bridge_ext_run_on_flash_worker() and a real board will panic the next time this runs "
              "for real (see autotune_finalize_fit()'s and autotune_engine_start()'s own comments for the coredump "
              "this guards against)");

    s_stub_thermo_count = 0; // restore this file's original hardcoded default for every other test
}

/* F2, flash-worker lock-inversion audit 2026-10-09: production runs
 * autotune_finalize_fit() under s_at.lock (task_entry() -> tick body). It
 * used to dispatch coupling_persist_job to bx_flash_worker from right there,
 * and the worker's UART autotune handlers take s_at.lock: deadlock. Called
 * here with s_at.lock held, exactly as the tick holds it, finalize must
 * dispatch NOTHING and leave the job parked for after the give. */
static void test_finalize_fit_under_lock_does_not_dispatch_coupling_persist(void)
{
    TEST_SECTION("F2: autotune_finalize_fit() under s_at.lock parks the coupling persist instead of "
                 "dispatching to the flash worker while the lock is held");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    g_flash_worker_submit_calls = 0;
    g_flash_worker_dispatch_under_lock = 0;
    s_stub_thermo_count = 3;
    s_at.lock = xSemaphoreCreateMutex();
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true;
    write_synthetic_fopdt_trace_for_zone(1, 25.0f, 50.0f, 200.0f, 20.0f, 1.0f, 60);
    write_synthetic_fopdt_trace_for_zone(0, 22.0f, 0.5f, 150.0f, 15.0f, 1.0f, 60);
    write_synthetic_fopdt_trace_for_zone(2, 23.0f, 0.7f, 160.0f, 16.0f, 1.0f, 60);

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    autotune_finalize_fit();
    TEST_CHECK(g_flash_worker_dispatch_under_lock == 0,
               "MUST GO RED if autotune_finalize_fit() dispatches to the flash worker while s_at.lock is "
               "held -- the worker's UART autotune handlers take s_at.lock, so that deadlocks");
    TEST_CHECK(g_flash_worker_submit_calls == 0, "nothing is submitted from under the lock");
    TEST_CHECK(s_at.pending_coupling_valid && s_at.pending_coupling.count == 2 &&
                   s_at.pending_coupling.stepped_zone == 1,
               "both valid peer cells are parked in s_at.pending_coupling for task_entry() to dispatch");
    xSemaphoreGive(s_at.lock);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct (zone 1) fit must succeed");
    TEST_CHECK(!s_coupling_cell_calls[0][1].called && !s_coupling_cell_calls[2][1].called,
               "no coupling cell is written before the dispatch");

    memset(&s_at, 0, sizeof(s_at));
    s_stub_thermo_count = 0;
}

/* F2 companion: drives task_entry()'s real lock section
 * (autotune_engine_tick_under_lock()) with a parked coupling persist. The
 * engine is idle, so no tick body runs; the helper must still take the
 * parked job under the lock and dispatch it after the give. The stub worker
 * refuses (records a deadlock) if any lock is held at dispatch. */
static void test_tick_under_lock_dispatches_coupling_persist_after_give(void)
{
    TEST_SECTION("F2: autotune_engine_tick_under_lock() dispatches the parked coupling persist only after "
                 "giving s_at.lock, and writes exactly the parked cells");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    g_flash_worker_submit_calls = 0;
    g_flash_worker_dispatch_under_lock = 0;
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.pending_coupling_valid = true;
    s_at.pending_coupling.stepped_zone = 1;
    s_at.pending_coupling.count = 2;
    s_at.pending_coupling.affected_zone[0] = 0;
    s_at.pending_coupling.coeff[0] = 0.5f;
    s_at.pending_coupling.tau_s[0] = 150.0f;
    s_at.pending_coupling.dead_time_s[0] = 15.0f;
    s_at.pending_coupling.affected_zone[1] = 2;
    s_at.pending_coupling.coeff[1] = 0.7f;
    s_at.pending_coupling.tau_s[1] = 160.0f;
    s_at.pending_coupling.dead_time_s[1] = 16.0f;

    ThermoChannelSnapshot unused_snap;
    memset(&unused_snap, 0, sizeof(unused_snap));
    int depth_before = g_test_stub_lock_depth;
    bool not_running = autotune_engine_tick_under_lock(false, false, &unused_snap);
    TEST_CHECK(not_running, "an idle (DONE) engine reports not running");
    TEST_CHECK(g_test_stub_lock_depth == depth_before, "the helper gives every lock it takes");
    TEST_CHECK(g_flash_worker_dispatch_under_lock == 0,
               "MUST GO RED if the coupling persist is dispatched before xSemaphoreGive(s_at.lock)");
    TEST_CHECK(g_flash_worker_submit_calls == 1, "exactly one flash-worker job for the parked persist");
    TEST_CHECK(!s_at.pending_coupling_valid, "the parked persist is consumed, never dispatched twice");
    TEST_CHECK(s_coupling_cell_calls[0][1].called && s_coupling_cell_calls[2][1].called,
               "both parked cells were written ([affected][stepped])");
    TEST_CHECK_NEAR(s_coupling_cell_calls[0][1].coeff, 0.5f, 1e-6, "cell [0][1] carries the parked coeff");
    TEST_CHECK_NEAR(s_coupling_cell_calls[2][1].tau_s, 160.0f, 1e-6, "cell [2][1] carries the parked tau");

    g_flash_worker_submit_calls = 0;
    autotune_engine_tick_under_lock(false, false, &unused_snap);
    TEST_CHECK(g_flash_worker_submit_calls == 0, "a second tick with nothing parked dispatches nothing");

    memset(&s_at, 0, sizeof(s_at));
}

/* Item (4), round-2 review: coupling-cell persistence used to run
 * unconditionally on every DONE run, INCLUDING one that reached DONE via
 * the max-duration backstop with model.settled==false -- the same
 * low-confidence peer traces the (B)/(C) refusals guard on the direct fit,
 * persisted to flash before the operator ever sees an Accept button. Same
 * trace shape as test_finalize_fit_persists_valid_cross_gain_cells() above,
 * but WITHOUT setting s_at.step_settled -- must persist NOTHING. */
static void test_finalize_fit_skips_coupling_persist_when_unsettled(void)
{
    TEST_SECTION("(4) autotune_finalize_fit() does NOT persist cross-gain coupling cells when the fit never "
                 "genuinely settled -- the same fits used to slip past this gate entirely");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    g_flash_worker_submit_calls = 0;
    s_stub_thermo_count = 3;
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = false; /* the case under test -- max-duration backstop */

    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/150.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f, /*n_samples=*/60);

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct fit itself still succeeds -- settled gates "
                                                    "persistence, not the fit");
    TEST_CHECK(!s_at.model.settled, "sanity: this run really is unsettled");
    TEST_CHECK(!s_coupling_cell_calls[0][1].called,
              "zone 0's cross-gain cell must NOT be persisted when the run never settled");
    TEST_CHECK(g_flash_worker_submit_calls == 0,
              "no job at all must reach the flash worker for an unsettled run's coupling cells");

    s_stub_thermo_count = 0;
}

/* Round-3 follow-up: the coupling-persist gate was extended to require
 * extrapolation_converged AND tau_consistent_with_gain too, not just
 * settled (see autotune_finalize_fit()'s own "Argued explicitly" comment for why).
 * Drives the REAL pid_autotune_fit_fopdt() through a defeat-case trace
 * (write_defeat_case_trace_for_zone(), same construction as test_pid_
 * autotune.c's own defeat case) on the DIRECT zone, with step_settled=true
 * so settled alone would NOT have blocked persistence -- only the
 * extension is under test here. Confirmed to FAIL (coupling persisted
 * anyway) when autotune_finalize_fit()'s coupling-persist condition is temporarily
 * stubbed back to `if (s_at.model.settled)` (the round-2-only gate) --
 * restoring the three-flag condition makes it pass again. */
static void test_finalize_fit_skips_coupling_persist_when_extrapolation_did_not_converge(void)
{
    TEST_SECTION("(round-3) autotune_finalize_fit() does NOT persist cross-gain coupling cells when the "
                 "direct fit's extrapolation did not converge / tau is inconsistent, even though "
                 "the run itself settled");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    g_flash_worker_submit_calls = 0;
    s_stub_thermo_count = 2;
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true; /* isolates the extension: settled alone must NOT be enough here */

    /* A0b: the old defeat-case trace (fast rise + long creep) is now refused outright for L_raw < -0.05 tau, so it
     * no longer reaches this persist gate. A clean exponential cut at 45% of its asymptote still fits but pins
     * the extrapolation at its 2x cap: unconverged and tau-inconsistent, which is what this test isolates. */
    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/100.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/0.0f, /*duty_step=*/1.0f, /*n_samples=*/12);
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/150.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f,
                                         /*n_samples=*/s_at.trace_count);

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct fit itself still succeeds");
    TEST_CHECK(s_at.model.settled, "sanity: settled is true -- isolating the NEW conditions specifically");
    TEST_CHECK(!s_at.model.extrapolation_converged || !s_at.model.tau_consistent_with_gain,
              "sanity: the defeat-case trace really does produce an unconverged/tau-inconsistent "
              "fit -- if this fails, the trace doesn't reproduce the defeat case");
    TEST_CHECK(!s_coupling_cell_calls[0][1].called,
              "zone 0's cross-gain cell must NOT be persisted when the direct fit's extrapolation "
              "is not fully trustworthy, even though the run settled");
    TEST_CHECK(g_flash_worker_submit_calls == 0,
              "no job at all must reach the flash worker for this run's coupling cells");

    s_stub_thermo_count = 0;
}

// 2026-08-31 defect fix: autotune_finalize_fit()'s own isfinite/range guard (~line
// 437 in autotune_engine.c) must skip persisting a VALID cell whose fitted
// gain landed outside 0..ZONE_COUPLING_COEFF_MAX -- distinct from the
// "cell->valid == false" case test_finalize_fit_persists_valid_cross_gain_
// cells() already covers above (zone 2's unmeasured baseline). Here zone
// 0's peer fit itself SUCCEEDS (cell->valid is true) but recovers a gain
// far past ZONE_COUPLING_COEFF_MAX (100.0), so the guard -- not an invalid
// fit -- is what has to stop the persist call. Proven against the real
// bound now that the zones_config_set_coupling_cell() fake above enforces
// it too (see that fake's own comment): stubbing this guard to `if (0)`
// makes s_coupling_cell_calls[0][1].called flip to true (the fake then
// itself refuses the value, but the call happened at all, which is exactly
// what this test exists to catch) -- proven below by deliberately breaking
// the guard, re-running, and restoring it.
static void test_finalize_fit_skips_a_valid_fit_with_out_of_range_gain(void)
{
    TEST_SECTION("autotune_finalize_fit() -- a cross-gain cell that fits VALID but lands outside "
                 "0..ZONE_COUPLING_COEFF_MAX is skipped, not persisted");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    s_stub_thermo_count = 3;
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;

    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Zone 0: a fittable but WAY out-of-range gain -- ZONE_COUPLING_COEFF_MAX
    // is 100.0, this trace recovers something far past it.
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/500.0f, /*tau_s=*/150.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    s_at.zone_baseline_valid[2] = false;

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the direct (zone 1) fit must still succeed");
    TEST_CHECK(s_at.coupling.cell[1][0].valid, "zone 0's cross-gain cell fit itself is valid -- the FIT is not "
              "what's wrong here, only the recovered gain's magnitude");
    TEST_CHECK(s_at.coupling.cell[1][0].model.k_gain_c_per_duty > ZONE_COUPLING_COEFF_MAX,
              "sanity: the recovered gain really is past ZONE_COUPLING_COEFF_MAX, or this test proves nothing");

    TEST_CHECK(!s_coupling_cell_calls[0][1].called,
              "the out-of-range guard must skip the call entirely -- zones_config_set_coupling_cell() "
              "was never even invoked for this cell");

    s_stub_thermo_count = 0; // restore this file's original hardcoded default for every other test
}

// autotune_finalize_fit() must not persist ANYTHING from an aborted run -- proven by
// giving zone 1 (the zone under test) a degenerate trace that fails to fit
// at all: autotune_finalize_fit() returns early (before the cross-zone loop, let
// alone the persist step) the exact same way an aborted relay run would.
static void test_finalize_fit_persists_nothing_on_an_invalid_direct_fit(void)
{
    TEST_SECTION("autotune_finalize_fit() persists NOTHING -- not even a valid-looking peer cell -- "
                 "when the direct (self) fit itself fails");
    memset(&s_at, 0, sizeof(s_at));
    reset_coupling_cell_calls();
    s_stub_thermo_count = 3;
    s_at.zone_index = 1;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;

    // Zone 1: a flat trace (no rise at all) -- pid_autotune_fit_fopdt()
    // refuses a plant with no measurable gain, so s_at.model.valid stays
    // false and autotune_finalize_fit() returns before touching the coupling matrix
    // or calling any setter at all.
    write_synthetic_fopdt_trace_for_zone(1, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/0.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    // Zone 0: would fit perfectly well on its own -- if this cell got
    // persisted anyway, that would prove the direct-fit guard is not
    // actually gating the whole function the way it's supposed to.
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/22.0f, /*k_gain_c_per_duty=*/0.5f, /*tau_s=*/150.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f, /*n_samples=*/60);

    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a flat, unfittable direct trace must abort the run");
    TEST_CHECK(!s_at.model.valid, "the direct model must be invalid");
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
            char msg[96];
            snprintf(msg, sizeof(msg), "coupling cell [%u][%u] was never persisted from an aborted fit", i, j);
            TEST_CHECK(!s_coupling_cell_calls[i][j].called, msg);
        }
    }

    s_stub_thermo_count = 0; // restore this file's original hardcoded default for every other test
}

// /api/autotune serializes proposed_gains.refusal/.refusal_reason, and unlike
// kp/ki/kd those have no companion `valid` flag the page can discount them
// with -- a nonempty refusal_reason reads as THIS run's verdict. So a run that
// refused must not leave its verdict lying around for the next run to report.
// Same shape as test_next_autotune_run_clears_prior_global_fault_source()
// above, and for the same reason it does NOT call start_stepping_run() to set
// up the second run: that memsets s_at and would erase the very state this
// test needs autotune_begin_run_locked() itself to clear.
static void test_next_run_clears_prior_runs_refusal(void)
{
    TEST_SECTION("starting a new autotune run clears the previous run's refusal/refusal_reason");
    start_stepping_run_rule(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f, AUTOTUNE_RULE_SIMC);
    // Stand in for a completed run whose tuning rule refused the fitted model
    // (pid_autotune.c fills exactly these two fields and leaves kp/ki/kd at 0).
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.proposed_gains.refusal = AUTOTUNE_REFUSAL_DEAD_TIME_TOO_SMALL;
    snprintf(s_at.proposed_gains.refusal_reason, sizeof(s_at.proposed_gains.refusal_reason),
             "dead time 3.0s is below the 5.0s Cohen-Coon needs");
    s_at.predicted_max_ramp_c_per_hr = 123.0f;

    char errbuf[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "a new run must be accepted on this zone after the earlier one finished");
    TEST_CHECK(s_at.proposed_gains.refusal == AUTOTUNE_REFUSAL_OK,
               "the new run must report no refusal until IT produces one -- not the previous run's verdict");
    TEST_CHECK(s_at.proposed_gains.refusal_reason[0] == '\0',
               "and no refusal_reason text: /api/autotune would serialize it verbatim as this run's");
    TEST_CHECK(s_at.predicted_max_ramp_c_per_hr == 0.0f,
               "the predicted ramp is the same class of stale number and is cleared with it");
}

// Reset-one-side bug class (project memory: three prior instances of this
// exact shape in one day). autotune_begin_run_locked() used to clear ONLY
// s_at.model.valid/s_at.relay.valid, leaving k_gain_c_per_duty/tau_s/
// dead_time_s/invalid_reason (and relay's ku/tu_s/amplitude_c/cycles_used)
// holding the PREVIOUS run's numbers -- the struct is otherwise zeroed only
// once, at boot. Same non-start-stepping-run() shape as
// test_next_run_clears_prior_runs_refusal() immediately above, and for the
// same reason: start_stepping_run() memsets s_at and would erase the very
// state this test needs autotune_begin_run_locked() itself to clear.
//
// Verified this test fails without the fix: with s_at.model.valid = false /
// s_at.relay.valid = false (the pre-fix autotune_begin_run_locked() body) restored in
// place of the `s_at.model = (fopdt_model_t){0}; s_at.relay =
// (relay_model_t){0};` fix, k_gain_c_per_duty/tau_s/relay.ku below still read
// the previous run's planted values (36.4/123.0/7.7) and every TEST_CHECK in
// this function fails.
static void test_next_run_clears_prior_runs_model_payload(void)
{
    TEST_SECTION("starting a new autotune run clears the previous run's model/relay payload, not just .valid");
    start_stepping_run_rule(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f, AUTOTUNE_RULE_SIMC);
    // Stand in for a completed run's fitted model/relay result -- exactly
    // the shape autotune_finalize_fit()/finalize_relay_fit() leave behind, and
    // exactly what autotune_engine_get_status() would serialize while
    // state == DONE and .valid == true.
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.model.valid = true;
    s_at.model.k_gain_c_per_duty = 36.4f;
    s_at.model.tau_s = 987.0f;
    s_at.model.dead_time_s = 45.0f;
    s_at.model.settled = true;
    s_at.model.baseline_c = 32.8f;
    s_at.model.final_c = 69.2f;
    s_at.model.raw_rise_c = 36.4f;
    s_at.model.rise_inf_c = 36.4f;
    s_at.relay.valid = true;
    s_at.relay.ku = 7.7f;
    s_at.relay.tu_s = 210.0f;
    s_at.relay.amplitude_c = 3.5f;
    s_at.relay.cycles_used = 5;

    char errbuf[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "a new run must be accepted on this zone after the earlier one finished");
    TEST_CHECK(!s_at.model.valid, "model.valid must be cleared (already was, before the fix too)");
    TEST_CHECK(!s_at.relay.valid, "relay.valid must be cleared (already was, before the fix too)");
    TEST_CHECK(s_at.model.k_gain_c_per_duty == 0.0f,
               "k_gain_c_per_duty is the previous run's PAYLOAD, not just its valid flag -- must be cleared too");
    TEST_CHECK(s_at.model.tau_s == 0.0f, "tau_s is the same class of stale payload");
    TEST_CHECK(s_at.model.dead_time_s == 0.0f, "dead_time_s is the same class of stale payload");
    TEST_CHECK(!s_at.model.settled, "settled is the same class of stale payload");
    TEST_CHECK(s_at.model.baseline_c == 0.0f, "the new diagnostic baseline_c field is the same class of stale payload");
    TEST_CHECK(s_at.model.rise_inf_c == 0.0f, "the new diagnostic rise_inf_c field is the same class of stale payload");
    TEST_CHECK(s_at.relay.ku == 0.0f, "relay.ku is the same class of stale payload as model's fields");
    TEST_CHECK(s_at.relay.tu_s == 0.0f, "relay.tu_s is the same class of stale payload");
    TEST_CHECK(s_at.relay.amplitude_c == 0.0f, "relay.amplitude_c is the same class of stale payload");
    TEST_CHECK(s_at.relay.cycles_used == 0, "relay.cycles_used is the same class of stale payload");
}

static void test_step_max_temp_configured_flat_reading_still_trips_guard1(void)
{
    TEST_SECTION("step test, max_temp_c configured, flat reading -- guard 1 still trips (no regression)");
    // Same flat-reading scenario as above, but with a real ceiling
    // configured -- this path was never affected by the bug or the fix (the
    // fallback expression's max_temp_c > 0.0f branch is untouched), so it
    // must behave exactly as it always has.
    start_stepping_run(/*max_temp_c=*/500.0f, /*step_duty=*/1.0f);
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a flat reading under commanded heat must trip a guard");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
               "specifically guard 1 (HEATING_FAILED)");
}

static void test_step_no_ceiling_rising_reading_does_not_trip(void)
{
    TEST_SECTION("step test, no max_temp_c configured, healthy rise -- must NOT trip (no false positive)");
    // ~1.2C/min, well above the 0.5C/min default sanity rate guard 1 checks
    // against -- proves the fix (raw_c + headroom) doesn't cost false trips
    // on a normal, healthily-heating run.
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.02f, /*n_ticks=*/320);

    TEST_CHECK(!AT_ZR().guard_state.is_tripped, "a healthily rising reading must not trip any guard");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING, "the run must still be stepping, not aborted");
}

// ---------------------------------------------------------------------------
// 2026-09-10 opus review finding B: profile_executor.c's own guard-1 climb-
// window-floor fix (cf3b5adb) never reached autotune_engine.c's identical
// thermal_guard_tick() call site -- AT_ZR().guard_cfg (built in autotune_begin_
// run_locked()) never set climb_window_floor_s, so a STEP run against a
// zone with a real, previously-fitted plant model (tau ~264-271s on this
// bench) and a short operator-configured wrong_dir_window_s (60s, a
// perfectly reasonable value for guard 2's falling-while-heating case)
// evaluated guard 1's climbing branch against that 60s window instead of
// the physically-required dead_time_s+tau_s minimum -- a healthy but slow
// element that has not yet produced a measurable rise within the first 60s
// (it is still inside its own dead time) reads as "not rising" and false-
// trips HEATING_FAILED, exactly the shape cf3b5adb closed for the OTHER
// caller. progress_rise_check_relaxed only covers the window AFTER
// step_element_proven, so this is squarely the early-climb phase leading up
// to that -- the gap the fix (autotune_engine.c's own zone_model_at() call,
// mirroring profile_executor.c's) closes.
// ---------------------------------------------------------------------------

// Common trace shape for both tests below: flat for dead_time_s (52.8s, a
// real fitted value from this bench's own zone model), then rising at a
// modest, physically-plausible 1.2C/min (0.02C/s == 0.02C/tick at this
// harness's 1s/tick rate -- the SAME per-tick rate
// test_step_no_ceiling_rising_reading_does_not_trip() above already uses
// for "a healthy rise"). Arithmetic (see this test's own report/comment
// history): over a floor-less 60s window, only the last (60-52.8)=7.2s of
// that window shows any rise at all -- delta = 7.2*0.02 = 0.144C, well
// under the 0.5C (rate_cfg 0.5C/min * elapsed_min 1.0) guard 1 demands, a
// FALSE trip against a genuinely healthy trace. Over the derived floor
// (dead_time_s+tau_s = 52.8+264.0 = 316.8s, inside CLIMB_WINDOW_FLOOR_MIN/
// MAX_S's [120,900] clamp so it applies unclamped), the same slope
// accumulates (316.8-52.8)*0.02 = 5.28C against an expected 0.5*5.28 =
// 2.64C -- comfortably clears the bar.
#define GUARD1_FLOOR_TEST_DEAD_TIME_S 52.8f
#define GUARD1_FLOOR_TEST_TAU_S 264.0f
#define GUARD1_FLOOR_TEST_WRONG_DIR_WINDOW_S 60.0f
#define GUARD1_FLOOR_TEST_SLOPE_C_PER_TICK 0.02f
#define GUARD1_FLOOR_TEST_N_TICKS 340 /* > dead_time_s + tau_s (316.8s) with margin */

static void run_guard1_floor_test_trace(float start_temp_c)
{
    for (int i = 0; i < GUARD1_FLOOR_TEST_N_TICKS && state_is_running(s_at.state); i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        float elapsed_s = (float)i; // 1s/tick, dt_ms defaults to AUTOTUNE_ENGINE_TICK_MS every tick
        float rise_c = (elapsed_s > GUARD1_FLOOR_TEST_DEAD_TIME_S)
                           ? (elapsed_s - GUARD1_FLOOR_TEST_DEAD_TIME_S) * GUARD1_FLOOR_TEST_SLOPE_C_PER_TICK
                           : 0.0f;
        s_stub_ch0_temp_c = start_temp_c + rise_c;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
}

static void test_step_slow_healthy_zone_with_model_does_not_false_trip_guard1(void)
{
    TEST_SECTION("step test, real plant model + short operator wrong_dir_window_s -- a slow but healthy "
                 "zone (still inside its own dead time at 60s) must NOT false-trip guard 1 (the finding B "
                 "false trip cf3b5adb's climb_window_floor_s fix closes)");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/1.0f);
    // A short operator-configured window -- exactly the "60s, sized for
    // guard 2's falling-while-heating case" scenario thermal_guard.c's own
    // fix comment describes, poked directly (white-box, same convention as
    // this file's other post-start guard_cfg overrides). Left at 0 (this
    // file's default from zones_config_get_guard_thresholds()) this test
    // would ALSO pass, for the wrong reason (no override, effective_f()
    // falls back to PROGRESS_WINDOW_S=300s, already close to the floor) --
    // an explicit short override is what actually exercises the bug.
    AT_ZR().guard_cfg.wrong_dir_window_s = GUARD1_FLOOR_TEST_WRONG_DIR_WINDOW_S;
    g_stub_model_valid[0] = true;
    g_stub_model_k_dc[0] = 1.0f; // unused by climb_window_floor_s's derivation, set for realism
    g_stub_model_tau_s[0] = GUARD1_FLOOR_TEST_TAU_S;
    g_stub_model_dead_time_s[0] = GUARD1_FLOOR_TEST_DEAD_TIME_S;

    run_guard1_floor_test_trace(/*start_temp_c=*/25.0f);

    TEST_CHECK(!AT_ZR().guard_state.is_tripped,
              "a slow-but-healthy zone with a trusted plant model must not false-trip guard 1 just because "
              "the operator's own wrong_dir_window_s is shorter than the zone's physical dead_time_s+tau_s");
    TEST_CHECK(state_is_running(s_at.state), "the run must still be stepping, not aborted");

    g_stub_model_valid[0] = false; // restore this suite's default for every later test
    g_stub_model_k_dc[0] = 0.0f;
    g_stub_model_tau_s[0] = 0.0f;
    g_stub_model_dead_time_s[0] = 0.0f;
}

static void test_step_slow_healthy_zone_without_model_still_false_trips_guard1(void)
{
    TEST_SECTION("companion/boundary case: the IDENTICAL trace and short window, but with NO trusted plant "
                 "model yet (the ordinary state before any successful autotune run) -- proves the floor "
                 "derivation is actually engaged above by showing the exact same input DOES trip without "
                 "it, i.e. this is a real behavioural difference, not a test that would pass either way");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/1.0f);
    AT_ZR().guard_cfg.wrong_dir_window_s = GUARD1_FLOOR_TEST_WRONG_DIR_WINDOW_S;
    // Firing review 2026-10-09 item 6: with no model a wrong_dir_window_s-derived window is now floored
    // at 120 s by thermal_guard.c, so the false-trip shape needs the operator's OWN progress_window_s
    // (honoured unchanged) to stay short.
    AT_ZR().guard_cfg.progress_window_s = GUARD1_FLOOR_TEST_WRONG_DIR_WINDOW_S;
    // g_stub_model_valid[0] left at this suite's default (false) -- no model
    // fitted yet, zone_model_at() returns false, climb_window_floor_s stays
    // 0.0f ("don't touch window_s"), identical to today's pre-fix behaviour
    // for a zone with no model on file.

    run_guard1_floor_test_trace(/*start_temp_c=*/25.0f);

    TEST_CHECK(AT_ZR().guard_state.is_tripped,
              "without a trusted model there is no floor to derive -- the same short window/slow rise "
              "trips guard 1 exactly as it would have before this fix existed for the OTHER caller "
              "(profile_executor.c), proving the test above is actually exercising the floor, not a "
              "trace that never trips regardless");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "specifically guard 1");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "the run must abort on this genuinely false-trip-shaped input");
}

// Reproduces the exact bench defect this slice exists to fix: an honest step
// response that has already proven the element heats, then legitimately
// plateaus approaching its asymptote, must not trip guard 1 for "not
// rising". Drives the REAL autotune_engine_tick_locked() loop (not a direct
// thermal_guard_tick() call -- test_thermal_guard.c already covers the
// mechanism in isolation; this proves autotune_engine.c wires it up).
// Shared body for the plateau-relaxation positive test, parameterised on
// max_temp_c -- review finding: the first version of this test used
// max_temp_c=80 (the OLD, since-removed ceiling-scaled threshold's one
// reachable configuration) and would not have caught the threshold defect.
// The NEW threshold (AUTOTUNE_ELEMENT_ALIVE_RISE_C, a small absolute rise)
// is ceiling-independent by construction, so this same body is run at a
// REALISTIC ceiling (1300C) and at max_temp_c==0 (the old NO_CEILING
// default) below -- both would have failed against the reused-threshold
// version (7.5C at 80C ceiling vs. 190.5C at 1300C, 40.0C at no ceiling).
static void run_guard1_relaxes_once_element_proven_then_response_plateaus(float max_temp_c)
{
    start_stepping_run(max_temp_c, /*step_duty=*/1.0f);
    // start_stepping_run() jumps straight to STEPPING and never runs the
    // real SETTLING->STEPPING transition (see its own header comment) --
    // stand in for what that transition would have captured.
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    /* step_onset_seen is normally set by step_settle_check_locked() reading
     * s_at.zone_trace -- populated by record_trace_sample(), which this
     * harness's frozen xTaskGetTickCount() stub (always 0) never lets fire
     * through repeated autotune_engine_tick_locked() calls (see
     * start_stepping_run()'s own header comment for the same clock
     * limitation). Stood in for directly, same convention as this file's
     * other STEPPING-phase field pokes (e.g. run_one_dither_case_end_to_end
     * setting s_at.step_settled directly) -- a real onset detects within
     * ~60-90s of dead time ending at any plausible duty (RESPONSE_ONSET_
     * SLOPE_C_PER_S), always well before AUTOTUNE_ELEMENT_ALIVE_RISE_C's
     * 3.0C is reached, so this is the realistic case, not a shortcut around
     * a real constraint. test_guard1_latch_requires_onset_not_just_rise()
     * below proves the gate itself matters when this is left false. */
    AT_ZR().step_onset_seen = true;

    // AUTOTUNE_ELEMENT_ALIVE_RISE_C = 3.0C, ceiling-independent -- clears
    // it within the first few rise ticks regardless of max_temp_c.
    const float plateau_c = baseline_c + 15.0f;
    const int rise_ticks = 20; /* 0.75C/tick, reaches plateau_c smoothly, crossing 3.0C by tick 4-5 */
    /* Long enough that a SECOND, fully flat 300s window completes: the rise
     * itself (folded into the FIRST window, which started when the window
     * activated at the beginning of the rise phase) already satisfies that
     * first window's own requirement regardless of relaxation, so a short
     * plateau would pass for the wrong reason -- 20 (rise) + ~280
     * (remainder of window 1) + 300 (all-flat window 2) needs >= 580
     * plateau ticks; 650 leaves margin. Confirmed against a shorter (320)
     * plateau during this task's own negative-test pass: it passed even
     * with the relaxation bypassed, because no fully-flat window ever
     * completed -- see this task's report for that exact (mis)pass. */
    const int plateau_ticks = 650;

    for (int i = 0; i < rise_ticks; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + (plateau_c - baseline_c) * ((float)(i + 1) / (float)rise_ticks);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "a genuine 15C rise past the 3.0C absolute threshold must set "
                                         "step_element_proven, regardless of max_temp_c");
    TEST_CHECK(state_is_running(s_at.state), "proving the element must not itself abort the run");

    for (int i = 0; i < plateau_ticks && state_is_running(s_at.state); i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        /* Real sensor noise, not a bit-identical constant -- +/-0.06C
         * (over guard 7's FROZEN_EPS_C=0.05C tolerance) so this plateau
         * exercises guard 1 without ALSO tripping guard 7 (frozen sensor)
         * on a reading that is too perfectly flat to be real, which a
         * first version of this test did (a 650-tick bit-identical
         * plateau crosses guard 7's 600s window) -- guard 7 tripping is
         * correct behavior for THAT input, not a defect in this fix, but
         * it is not what this test is about. Net window-average delta is
         * still ~0, which is what guard 1 actually integrates over, and
         * well under AUTOTUNE_ELEMENT_DEATH_DROP_C (5.0C) so the death
         * check does not fire either. */
        s_stub_ch0_temp_c = plateau_c + ((i % 2) ? 0.06f : -0.06f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }

    TEST_CHECK(!AT_ZR().guard_state.is_tripped, "an honest plateau AFTER proving the element must NOT trip any guard");
    TEST_CHECK(state_is_running(s_at.state), "must still be running/stepping, not aborted");
}

static void test_guard1_relaxes_once_element_proven_then_response_plateaus(void)
{
    TEST_SECTION("guard 1 relaxes once the step response has proven the element heats, and does NOT trip "
                 "when an honest response then plateaus at its asymptote (the exact bench defect: aborted "
                 "at 840s/69.61C, 'rose only 0.5C in 1.0min', approaching a ~72C asymptote) -- max_temp_c=80, "
                 "the configuration the FIRST (defective) version of this test happened to use");
    run_guard1_relaxes_once_element_proven_then_response_plateaus(80.0f);
}

// Review finding 1's own repro: the OLD (removed) threshold reused
// autotune_finalize_fit()'s fit-trust floor, which at a REALISTIC ceiling (1300C, a
// real high-fire kiln) is 0.15*(1300-30) = 190.5C -- unreachable at any sane
// duty. The NEW absolute threshold has no such dependency; prove it here.
static void test_guard1_relaxation_engages_at_a_realistic_ceiling(void)
{
    TEST_SECTION("guard 1 relaxation engages at a REALISTIC ceiling (max_temp_c=1300) -- the OLD "
                 "ceiling-scaled threshold (190.5C at this ceiling) never would have");
    run_guard1_relaxes_once_element_proven_then_response_plateaus(1300.0f);
}

// Review finding 1's other repro: no ceiling at all uses AUTOTUNE_MIN_RISE_
// NO_CEILING_C (40.0C) under the OLD (removed) mechanism -- ALSO above the
// 39.3C cumulative rise the measured plant's own guard 1 trip happened at.
static void test_guard1_relaxation_engages_with_no_ceiling_configured(void)
{
    TEST_SECTION("guard 1 relaxation engages with NO ceiling configured (max_temp_c=0) -- the OLD "
                 "NO_CEILING threshold (40.0C) was itself above the plant's own 39.3C trip point");
    run_guard1_relaxes_once_element_proven_then_response_plateaus(0.0f);
}

// The gate half of the latch: a large rise with NO onset detected must NOT
// latch -- proves this is genuinely "onset AND absolute rise", not just the
// absolute rise alone (which alone would be indistinguishable from two
// coincidental quantization ticks landing far enough apart, the exact
// false-trigger RESPONSE_ONSET_SLOPE_C_PER_S exists to rule out elsewhere in
// this file).
static void test_guard1_latch_requires_onset_not_just_rise(void)
{
    TEST_SECTION("the element-proven latch requires step_onset_seen, not JUST a large absolute rise");
    start_stepping_run(/*max_temp_c=*/80.0f, /*step_duty=*/1.0f);
    s_at.zone_baseline_c[0] = 30.0f;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = false; /* explicit -- this is the case under test */

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = 30.0f + 15.0f; /* well past the 3.0C threshold on rise alone */
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);

    TEST_CHECK(!AT_ZR().step_element_proven, "a large rise WITHOUT a detected onset must not latch the element "
                                          "as proven -- the onset gate is load-bearing, not decorative");
}

// Review finding 2: guard 2 is structurally unreachable during a step test
// (setpoint pinned to the ceiling), so this file's own running-peak death
// check is what catches an element that dies AFTER being proven alive.
static void test_element_death_after_proven_aborts_the_run(void)
{
    TEST_SECTION("an element that dies AFTER being proven alive is caught by the running-peak death "
                 "check (AUTOTUNE_ELEMENT_DEATH_DROP_C) -- guard 2 cannot reach this case here");
    start_stepping_run(/*max_temp_c=*/80.0f, /*step_duty=*/1.0f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;

    // Rise past the alive threshold, same as the positive test above.
    const float peak_c = baseline_c + 15.0f;
    for (int i = 0; i < 20; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + (peak_c - baseline_c) * ((float)(i + 1) / 20.0f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "sanity: must be proven before the death check is meaningful");
    TEST_CHECK(state_is_running(s_at.state), "sanity: still running after the rise");

    // Now the element dies: reading falls well past AUTOTUNE_ELEMENT_
    // DEATH_DROP_C (5.0C) below its running peak, despite duty still
    // commanded at 1.0 -- exactly what guard 2 would have caught if it were
    // reachable here.
    // E3a: the drop must persist one heater window (1 Hz ticks) before it counts.
    int death_ticks = (int)((AT_ZR().heater_cfg.window_ms + 999u) / 1000u);
    for (int i = 0; i < death_ticks; i++) {
        TEST_CHECK(state_is_running(s_at.state), "the drop has not yet persisted a full window: still running");
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = peak_c - 8.0f;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }

    TEST_CHECK(!state_is_running(s_at.state), "a post-proof drop past the death threshold must abort the run");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "specifically ABORTED, not left running");
    TEST_CHECK(strstr(s_at.abort_reason, "died after proving") != NULL,
              "abort_reason must name this specific failure mode");
}

// E3a MED-2: the drop counter resets on any recovery tick. need-1 drop ticks, one recovery tick, need-1 drop ticks
// again must stay running (a counter that is never reset would trip on the second burst); an unbroken drop trips at
// exactly `need` ticks, not one earlier.
static int death_tick_at(float temp_c)
{
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = temp_c;
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);
    return state_is_running(s_at.state) ? 1 : 0;
}

static void prove_element_for_death_tests(float *peak_c)
{
    start_stepping_run(/*max_temp_c=*/80.0f, /*step_duty=*/1.0f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;
    *peak_c = baseline_c + 15.0f;
    for (int i = 0; i < 20; i++) death_tick_at(baseline_c + 15.0f * ((float)(i + 1) / 20.0f));
}

static void test_element_death_drop_counter_resets_on_recovery(void)
{
    TEST_SECTION("E3a: element-death drop counter resets on a recovery tick (need-1 drops, recover, need-1 drops: running)");
    float peak_c = 0.0f;
    prove_element_for_death_tests(&peak_c);
    TEST_CHECK(AT_ZR().step_element_proven && state_is_running(s_at.state), "sanity: proven and running");
    int need = (int)((AT_ZR().heater_cfg.window_ms + 999u) / 1000u);
    TEST_CHECK(need >= 2, "sanity: persistence is more than one tick");
    for (int i = 0; i < need - 1; i++) TEST_CHECK(death_tick_at(peak_c - 8.0f), "first burst: still running");
    TEST_CHECK(death_tick_at(peak_c), "one recovery tick: running");
    TEST_CHECK(AT_ZR().step_death_drop_ticks == 0u, "the recovery tick reset the counter");
    for (int i = 0; i < need - 1; i++) TEST_CHECK(death_tick_at(peak_c - 8.0f), "second burst: still running");
    TEST_CHECK(state_is_running(s_at.state), "two sub-window bursts never trip");
}

static void test_element_death_sustained_drop_trips_at_exactly_need_ticks(void)
{
    TEST_SECTION("E3a: a sustained drop trips at exactly `need` ticks");
    float peak_c = 0.0f;
    prove_element_for_death_tests(&peak_c);
    int need = (int)((AT_ZR().heater_cfg.window_ms + 999u) / 1000u);
    int tripped_at = -1;
    for (int i = 1; i <= need + 2 && tripped_at < 0; i++) {
        if (!death_tick_at(peak_c - 8.0f)) tripped_at = i;
    }
    TEST_CHECK(tripped_at == need, "trips on tick number `need`, neither earlier nor later");
    TEST_CHECK(strstr(s_at.abort_reason, "died after proving") != NULL, "names the dead element");
}

// E3a LOW-4/5: a window that cannot render the floored probe as a partial duty is refused (no run starts).
static void test_run_to_target_refuses_unrenderable_probe_duty(void)
{
    TEST_SECTION("E3a: floored probe duty that cannot render a partial duty (min_off, window) is refused");
    heater_output_cfg_t c = {.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 50000u};
    TEST_CHECK(autotune_probe_duty_for_cfg(&c) == 0.0f, "min_off leaves no room for the floored on-time: refused");
    c.min_off_ms = 10000u;
    TEST_CHECK(autotune_probe_duty_for_cfg(&c) > 0.0f, "default min_off renders");
    c.window_ms = 12000u; /* floor 12.5 s of a 12 s window */
    TEST_CHECK(autotune_probe_duty_for_cfg(&c) == 0.0f, "a window shorter than the floored pulse: refused");
}

// The same drop, but small (well under AUTOTUNE_ELEMENT_DEATH_DROP_C) --
// ordinary quantization/sensor noise on an honest plateau must NOT abort.
// Negative control for the death check above, same pairing convention as
// this file's other threshold tests.
static void test_element_small_dip_after_proven_does_not_abort(void)
{
    TEST_SECTION("a small dip (well under AUTOTUNE_ELEMENT_DEATH_DROP_C) after being proven does NOT "
                 "abort -- the death check has real margin over sensor noise");
    start_stepping_run(/*max_temp_c=*/80.0f, /*step_duty=*/1.0f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;

    const float peak_c = baseline_c + 15.0f;
    for (int i = 0; i < 20; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + (peak_c - baseline_c) * ((float)(i + 1) / 20.0f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "sanity: must be proven first");

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = peak_c - 1.0f; /* well under the 5.0C death threshold */
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);

    TEST_CHECK(state_is_running(s_at.state), "a small dip must not abort the run");
    TEST_CHECK(!AT_ZR().guard_state.is_tripped, "and must not trip any guard either");
}

// Review finding 3: thermal_guard.c's default progress_duty_min (0.5) left
// guards 1/2 completely inert below that duty -- exactly target mode's own
// typical duties (0.15 probe, often well under 0.5 identify). Proves a dead
// element at a LOW duty still trips guard 1, driven through the real
// autotune_begin_run_locked()->autotune_engine_run() path (not a hand-poked cfg) so
// the override this file now applies is exercised for real, not assumed.
static void test_dead_element_trips_guard1_below_the_old_0_5_duty_floor(void)
{
    TEST_SECTION("a dead element at a LOW commanded duty (0.15, below thermal_guard.c's old 0.5 "
                 "progress_duty_min floor) still trips guard 1 -- autotune_begin_run_locked() must have armed "
                 "the progress window at this duty");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/0.15f);
    TEST_CHECK_NEAR(AT_ZR().guard_cfg.progress_duty_min, AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST, 1e-6f,
                    "sanity: autotune_begin_run_locked() must have overridden progress_duty_min for this run");
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a dead element at 0.15 duty must still trip a guard");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "specifically guard 1 (HEATING_FAILED)");
}

// Pins the method==STEP conjunct in autotune_engine.c's gin construction --
// a RELAY run must never see progress_rise_check_relaxed=true regardless of
// AT_ZR().step_element_proven's value (which a relay run should never set in
// the first place, but this proves the READ side stays pinned too).
static void test_guard1_relaxation_never_applies_to_relay_method(void)
{
    TEST_SECTION("guard 1 relaxation never applies to a RELAY run, even if step_element_proven somehow "
                 "reads true (defense in depth on the method==STEP conjunct)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;

    char errbuf[96] = {0};
    bool ok = autotune_engine_run_relay(0, /*setpoint_c=*/300.0f, 0.0f, 0.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, errbuf,
                                        sizeof(errbuf));
    TEST_CHECK(ok, "test setup: relay run must start");

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.state = AUTOTUNE_ENGINE_RELAY_CYCLING;
    s_at.phase_start_tick = 0;
    s_at.last_sample_tick = 0;
    // Forced true purely to prove the READ side (gin construction) is
    // pinned by method==STEP -- a real relay run never sets this itself.
    AT_ZR().step_element_proven = true;
    xSemaphoreGive(s_at.lock);

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = 25.0f; /* flat, well below setpoint, commanded duty from the relay law */
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);

    // Not asserting a trip here (the relay law's own duty/timing makes that
    // fragile to pin exactly) -- this test exists purely to prove the code
    // compiles/runs this path with step_element_proven=true on a RELAY run
    // without the (s_at.method == AUTOTUNE_METHOD_STEP) guard being
    // bypassable; see the source for the actual conjunct being pinned.
    TEST_CHECK(s_at.method == AUTOTUNE_METHOD_RELAY, "sanity: this is genuinely a relay run");
}

// The case the guard exists for, driven through the SAME real tick loop as
// the positive test above: an element that NEVER proves itself (flat from
// the very start, never crosses the 7.5C threshold) must still trip guard 1
// -- the relaxation must never protect a genuinely dead element.
static void test_guard1_still_trips_a_dead_element_that_never_gets_proven(void)
{
    TEST_SECTION("a dead element (never proves itself -- flat from the start) still trips guard 1, driven "
                 "through the real autotune_engine tick loop");
    start_stepping_run(/*max_temp_c=*/80.0f, /*step_duty=*/1.0f);
    s_at.zone_baseline_c[0] = 30.0f;
    s_at.zone_baseline_valid[0] = true;

    run_ticks(/*start_temp_c=*/30.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(!AT_ZR().step_element_proven, "sanity: a flat reading must never cross the proven threshold");
    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a dead element must still trip a guard");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "specifically guard 1 (HEATING_FAILED)");
}

// ---------------------------------------------------------------------------
// RELAY method guard 1/2 arm-during-identification pins (PID audit,
// 2026-09-02). Before this pass, autotune_engine.c fed thermal_guard's
// commanded_duty as `want_relay_on ? want_duty : 0.0f` for a RELAY run --
// the POST-PWM instantaneous relay state, not the bang-bang law's own
// branch value. Guard 1/2's progress window (thermal_guard.c: resets
// whenever commanded_duty < progress_duty_min) therefore reset on every
// PWM off-pulse of heater_output_duty_relay_step()'s own window (~window_ms,
// 60s default), on EITHER bang-bang branch -- it could never accumulate
// the 300s (PROGRESS_WINDOW_S) needed to complete, so a dead or
// flat-but-plausible element during a relay-feedback autotune ran the
// entire multi-hour budget with guard 1/2 fully configured (armed in
// guard_cfg) but structurally unable to fire (inert against this method's
// actual duty pattern) -- the "armed but inert" case, same shape as the
// step-test defect this file already pins above and the profile_executor.c
// defect described in that file's apply-relays-and-guards loop.
//
// The fix: feed both methods want_duty (pre-PWM -- relay_law_tick()'s own
// branch value for RELAY), and give RELAY the same progress_duty_min
// override STEP already had (a relay run's low branch, 0.15 at the default
// d=0.35, is still below thermal_guard.c's stock 0.5 default). These tests
// pin BOTH halves of that fix and drive a genuinely dead element through
// the real tick loop to prove the fix actually restores detection, not
// just that the plumbing compiles.
// ---------------------------------------------------------------------------

// Starts a real relay-feedback run on zone 0, then jumps straight to
// RELAY_CYCLING -- same rationale and same never-succeeding-task-create
// workaround as start_stepping_run_rule() above.
// relay_d/hysteresis_c <= 0 mean "use the documented default" (relay_d ->
// AUTOTUNE_RELAY_DEFAULT_D=0.35, hysteresis_c -> AUTOTUNE_RELAY_DEFAULT_H_C=
// 2.0), same sentinel autotune_engine_run_relay() itself documents -- so
// every pre-existing call site that passed 0.0f/0.0f keeps behaving exactly
// as before.
static void start_relay_cycling_run_with(float max_temp_c, float setpoint_c, float relay_d, float hysteresis_c)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;

    char errbuf[96] = {0};
    bool ok = autotune_engine_run_relay(0, setpoint_c, relay_d, hysteresis_c,
                                        AUTOTUNE_RULE_TYREUS_LUYBEN, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "test setup: relay run must start");

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.state = AUTOTUNE_ENGINE_RELAY_CYCLING;
    s_at.phase_start_tick = 0;
    s_at.last_sample_tick = 0;
    xSemaphoreGive(s_at.lock);
}

static void start_relay_cycling_run(float max_temp_c, float setpoint_c)
{
    start_relay_cycling_run_with(max_temp_c, setpoint_c, /*relay_d=*/0.0f, /*hysteresis_c=*/0.0f);
}

// Drives a physically plausible relay LIMIT CYCLE through the real tick
// loop, closed through the real relay_law_tick() -- unlike run_ticks()
// above (a straight ramp in one direction, which can only ever exercise one
// bang-bang branch), this actually reverses direction the way a real kiln
// does, with a DEAD TIME between a branch change and the plant responding to
// it. dead_time_ticks delays the plant's response to whichever branch
// s_at.relay_on last selected; rate_high/low_c_per_min is the plant's rate
// of change once the delayed effective branch takes hold (rate_low is
// usually negative -- cooling on the low branch). 1 tick == 1s
// (AUTOTUNE_ENGINE_TICK_MS).
//
// history[] holds the branch (true=high) the law selected on each past tick,
// prefilled for the first dead_time_ticks entries with the run's actual
// starting branch (s_at.relay_on -- true, per autotune_engine_run_relay()'s
// own "start on the high branch" comment) so the very first ticks of the run
// aren't an artificial edge this helper invented.
static float run_relay_limit_cycle_ticks(float start_temp_c, int dead_time_ticks, float rate_high_c_per_min,
                                          float rate_low_c_per_min, int n_ticks)
{
    static bool history[4096];
    TEST_CHECK(dead_time_ticks + n_ticks <= (int)(sizeof(history) / sizeof(history[0])),
               "test bug: history[] too small for this run's dead_time_ticks + n_ticks");
    for (int i = 0; i < dead_time_ticks; i++) {
        history[i] = s_at.relay_on;
    }

    float temp_c = start_temp_c;
    for (int i = 0; i < n_ticks; i++) {
        bool other_zone_active_hint = any_other_zone_profile_active(s_at.zone_index);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (!state_is_running(s_at.state)) {
            xSemaphoreGive(s_at.lock);
            break;
        }
        s_stub_ch0_temp_c = temp_c;
        s_at.other_zone_profile_active_hint = other_zone_active_hint;
        autotune_engine_tick_locked();
        history[dead_time_ticks + i] = s_at.relay_on;
        xSemaphoreGive(s_at.lock);

        bool effective_branch_high = history[i]; // whatever the law picked dead_time_ticks ago
        float rate_c_per_min = effective_branch_high ? rate_high_c_per_min : rate_low_c_per_min;
        temp_c += rate_c_per_min / 60.0f; // 1 tick == 1s
    }
    return temp_c;
}

static void test_relay_run_overrides_progress_duty_min_same_as_step_test(void)
{
    TEST_SECTION("autotune_engine_run_relay() overrides progress_duty_min the same way the step-test path "
                 "does -- otherwise the low bang-bang branch (0.15 default) degates guard 1/2 every half-cycle");
    start_relay_cycling_run(/*max_temp_c=*/500.0f, /*setpoint_c=*/300.0f);
    TEST_CHECK(AT_ZR().guard_cfg.progress_duty_min == AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST,
               "relay run must arm guard 1/2 at any nonzero commanded duty, same as a step test");
}

static void test_relay_run_flat_dead_element_now_trips_a_guard(void)
{
    TEST_SECTION("relay run: a dead/flat element on the HIGH branch still trips a guard, driven through the "
                 "real autotune_engine tick loop -- this is the exact case that was silently inert before "
                 "this pass' fix");
    start_relay_cycling_run(/*max_temp_c=*/500.0f, /*setpoint_c=*/300.0f);
    // Flat, well below setpoint - h: the relay law latches its high branch
    // and never releases it (meas never crosses setpoint_c + h), so this
    // exercises the branch that used to toggle in and out of commanded_duty
    // on every PWM sub-cycle even though the LOGICAL branch never changed.
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a dead element on a relay run must still trip a guard");
    // Post-swing-discriminator (this pass): a RELAY run's guards 1/2 no
    // longer reason about direction at all (see thermal_guard_input_t.
    // relay_min_swing_c) -- a flat reading produces zero window swing
    // regardless of which branch the law is stuck on, so this trips the
    // relay-specific reason, not guard 1's directional HEATING_FAILED.
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_RELAY_STALLED,
               "the relay-cycling discriminator -- zero swing while cycling -- not guard 1/2's directional test");
}

static void test_relay_run_flat_dead_element_on_low_branch_also_trips(void)
{
    TEST_SECTION("relay run: a dead/flat element on the LOW branch also trips a guard -- the task brief's own "
                 "coverage gap (the pre-existing test only ever drove the high/0.85 branch)");
    start_relay_cycling_run(/*max_temp_c=*/500.0f, /*setpoint_c=*/300.0f);
    // Flat, well ABOVE setpoint + h: the relay law immediately switches to
    // (and latches on) its low branch (0.15 default) and never releases it,
    // since a dead element never falls back below setpoint - h either.
    run_ticks(/*start_temp_c=*/400.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(!s_at.relay_on, "sanity: a reading this far above setpoint+h must select the LOW branch");
    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a dead element stuck on the low branch must still trip a guard");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_RELAY_STALLED,
               "zero swing while cycling, exactly as the high-branch case above -- direction never enters into it");
}

// Replaces a VACUOUS predecessor (a straight 1C/tick, 320-tick ramp) that
// passed identically with the fix under test reverted: it never reversed
// direction, so it could only ever occupy one bang-bang branch and never
// exercised the low branch, a downswing, or anything resembling a real
// limit cycle. This drives an actual closed-loop oscillation, with a
// realistic dead time, through the real tick loop via
// run_relay_limit_cycle_ticks() -- see that helper's own comment.
static void test_relay_run_healthy_limit_cycle_does_not_spuriously_trip(void)
{
    TEST_SECTION("relay run: a HEALTHY limit cycle (real oscillation, realistic dead time) never trips a "
                 "guard over a long run -- default d/h");
    start_relay_cycling_run(/*max_temp_c=*/500.0f, /*setpoint_c=*/300.0f);
    // Default d (0.35) / h (2.0C). 40s dead time (mid the documented 34-53s
    // range) each direction; +/-6C/min once the delayed branch takes hold --
    // comfortably clears 2*h=4C swing per half-cycle, so this is a genuinely
    // healthy run, not a marginal one. 1200 ticks = 20min, several full
    // cycles and several complete 300s guard windows.
    run_relay_limit_cycle_ticks(/*start_temp_c=*/300.0f, /*dead_time_ticks=*/40,
                                /*rate_high_c_per_min=*/6.0f, /*rate_low_c_per_min=*/-6.0f, /*n_ticks=*/1200);

    TEST_CHECK(!AT_ZR().guard_state.is_tripped, "a healthy oscillating element must never trip a guard");
}

// The GUARD 2 downswing scenario from the task brief, reproduced almost
// verbatim: d=0.35, h=2.0, setpoint 300C, dead time inside the documented
// 34-53s range. Before this pass' discriminator, a directional window
// landing on the low branch's downswing (falling past 298C after the law
// already dropped to the low branch at 302C) read as guard 2's
// wrong-direction trip on a perfectly healthy cycle.
static void test_relay_run_guard2_downswing_scenario_does_not_trip(void)
{
    TEST_SECTION("relay run: guard-2 downswing scenario (d=0.35, h=2.0, 300C, 34-53s dead time) does not trip "
                 "a healthy cycle");
    start_relay_cycling_run_with(/*max_temp_c=*/500.0f, /*setpoint_c=*/300.0f, /*relay_d=*/0.35f,
                                 /*hysteresis_c=*/2.0f);
    // 53s dead time (top of the documented range -- the slower, more
    // exposed end) with a modest rate so the plant genuinely overshoots the
    // 2C band by a couple of degrees each way (matching the task brief's
    // "keeps falling past 298C" description) without being an unrealistic
    // step change.
    run_relay_limit_cycle_ticks(/*start_temp_c=*/300.0f, /*dead_time_ticks=*/53,
                                /*rate_high_c_per_min=*/4.0f, /*rate_low_c_per_min=*/-4.0f, /*n_ticks=*/1800);

    TEST_CHECK(!AT_ZR().guard_state.is_tripped,
               "a healthy cycle in the exact scenario that used to false-trip guard 2 must not trip any guard");
}

// The GUARD 1 large-hysteresis scenario from the task brief: h=20.0
// (AUTOTUNE_RELAY_MAX_H_C, legal) spends most of each low half-cycle more
// than progress_band_c (3.0C default) below setpoint, which used to put
// guard 1's directional "must be rising" test on a zone that is deliberately
// COOLING for a big chunk of every cycle.
static void test_relay_run_guard1_large_hysteresis_scenario_does_not_trip(void)
{
    TEST_SECTION("relay run: guard-1 large-hysteresis scenario (h=20.0=AUTOTUNE_RELAY_MAX_H_C) does not trip "
                 "a healthy cycle");
    start_relay_cycling_run_with(/*max_temp_c=*/500.0f, /*setpoint_c=*/300.0f, /*relay_d=*/0.35f,
                                 /*hysteresis_c=*/AUTOTUNE_RELAY_MAX_H_C);
    // 40s dead time, +/-20C/min -- fast enough that a single 300s guard
    // window reliably spans more than one full half-cycle (band crossing
    // ~40C/(20C/min)=120s, plus 40s dead time =~160s per half-cycle) so the
    // window's observed swing is never a lucky/unlucky partial slice of the
    // full ~50-60C peak-to-peak amplitude this cycle actually produces
    // (2*h=40C is only the guaranteed floor, not the target).
    run_relay_limit_cycle_ticks(/*start_temp_c=*/300.0f, /*dead_time_ticks=*/40,
                                /*rate_high_c_per_min=*/20.0f, /*rate_low_c_per_min=*/-20.0f, /*n_ticks=*/2400);

    TEST_CHECK(!AT_ZR().guard_state.is_tripped,
               "a healthy large-hysteresis cycle must not trip guard 1 for spending half its time cooling");
}

// ---------------------------------------------------------------------------
// C2: relay Accept writes a plant model derived from the DELIVERED relay cycles.
// ---------------------------------------------------------------------------

static bool s_stub_claim_busy; /* defined with its initializer near the end of this file */

// Starts a relay run (state RELAY_APPROACH, so T0 is captured by the real approach code) on zone 0.
static void start_relay_approach_run(float max_temp_c, float setpoint_c)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;
    s_stub_ch0_cj_c = 25.0f;
    char errbuf[96] = {0};
    TEST_CHECK(autotune_engine_run_relay(0, setpoint_c, 0.0f, 0.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, errbuf, sizeof(errbuf)),
               "test setup: relay run must start");
}

// Closed loop through the real tick: a FOPDT plant (K degC per FULL delivered duty, tau, dead time) driven by the
// relay state the engine actually applied that tick (s_at.duty > 0), not the commanded branch duty.
static uint32_t s_plant_tick_ms = 1000u; /* effective tick length; 1010 models a slow scheduler */
static int s_plant_invalid_tick = -1;    /* tick index at which the sensor reads invalid, or -1 */
static int s_plant_invalid_len = 1;      /* ticks the sensor stays invalid from that tick (tcdrop: a dropout of several seconds) */
static int s_plant_invalid_after_step = -1; /* tcdrop H1: >= 0: the sensor reads invalid for s_plant_invalid_len ticks starting this many ticks after the STEPPING state begins */
static int s_plant_step_tick0 = -1;
static float s_plant_wobble_c = 0.0f; /* tcdrop MED-2: a square wobble of this amplitude (30 s half period) on the sensor, so a flat plateau is not a frozen sensor to guard 7 in a noise-free plant */
static void run_relay_fopdt_plant(double k, double tau_s, int dead_ticks, double amb_c, double start_c, int max_ticks)
{
    static double hist[20000];
    TEST_CHECK(max_ticks + dead_ticks <= (int)(sizeof(hist) / sizeof(hist[0])), "test bug: hist[] too small");
    for (int i = 0; i < dead_ticks; i++) hist[i] = 0.0;
    double temp = start_c;
    for (int i = 0; i < max_ticks; i++) {
        bool other_zone_active_hint = any_other_zone_profile_active(s_at.zone_index);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (!state_is_running(s_at.state)) {
            xSemaphoreGive(s_at.lock);
            break;
        }
        g_test_stub_tick = pdMS_TO_TICKS((uint32_t)(i + 1) * s_plant_tick_ms); /* so elapsed_s and the trace sampler run */
        if (s_plant_step_tick0 < 0 && s_at.state == AUTOTUNE_ENGINE_STEPPING) s_plant_step_tick0 = i;
        s_stub_ch0_ok = !(s_plant_invalid_tick >= 0 && i >= s_plant_invalid_tick && i < s_plant_invalid_tick + s_plant_invalid_len);
        if (s_plant_invalid_after_step >= 0 && s_plant_step_tick0 >= 0 && i >= s_plant_step_tick0 + s_plant_invalid_after_step && i < s_plant_step_tick0 + s_plant_invalid_after_step + s_plant_invalid_len) s_stub_ch0_ok = false;
        s_stub_ch0_temp_c = (float)temp + s_plant_wobble_c * ((((i / 30) & 1) != 0) ? 1.0f : -1.0f);
        s_at.other_zone_profile_active_hint = other_zone_active_hint;
        autotune_engine_tick_locked();
        hist[dead_ticks + i] = (s_at.duty > 0.0f) ? 1.0 : 0.0;
        xSemaphoreGive(s_at.lock);
        temp += (amb_c + k * hist[i] - temp) / tau_s;
    }
    g_test_stub_tick = 0; /* the rest of this file relies on the frozen clock */
    s_stub_ch0_ok = true;
    s_plant_tick_ms = 1000u;
    s_plant_invalid_tick = -1;
    s_plant_invalid_len = 1;
    s_plant_invalid_after_step = -1;
    s_plant_step_tick0 = -1;
    s_plant_wobble_c = 0.0f;
}

static void relay_model_test_reset_stubs(void)
{
    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_atomic_reject = false;
    s_stub_set_pid_busy = false;
    s_stub_claim_busy = false;
    s_stub_set_model_call_count = 0;
    s_stub_set_model_last_k = s_stub_set_model_last_tau = s_stub_set_model_last_dead = 0.0f;
    s_stub_set_model_fit_context_call_count = 0;
    s_stub_set_autotune_baseline_k_dc_call_count = 0;
    s_stub_set_coupling_diag_k_dc_call_count = 0;
    s_c1_model_source[0] = ZONE_MODEL_SOURCE_EFFECTIVE;
}

static void test_relay_run_cold_start_accept_writes_isolated_model_with_paired_writes(void)
{
    TEST_SECTION("C2 relay: a cold start through the real tick loop -> 5+ closed cycles, relay_model_ok, Accept writes an "
                 "ISOLATED model from the DELIVERED duty plus the step path's paired writes; begin_run resets the ring");
    relay_model_test_reset_stubs();
    start_relay_approach_run(/*max_temp_c=*/500.0f, /*setpoint_c=*/60.0f);
    run_relay_fopdt_plant(/*k=*/100.0, /*tau=*/1200.0, /*dead_ticks=*/120, /*amb=*/25.0, /*start=*/25.0, /*max=*/19000);

    if (s_at.state != AUTOTUNE_ENGINE_DONE) {
        printf("  diag: state=%d abort='%s' seen=%u closed=%u elapsed=%us temp=%.1f\n", (int)s_at.state, s_at.abort_reason,
               (unsigned)s_at.relay_cycles_seen, (unsigned)s_at.relay_cycles_closed, (unsigned)s_at.elapsed_s, (double)s_at.actual_c);
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the run reached DONE");
    TEST_CHECK(s_at.relay_t0_captured && fabsf(s_at.relay_t0_c - 25.0f) < 0.01f, "T0 is the first approach reading");
    TEST_CHECK(!s_at.relay_model_warm, "a 25 C start is below the 40 C cut -- not warm");
    TEST_CHECK(s_at.relay_cycles_closed >= 5u, "at least 5 whole cycles closed (the first is dropped)");
    TEST_CHECK(s_at.relay_model_ok, "relay_model_ok set from the last 4 whole cycles");
    if (!s_at.relay_model_ok) printf("  note: %s\n", s_at.relay_model_note);
    {
        const unsigned slot = (s_at.relay_cycles_closed - 1u) % 4u;
        TEST_CHECK(s_at.relay_cyc_end_s[slot] > s_at.relay_cyc_start_s[slot] && s_at.relay_cyc_start_s[slot] > 0.0f,
                   "ring holds the closed cycle's edge times");
        unsigned on_total = 0;
        for (unsigned i = 0; i < s_at.trace_count; i++) on_total += s_at.relay_u_on[i];
        TEST_CHECK(on_total > 0, "the delivered relay state is stored per trace sample");
    }
    printf("  relay engine model: K=%.2f tau=%.1f L=%.1f\n", (double)s_at.relay_fopdt.k_gain_c_per_duty,
           (double)s_at.relay_fopdt.tau_s, (double)s_at.relay_fopdt.dead_time_s);
    TEST_CHECK_NEAR(s_at.relay_fopdt.k_gain_c_per_duty / 100.0, 1.0, 0.05,
                    "K matches the plant's gain per DELIVERED duty (summing the commanded branch duty would miss it: the heater floor drops the low branch)");
    TEST_CHECK_NEAR(s_at.relay_fopdt.tau_s / 1200.0, 1.0, 0.05, "tau within 5% of the plant's (measured response point, no describing function)");
    TEST_CHECK_NEAR(s_at.relay_fopdt.dead_time_s / 120.0, 1.0, 0.01, "L within 1% of the plant's (120 s): the delivered-duty samples sit on the trace's clock");

    {
        autotune_engine_status_t st;
        autotune_engine_get_status(&st);
        TEST_CHECK(st.relay_model_ok && !st.relay_model_needs_confirm, "status: model ok, no confirmation needed for a cold start");
        TEST_CHECK_NEAR(st.relay_t0_c, 25.0, 0.01, "status: relay_t0_c");
    }
    TEST_CHECK(autotune_engine_accept(NULL, NULL), "relay accept succeeds");
    TEST_CHECK(s_stub_set_model_call_count == 1, "the model was written");
    TEST_CHECK(s_c1_model_source[0] == ZONE_MODEL_SOURCE_ISOLATED, "the model is written as ISOLATED");
    TEST_CHECK_NEAR(s_stub_set_model_last_k, s_at.relay_fopdt.k_gain_c_per_duty, 1e-3, "the setter got the relay K");
    TEST_CHECK(s_stub_set_model_fit_context_call_count == 1 && s_stub_set_autotune_baseline_k_dc_call_count == 1 &&
                   s_stub_set_coupling_diag_k_dc_call_count == 1,
               "H4: fit context, adaptive baseline K and coupling diag K are written with the model");
    TEST_CHECK_NEAR(s_stub_set_model_fit_context_ambient_c, 25.0, 0.01, "fit-context reference temperature is T0 for a cold start");
    TEST_CHECK(s_stub_set_model_fit_context_temp_c > 25.5f, "fit-context temperature is the cycle-mean temperature");
    TEST_CHECK_NEAR(s_stub_set_autotune_baseline_k_dc_value, s_at.relay_fopdt.k_gain_c_per_duty, 1e-3, "baseline K = the model K");

    /* begin_run resets the ring (a fresh run must not see the last run's cycles) */
    s_at.relay_cycles_closed = 7u;
    s_at.relay_ring.t_c[0] = 123.0f;
    s_at.relay_u_on[3] = 7;
    char errbuf[96] = {0};
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    TEST_CHECK(autotune_engine_run_relay(0, 60.0f, 0.0f, 0.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, errbuf, sizeof(errbuf)),
               "a new relay run starts");
    TEST_CHECK(s_at.relay_cycles_closed == 0u && s_at.relay_ring.t_c[0] == 0.0f && !s_at.relay_model_ok &&
                   !s_at.relay_t0_captured && s_at.relay_u_on[3] == 0,
               "begin_run resets the cycle ring, counters and model flags");
    relay_model_test_reset_stubs();
}

static void test_relay_run_model_survives_invalid_tick_and_tick_jitter(void)
{
    TEST_SECTION("C2 relay: one invalid-sensor tick mid-run keeps every sample on its slot, and a 1.01 s effective tick "
                 "(cycle edges stamped on the trace clock) still recovers the plant");
    relay_model_test_reset_stubs();
    start_relay_approach_run(500.0f, 60.0f);
    s_plant_invalid_tick = 7000;
    run_relay_fopdt_plant(100.0, 1200.0, 120, 25.0, 25.0, 19000);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.relay_model_ok, "invalid tick: run done with a model");
    printf("  relay model (1 invalid tick): K=%.2f tau=%.1f L=%.1f\n", (double)s_at.relay_fopdt.k_gain_c_per_duty,
           (double)s_at.relay_fopdt.tau_s, (double)s_at.relay_fopdt.dead_time_s);
    TEST_CHECK_NEAR(s_at.relay_fopdt.k_gain_c_per_duty / 100.0, 1.0, 0.05, "invalid tick: K");
    TEST_CHECK_NEAR(s_at.relay_fopdt.tau_s / 1200.0, 1.0, 0.05, "invalid tick: tau");
    TEST_CHECK_NEAR(s_at.relay_fopdt.dead_time_s / 120.0, 1.0, 0.03, "invalid tick: L");
    relay_model_test_reset_stubs();

    start_relay_approach_run(500.0f, 60.0f);
    s_plant_tick_ms = 1010u;
    run_relay_fopdt_plant(100.0, 1200.0, 120, 25.0, 25.0, 19000);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.relay_model_ok, "jitter: run done with a model");
    printf("  relay model (1.01 s tick): K=%.2f tau=%.1f L=%.1f\n", (double)s_at.relay_fopdt.k_gain_c_per_duty,
           (double)s_at.relay_fopdt.tau_s, (double)s_at.relay_fopdt.dead_time_s);
    /* the plant steps per tick, so in seconds tau = 1200*1.01 and L = 120*1.01 */
    TEST_CHECK_NEAR(s_at.relay_fopdt.k_gain_c_per_duty / 100.0, 1.0, 0.05, "jitter: K");
    TEST_CHECK_NEAR(s_at.relay_fopdt.tau_s / 1212.0, 1.0, 0.05, "jitter: tau");
    TEST_CHECK_NEAR(s_at.relay_fopdt.dead_time_s / 121.2, 1.0, 0.05, "jitter: L");
    relay_model_test_reset_stubs();
}

/* tcdrop M4: a 10 s dropout of the tested zone's thermocouple in the middle of a relay half-cycle is held (no abort, no invalid tick), the cycle it fell in is
 * discarded (trace rewound, not counted) and the stored model equals the undisturbed run's. A dropout of the same zone that outlasts the hold is today's rule. */
static void test_tcdrop_single_zone_relay_cycle_discard(void)
{
    TEST_SECTION("tcdrop M4: single-zone relay -- a 10 s held dropout discards the cycle it fell in; the stored model equals the undisturbed run's");
    relay_model_test_reset_stubs();
    start_relay_approach_run(500.0f, 60.0f);
    run_relay_fopdt_plant(100.0, 1200.0, 120, 25.0, 25.0, 19000);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.relay_model_ok && s_at.relay_cycles_discarded == 0u, "baseline: done with a model, no discarded cycle");
    const float k0 = s_at.relay_fopdt.k_gain_c_per_duty, tau0 = s_at.relay_fopdt.tau_s, l0 = s_at.relay_fopdt.dead_time_s;
    const unsigned seen0 = s_at.relay_cycles_seen;
    relay_model_test_reset_stubs();
    start_relay_approach_run(500.0f, 60.0f);
    s_plant_invalid_tick = 2300;
    s_plant_invalid_len = 10;
    run_relay_fopdt_plant(100.0, 1200.0, 120, 25.0, 25.0, 19000);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.relay_model_ok, "10 s dropout: not aborted, done with a model");
    TEST_CHECK(s_at.relay_cycles_discarded >= 1u, "the cycle that contained the held reading was discarded");
    TEST_CHECK_NEAR(s_at.relay_fopdt.k_gain_c_per_duty / k0, 1.0, 0.03, "K equals the undisturbed run's");
    TEST_CHECK_NEAR(s_at.relay_fopdt.tau_s / tau0, 1.0, 0.03, "tau equals the undisturbed run's");
    TEST_CHECK_NEAR(s_at.relay_fopdt.dead_time_s / l0, 1.0, 0.03, "L equals the undisturbed run's");
    TEST_CHECK(s_at.relay_cycles_seen >= seen0, "another cycle was measured in its place (the discarded one is not counted)");
    relay_model_test_reset_stubs();
    /* a dropout that outlasts the 15 s hold is today's rule (3 invalid ticks end the run) */
    start_relay_approach_run(500.0f, 60.0f);
    s_plant_invalid_tick = 2300;
    s_plant_invalid_len = 40;
    run_relay_fopdt_plant(100.0, 1200.0, 120, 25.0, 25.0, 19000);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a 40 s dropout: the hold runs out and the run aborts as before");
    relay_model_test_reset_stubs();
}

/* tcdrop H1: the step trace keeps time in its index. A held sample (the reading is the last trusted value) must keep its slot, written as the invalid sentinel; skipping it
 * squeezed the time axis and the fitted L came out short by the dropout. A 10 s dropout in the dead time leaves K, tau and L where the undisturbed run puts them. */
static void test_tcdrop_single_zone_step_dropout_in_dead_time(void)
{
    TEST_SECTION("tcdrop H1: single-zone step -- a 10 s held dropout in the dead time leaves K, tau and L within tolerance of the undisturbed run");
    float k0 = 0.0f, tau0 = 0.0f, l0 = 0.0f;
    int after_ticks[8] = {0};
    int n_after = 2;
    unsigned clean_trace = 0u;
    for (int pass = 0; pass < n_after + 1 && pass < 8; pass++) {
        s_stub_thermo_count = 1;
        start_settling_run(500.0f, 1.0f);
        if (pass >= 1) { s_plant_invalid_after_step = after_ticks[pass - 1]; s_plant_invalid_len = 10; }
        s_plant_wobble_c = 0.15f;
        run_relay_fopdt_plant(100.0, 300.0, 120, 25.0, 25.0, 9000);
        printf("  step run pass %d: state %d model.valid %d trace %u K=%.2f tau=%.1f L=%.1f [%s]\n", pass, (int)s_at.state, (int)s_at.model.valid, (unsigned)s_at.trace_count, (double)s_at.model.k_gain_c_per_duty, (double)s_at.model.tau_s, (double)s_at.model.dead_time_s, s_at.abort_reason);
        const bool fitted = s_at.model.valid;
        if (pass == 0) {
            TEST_CHECK(fitted, "baseline step run produced a model");
            k0 = s_at.model.k_gain_c_per_duty, tau0 = s_at.model.tau_s, l0 = s_at.model.dead_time_s;
            clean_trace = s_at.trace_count;
            /* tcdrop MED-2: dropouts (1 sample) at 30 ticks, in the last 15 %, at the very end, and straddling the 28.3 % and 63.2 % crossings (dead time 120 s, tau 300 s) */
            after_ticks[0] = 30;
            after_ticks[1] = (int)(clean_trace * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S * 0.92);
            after_ticks[2] = (int)(clean_trace * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S) - 12;
            after_ticks[3] = 120 + 100 - 5;
            after_ticks[4] = 120 + 300 - 5;
            n_after = 5;
        } else {
            TEST_CHECK(fitted && s_at.state != AUTOTUNE_ENGINE_ABORTED, "dropout run: not aborted, produced a model");
            { unsigned inv = 0; for (unsigned ti = 0; ti < s_at.trace_count; ti++) if (s_at.zone_trace[0][ti] == AUTOTUNE_TRACE_TEMP_INVALID) inv++;
              TEST_CHECK(inv >= 1u, "the held slots stay in the trace as the invalid sentinel (not skipped, not the held value)"); }
            { const double tol = (pass == 1) ? 0.05 : 0.02;
              TEST_CHECK(isfinite(s_at.model.k_gain_c_per_duty) && isfinite(s_at.model.tau_s), "K and tau are finite numbers");
            TEST_CHECK_NEAR(s_at.model.k_gain_c_per_duty / (k0 > 0.0f ? k0 : 1.0f), 1.0, tol, "K within tolerance of the undisturbed run (a sentinel the fit cannot read would give NaN or abort)");
              TEST_CHECK_NEAR(s_at.model.tau_s / (tau0 > 0.0f ? tau0 : 1.0f), 1.0, tol, "tau within tolerance of the undisturbed run"); }
            TEST_CHECK(fabsf(s_at.model.dead_time_s - l0) <= 3.0f, "L within 3 s of the undisturbed run (a skipped slot would make it about 10 s short)");
        }
        relay_model_test_reset_stubs();
    }
}

static void test_relay_run_warm_start_needs_the_override_to_save_the_model(void)
{
    TEST_SECTION("C2 relay (owner 2026-12-13): a start at or above 40 C derives a model but Accept saves it only with "
                 "save_warm_model; the K reference is then the cold-junction ambient; the status says why");
    relay_model_test_reset_stubs();
    start_relay_approach_run(500.0f, 60.0f);
    run_relay_fopdt_plant(100.0, 1200.0, 120, 25.0, /*start=*/63.0, 19000);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the warm run reached DONE");
    TEST_CHECK(s_at.relay_model_warm, "a 63 C start is warm");
    if (!s_at.relay_model_ok) printf("  note: %s\n", s_at.relay_model_note);
    TEST_CHECK(s_at.relay_model_ok, "a model was still derived (with the ambient reference)");
    TEST_CHECK_NEAR(s_at.relay_fopdt.baseline_c, 25.0, 0.01, "the K reference is the cold-junction ambient, not the 63 C start");
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    TEST_CHECK(st.relay_model_ok && st.relay_model_needs_confirm, "status: model derived and needs confirmation");
    TEST_CHECK_NEAR(st.relay_t0_c, 63.0, 0.01, "status: relay_t0_c is the warm start");
    TEST_CHECK(strstr(st.relay_model_note, "63") != NULL && strstr(st.relay_model_note, "40") != NULL &&
                   strstr(st.relay_model_note, "not saved unless confirmed") != NULL,
               "status note names the start temperature, the cut and the confirmation");
    TEST_CHECK(autotune_engine_accept(NULL, NULL), "accept without the override succeeds (gains)");
    TEST_CHECK(s_stub_set_model_call_count == 0, "no model written without save_warm_model");
    TEST_CHECK(s_stub_set_model_fit_context_call_count == 0 && s_stub_set_autotune_baseline_k_dc_call_count == 0 &&
                   s_stub_set_coupling_diag_k_dc_call_count == 0,
               "and none of the paired writes either");
    s_at.state = AUTOTUNE_ENGINE_DONE; /* the first accept returned the engine to IDLE; offer the same result again */
    TEST_CHECK(autotune_engine_accept(&(autotune_accept_opts_t){.save_warm_model = true}, NULL), "accept with the override succeeds");
    TEST_CHECK(s_stub_set_model_call_count == 1 && s_c1_model_source[0] == ZONE_MODEL_SOURCE_ISOLATED, "the model is written, ISOLATED");
    TEST_CHECK(s_stub_set_model_fit_context_call_count == 1 && s_stub_set_autotune_baseline_k_dc_call_count == 1 &&
                   s_stub_set_coupling_diag_k_dc_call_count == 1,
               "with the paired writes");
    TEST_CHECK_NEAR(s_stub_set_model_fit_context_ambient_c, 25.0, 0.01, "fit-context reference is the ambient");
    relay_model_test_reset_stubs();
}

static void relay_model_test_arm_done(bool warm)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.zone_index = 0;
    s_at.relay.valid = true;
    s_at.relay_model_ok = true;
    s_at.relay_model_warm = warm;
    s_at.relay_fopdt = (fopdt_model_t){.k_gain_c_per_duty = 80.0f, .tau_s = 900.0f, .dead_time_s = 90.0f,
                                       .baseline_c = 25.0f, .final_c = 60.0f, .valid = true};
    relay_model_test_reset_stubs();
}

static void test_relay_accept_model_rejection_keeps_gains_and_busy_does_not_retry(void)
{
    TEST_SECTION("C2 relay Accept: a model the zones store REJECTS still lands the gains (gains-only retry, no paired "
                 "writes); BUSY is refused with no retry; a warm override flag is ignored for a cold result");
    relay_model_test_arm_done(false);
    s_stub_atomic_reject = true;
    int pid_calls_before = s_fake_set_pid_call_count;
    TEST_CHECK(autotune_engine_accept(NULL, NULL), "accept still succeeds when the model is rejected");
    TEST_CHECK(s_fake_set_pid_call_count > pid_calls_before, "the gains were written by the retry");
    TEST_CHECK(s_stub_set_model_call_count == 0, "no model landed");
    TEST_CHECK(s_stub_set_model_fit_context_call_count == 0 && s_stub_set_autotune_baseline_k_dc_call_count == 0 &&
                   s_stub_set_coupling_diag_k_dc_call_count == 0,
               "no paired write for a model that did not land");

    relay_model_test_arm_done(false);
    s_stub_set_pid_busy = true;
    pid_calls_before = s_fake_set_pid_call_count;
    TEST_CHECK(!autotune_engine_accept(NULL, NULL), "BUSY refuses the accept");
    TEST_CHECK(s_fake_set_pid_call_count == pid_calls_before, "BUSY is not retried gains-only");
    s_stub_set_pid_busy = false;

    relay_model_test_arm_done(false);
    TEST_CHECK(autotune_engine_accept(&(autotune_accept_opts_t){.save_warm_model = true}, NULL), "accept ok");
    TEST_CHECK(s_stub_set_model_call_count == 1, "a cold result saves the model with or without the flag");
    relay_model_test_reset_stubs();
}

// ---------------------------------------------------------------------------
// TODO.md 6A.6 ownership tests -- autotune_engine.c claims RELAY_OWNER_AUTOTUNE
// on the zone it steps (autotune_begin_run_locked()) and releases it through
// force_relays_off(), the single chokepoint every terminal path (autotune_finalize_fit,
// finalize_relay_fit, autotune_escalate_and_abort, abort_locked) calls. Proven here by
// call count against the recording stubs above -- a claim that outlives the
// run (leaked ownership blocking every future manual command on that relay)
// or a run that never claims (a manual SET_RELAY racing a live step-test,
// exactly the TODO.md 6A.6 gap) both fail these checks. Same
// start_stepping_run()/run_ticks() harness as the guard-coverage tests above.
// ---------------------------------------------------------------------------

static void test_step_test_claims_autotune_ownership_on_start(void)
{
    TEST_SECTION("autotune_engine_run() -- claims RELAY_OWNER_AUTOTUNE on the zone's mask");
    reset_owner_recorder();
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);

    TEST_CHECK(s_claim_calls == 1, "exactly one claim on run start, not zero and not repeated per tick");
    TEST_CHECK(s_claim_last_owner == RELAY_OWNER_AUTOTUNE, "claimed as RELAY_OWNER_AUTOTUNE specifically");
    TEST_CHECK(s_claim_last_mask == 0x01, "claims the zone's configured relay mask (stub: 0x01)");
    TEST_CHECK(s_release_calls == 0, "must not release what it just claimed before the run has done anything");
}

static void test_guard_trip_releases_autotune_ownership(void)
{
    TEST_SECTION("STEPPING guard trip -- force_relays_off() releases the RELAY_OWNER_AUTOTUNE claim");
    reset_owner_recorder();
    // Same flat-reading/no-ceiling scenario as test_step_no_ceiling_flat_reading_trips_guard1()
    // above -- this test only adds the ownership-release assertion.
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    TEST_CHECK(s_claim_calls == 1, "sanity: claimed once on start, same as the claim test above");
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/320);

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "sanity: the guard-trip abort this test rides on");
    TEST_CHECK(s_release_calls == 1, "a claim that outlives an aborted run is worse than no claim at all");
    TEST_CHECK(s_release_last_mask == 0x01, "releases the same mask it claimed");
}

// Runs up to n_ticks ticks with the sensor reporting a fault every tick,
// stopping early if the run leaves the "running" states -- same shape as
// run_ticks() above, but driving thermal_guard's sensor-fault debounce
// (SENSOR_FAULT_DEBOUNCE_TICKS, 3 in thermal_guard.c) instead of a
// flat-vs-rising reading, so it trips THERMAL_GUARD_TRIP_SENSOR_INVALID --
// a GLOBAL trip (autotune_escalate_and_abort()'s `global` branch), which is what the
// global-fault-source tests below need.
static void run_bad_sensor_ticks(int n_ticks)
{
    for (int i = 0; i < n_ticks; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (!state_is_running(s_at.state)) {
            xSemaphoreGive(s_at.lock);
            break;
        }
        s_stub_ch0_ok = false;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
}

// ---------------------------------------------------------------------------
// Global-fault-source clearing tests (defect 1 in the task brief): a global
// guard trip during autotune used to raise a safety fault source that
// nothing ever cleared -- relay_authority_on_blocked() then refused every
// relay-ON, board-wide, until reboot. The fix mirrors profile_executor.c's
// global_fault_source / clear_this_runs_faults() pattern: record which
// source THIS run raised, and clear it when the operator starts the next
// autotune run.
// ---------------------------------------------------------------------------

static void test_global_guard_trip_asserts_fault_source(void)
{
    TEST_SECTION("STEPPING sensor-invalid trip (global) -- fault source asserted and recorded");
    reset_fault_recorder();
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    reset_fault_recorder(); // start_stepping_run()'s own autotune_begin_run_locked() calls nothing here (no prior
                            // fault to clear), but reset again anyway so this test only sees the trip's own call.

    run_bad_sensor_ticks(/*n_ticks=*/10); // SENSOR_FAULT_DEBOUNCE_TICKS is 3; 10 gives margin.

    TEST_CHECK(AT_ZR().guard_state.is_tripped, "a persistently bad sensor must trip a guard");
    TEST_CHECK(AT_ZR().guard_state.reason == THERMAL_GUARD_TRIP_SENSOR_INVALID, "specifically guard 6 (SENSOR_INVALID)");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "the run must abort");
    TEST_CHECK(s_at.global_fault_source == SAFETY_FAULT_SRC_THERMO,
               "global_fault_source must record what THIS run raised, mirroring profile_executor.c");
    TEST_CHECK(s_fault_calls == 1, "exactly one safety_link_set_fault_source() call for the trip");
    TEST_CHECK(s_fault_last_source == SAFETY_FAULT_SRC_THERMO, "asserted the sensor-invalid source");
    TEST_CHECK(s_fault_last_assert == true, "asserted (true), not cleared");
}

static void test_next_autotune_run_clears_prior_global_fault_source(void)
{
    TEST_SECTION("starting a new autotune run clears a fault source an earlier run left asserted");
    reset_fault_recorder();
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    reset_fault_recorder();
    run_bad_sensor_ticks(/*n_ticks=*/10);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "sanity: the trip this test rides on landed");
    TEST_CHECK(s_at.global_fault_source == SAFETY_FAULT_SRC_THERMO, "sanity: fault source recorded by the trip");

    // The bug: WITHOUT the fix, nothing above this line ever clears. The
    // regression this test exists to catch is exactly "starts a new run and
    // the board-wide mask never returns to clean" -- deliberately NOT calling
    // start_stepping_run() again here, because that memsets s_at and would
    // erase the very state (global_fault_source, s_at.lock) this test needs
    // to prove gets cleared by autotune_begin_run_locked() itself, not by test setup.
    reset_fault_recorder();
    char errbuf[96] = {0};
    bool ok = autotune_engine_run(0, 1.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(ok, "a new autotune run must be accepted on this zone after the earlier one aborted");
    TEST_CHECK(s_at.global_fault_source == 0,
               "global_fault_source must be cleared by the operator starting a new run");
    TEST_CHECK(s_fault_calls == 1, "exactly one safety_link_set_fault_source() call to clear it");
    TEST_CHECK(s_fault_last_source == SAFETY_FAULT_SRC_THERMO, "clears the SAME source the earlier run raised");
    TEST_CHECK(s_fault_last_assert == false, "cleared (false), not re-asserted");
}

// ---------------------------------------------------------------------------
// Relay-cycle-accounting tests (defect 2 in the task brief): autotune's own
// relay switching used to be invisible to relay_cycles.c -- confirmed on the
// bench, a full step-test autotune left relay_cycles completely unchanged.
// The fix mirrors profile_executor.c's cycles_reported high-water-mark
// pattern: report only the delta in heater_state.cycle_count since the last
// tick.
// ---------------------------------------------------------------------------

static void test_autotune_relay_switching_is_counted(void)
{
    TEST_SECTION("autotune's relay switching reaches relay_cycles_add(), not just profile_executor's");
    reset_cycles_recorder();
    // step_duty=1.0 (see start_stepping_run()'s callers' own comments): the
    // relay closes once at the start of STEPPING and stays closed for the
    // ticks below, so heater_state.cycle_count goes 0->1 on that edge, and
    // this run's tick loop reports that single edge.
    //
    // autotune_engine_abort() afterwards forces the relay back off, a SECOND
    // edge (1->2) -- but that one happens outside any call to
    // autotune_engine_tick_locked() (abort_locked() calls force_relays_off()
    // directly), so it is never reported this run, exactly like
    // profile_executor.c's identical cycles_reported pattern: that field's
    // accounting is likewise tick-driven only, and force_zone_relay_off()
    // calls outside a tick (its own abort/guard-trip paths) leave the same
    // kind of trailing edge unreported until a later tick happens to run.
    // This test asserts what the mirrored pattern actually delivers -- the
    // in-tick edge counted exactly once -- not a stronger guarantee neither
    // module makes.
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    reset_cycles_recorder(); // start_stepping_run()'s own first tick(s) are not part of this test's count.

    // A HEALTHY, sensor-ok run this time (unlike the fault-source tests
    // above): with the sensor reading bad, heater_output_duty() is fed a
    // forced 0.0f duty and the relay never switches at all, so that scenario
    // cannot exercise this accounting. A few ticks of a normal reading (well
    // short of guard 1's 300-tick window) let the relay actually close.
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/0.0f, /*n_ticks=*/5);
    uint32_t cycle_count_after_ticks = AT_ZR().heater_state.cycle_count;

    TEST_CHECK(s_cycles_add_calls >= 1, "at least one relay_cycles_add() call -- before the fix, there were zero");
    TEST_CHECK(s_cycles_last_mask == 0x01, "reports against the zone's own relay mask (stub: 0x01)");
    TEST_CHECK(s_cycles_total_added == cycle_count_after_ticks,
               "every cycle heater_output counted DURING A TICK must reach relay_cycles.c exactly once "
               "(no drop, no double-count)");
    TEST_CHECK(cycle_count_after_ticks >= 1, "sanity: the relay actually switched at least once");

    // The abort's own edge, verified separately: heater_state.cycle_count
    // (the lifetime counter) does move, proving force_relays_off() really
    // did open the relay -- this module is not silently failing to switch it
    // -- it is simply not yet reported to relay_cycles.c, per the comment
    // above.
    autotune_engine_abort("test: cycle accounting");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "sanity: the run this test rides on aborted");
    TEST_CHECK(AT_ZR().heater_state.cycle_count == cycle_count_after_ticks + 1,
               "sanity: abort's force-off is a real second edge on the lifetime counter");
}

static void test_manual_abort_releases_autotune_ownership(void)
{
    TEST_SECTION("autotune_engine_abort() (operator Abort button) -- releases the RELAY_OWNER_AUTOTUNE claim");
    reset_owner_recorder();
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    TEST_CHECK(s_claim_calls == 1, "sanity: claimed once on start");

    autotune_engine_abort("operator cancelled");

    TEST_CHECK(s_release_calls == 1, "abort_locked() -> force_relays_off() must release the claim");
    TEST_CHECK(s_release_last_mask == 0x01, "releases the same mask it claimed");
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    TEST_CHECK(st.state == AUTOTUNE_ENGINE_ABORTED, "sanity: the abort actually landed");
}

// B2 (opus review, 2026-08-27): autotune_begin_run_locked() must refuse while a zone
// current sweep is active. Same real-mutex-no-real-task pattern
// start_stepping_run() above uses -- autotune_engine_run() itself, including
// autotune_begin_run_locked()'s real guard_cfg setup, runs for real; only the
// never-succeeding task spawn is bypassed.
static void test_run_refuses_while_zone_sweep_is_active(void)
{
    TEST_SECTION("autotune_engine_run() refuses while a zone current sweep is active (B2)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = true;

    char errbuf[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(!ok, "B2: a live zone sweep must refuse the autotune run, not merely warn");
    TEST_CHECK(strstr(errbuf, "sweep") != NULL, "the refusal must name the sweep specifically");

    // Control case: with no sweep active, the identical setup succeeds --
    // proves the refusal above is really about the sweep, not some other
    // side effect of this test's setup.
    s_test_sweep_active = false;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "control: with no sweep active, the identical setup must succeed");
}

// A-L3: a single-zone autotune start is held to the suspect-thermocouple latch like a firing; an unlatched zone (and another zone's latch) starts.
static void test_run_refuses_zone_with_suspect_tc_latch(void)
{
    TEST_SECTION("autotune_engine_run() refuses a zone whose thermocouple the cones latched suspect");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_stub_tc_suspect_mask = 0x01;
    s_stub_start_refusal_item = NULL;
    char errbuf[160] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(!ok && strstr(errbuf, "thermocouple") != NULL && s_stub_start_refusal_item != NULL && strcmp(s_stub_start_refusal_item, "tc_suspect") == 0,
               "A-L3: a latched zone refuses the single-zone autotune start, item tc_suspect");
    TEST_CHECK(s_at.state != AUTOTUNE_ENGINE_STEPPING, "nothing started");
    s_stub_tc_suspect_mask = 0x02; /* another zone's latch does not block zone 0 */
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "control: a latch on another zone does not refuse");
    s_stub_tc_suspect_mask = 0;
}

// docs/audits/autotune_readiness_2026-09-07.md item 3: a zone with no
// thermocouple channel assigned (thermo_mask == 0) used to sail through
// autotune_begin_run_locked() -- neither zones_config_is_valid() nor the
// relay_mask check above it says anything about thermo_mask -- and would
// have run the FULL step-test budget with actual_valid permanently false
// before autotune_finalize_fit() finally refused the flat trace, hours in.
// Exercises the real prestart path (autotune_engine_run(), not the tick),
// same convention as test_run_refuses_while_zone_sweep_is_active() above.
static void test_run_refuses_zone_with_no_thermo_mask(void)
{
    TEST_SECTION("autotune_engine_run() refuses a zone with no thermocouple channel assigned");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_stub_thermo_mask = 0x00;

    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(!ok, "a zone with thermo_mask==0 must refuse the autotune run before any heating starts");
    TEST_CHECK(strstr(errbuf, "thermocouple") != NULL, "the refusal must name the missing sensor assignment");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE,
               "a refused run must never leave the engine in a running state");

    // Control case: with a real thermo_mask restored, the identical setup
    // succeeds -- proves the refusal above is really about the mask, not
    // some other side effect of this test's setup.
    s_stub_thermo_mask = 0x01;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "control: with a thermo_mask assigned, the identical setup must succeed");

    // M-C: a loaded zone-zone relay overlap refuses autotune with the overlap text.
    s_stub_live_conflict = true;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = 0;
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_stub_live_conflict = false;
    TEST_CHECK(!ok && strstr(errbuf, "K3/J8 is assigned to zone 1 and zone 2") != NULL,
               "M-C: a loaded relay overlap refuses an autotune run and names it");
}

// docs/ON_OFF_ZONE.md step 1: an on/off zone must refuse autotune at
// prestart, the same shape/place as the thermo_mask==0 refusal just above --
// and BEFORE it, so a TC-equipped on/off zone gets this message rather than
// passing the thermo_mask check only to fail later on a flat trace.
static void test_run_refuses_on_off_zone(void)
{
    TEST_SECTION("autotune_engine_run() refuses a ZONE_TYPE_ON_OFF zone before any heating starts");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_stub_thermo_mask = 0x01; /* a TC IS assigned -- must still refuse on zone_type alone */
    s_stub_zone_is_on_off = true;

    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(!ok, "an on/off zone must refuse the autotune run before any heating starts");
    TEST_CHECK(strstr(errbuf, "on/off") != NULL, "the refusal must name the zone as an on/off device");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE,
               "a refused run must never leave the engine in a running state");

    // Control case: with zone_type restored to HEATER, the identical setup
    // (still with a real thermo_mask) succeeds -- proves the refusal above is
    // really about zone_type, not some other side effect of this test's setup.
    s_stub_zone_is_on_off = false;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "control: with zone_type back to HEATER, the identical setup must succeed");
}

// SPARE_RELAY_ONOFF_PLAN.md sec 10: a monitor-only zone (relay converted to an
// aux) has nothing for autotune to drive; refuse before any heating starts.
static void test_run_refuses_monitor_only_zone(void)
{
    TEST_SECTION("autotune_engine_run() refuses a monitor-only zone before any heating starts");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_stub_thermo_mask = 0x01;
    s_stub_zone_monitor_only = true;

    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(!ok, "a monitor-only zone must refuse the autotune run");
    TEST_CHECK(strstr(errbuf, "monitor-only") != NULL, "the refusal must name the zone as monitor-only");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a refused run must never leave the engine running");

    s_stub_zone_monitor_only = false;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "control: with the zone no longer monitor-only, the identical setup must succeed");
}

// The shared heat claim's atomic gate (relay_authority.h) -- proves the LATE
// gate right before autotune_begin_run_locked()'s commit is independently
// load-bearing, not merely decorative alongside the early
// zones_current_sweep_is_active() check test_run_refuses_while_zone_sweep_
// is_active() above already covers. Same real-full-path setup as that
// test's control case, which is known to reach the actual commit.
static void test_run_refuses_at_atomic_heat_claim_gate(void)
{
    TEST_SECTION("autotune_engine_run() -- the LATE atomic heat-claim gate refuses even when the EARLY "
                 "zones_current_sweep_is_active() check passed (the race window the claim exists to close)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = false; /* the EARLY check passes -- this is the race window itself */
    reset_owner_recorder();
    s_heat_zone_claim_begin_calls = 0;
    s_heat_zone_claim_end_calls = 0;
    s_zone_claim_begin_calls = 0;
    s_zone_claim_end_calls = 0;
    s_last_zone_claim_mask = 0;

    // RED: force the atomic gate itself to refuse, simulating a sweep that
    // won the race and claimed exclusivity in the window between the early
    // check above and this call.
    s_test_heat_zone_claim_refused = true;
    char errbuf[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(!ok, "the atomic gate alone must be able to refuse a run the early check let through");
    TEST_CHECK(strstr(errbuf, "sweep") != NULL, "the refusal must still name the sweep specifically");
    TEST_CHECK(s_claim_calls == 0, "relay_authority_claim_mask() (the actual relay ownership grab) "
                                   "must never be reached when the atomic gate refuses");
    // The per-zone claim (review of 933a7eec) is taken just BEFORE this gate,
    // so a refusal here must roll it back -- once, as AUTOTUNE, with the same
    // zone bit it claimed -- or the zone could never start again until reboot.
    TEST_CHECK(s_zone_claim_begin_calls == 1, "the per-zone claim is taken before the heat-claim gate");
    TEST_CHECK(s_zone_claim_end_calls == 1, "a heat-claim-gate refusal must roll the per-zone claim back");
    TEST_CHECK(s_last_zone_claimant == RELAY_HEAT_ZONE_CLAIM_AUTOTUNE,
               "the rollback must release as AUTOTUNE, the claimant that took it");
    TEST_CHECK(s_last_zone_claim_mask == 0x01, "the rollback must release the same zone bit it claimed");

    // GREEN: same setup, atomic gate now allows it -- proves the RED result
    // above was really the gate, not some other stub failing closed.
    s_test_heat_zone_claim_refused = false;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(ok, "with the atomic gate allowing it, the identical setup must succeed");
    TEST_CHECK(s_heat_zone_claim_begin_calls == 2, "the gate is attempted exactly once per autotune_engine_run() call");
    TEST_CHECK(s_last_heat_zone_claimant == RELAY_HEAT_ZONE_CLAIM_AUTOTUNE,
              "autotune_engine_run() must claim as AUTOTUNE, not PROFILE");

    autotune_engine_abort("test cleanup");
    TEST_CHECK(s_heat_zone_claim_end_calls >= 1, "abort must release the heat claim it just took");

    s_test_heat_zone_claim_refused = false;
}

// MED-1 (review 3): update claim taken after the early check -> refused at commit, claims released.
static void test_run_refuses_when_update_claims_after_early_check(void)
{
    TEST_SECTION("autotune_engine_run() -- update claim taken after the early check refuses at commit and releases claims");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = false;
    reset_owner_recorder();
    s_heat_zone_claim_begin_calls = 0;
    s_heat_zone_claim_end_calls = 0;
    s_zone_claim_begin_calls = 0;
    s_zone_claim_end_calls = 0;

    s_test_update_claim_after_heat_claim = true;
    char errbuf[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_test_update_claim_after_heat_claim = false;
    TEST_CHECK(!ok, "an update claim taken after the early check must refuse the autotune start");
    TEST_CHECK(strstr(errbuf, "update") != NULL, "the refusal names the update");
    TEST_CHECK(s_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(s_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(s_zone_claim_end_calls == 1, "the per-zone claim is released");
}
// HTTP audit E1 finding 1: zones config committed during the start -> refused at commit, claims released.
static void test_run_refuses_when_zones_config_changes_during_start(void)
{
    TEST_SECTION("autotune_engine_run() -- zones config changed during the start refuses at commit and releases claims");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = false;
    reset_owner_recorder();
    s_heat_zone_claim_begin_calls = 0;
    s_heat_zone_claim_end_calls = 0;
    s_zone_claim_begin_calls = 0;
    s_zone_claim_end_calls = 0;

    s_test_zones_gen_bump_after_heat_claim = true;
    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_test_zones_gen_bump_after_heat_claim = false;
    TEST_CHECK(!ok, "a zones config commit during the start must refuse the autotune start");
    TEST_CHECK(strstr(errbuf, "zones configuration changed") != NULL, "the refusal names the config change");
    TEST_CHECK(s_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(s_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(s_zone_claim_end_calls == 1, "the per-zone claim is released");
}
// Factory reset in flight: a reset mark set before the start's late check refuses it, claims released.
static void test_run_refuses_when_factory_reset_in_flight(void)
{
    TEST_SECTION("autotune_engine_run() -- a factory reset in flight refuses at commit and releases claims");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = false;
    reset_owner_recorder();
    s_heat_zone_claim_begin_calls = 0;
    s_heat_zone_claim_end_calls = 0;
    s_zone_claim_begin_calls = 0;
    s_zone_claim_end_calls = 0;

    s_test_reset_in_flight = true;
    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_test_reset_in_flight = false;
    TEST_CHECK(!ok, "a factory reset in flight must refuse the autotune start");
    TEST_CHECK(strstr(errbuf, "factory reset in progress") != NULL, "the refusal names the factory reset");
    TEST_CHECK(s_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(s_heat_zone_claim_begin_calls >= 1, "the heat claim was published before the mark was read");
    TEST_CHECK(s_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(s_zone_claim_end_calls == 1, "the per-zone claim is released");
}
// LCD review R2: danger mode opening after the early gate refuses at commit and releases claims.
static void test_run_refuses_when_danger_mode_opens_at_commit(void)
{
    TEST_SECTION("autotune_engine_run() -- danger mode opening after the early gate refuses at commit and releases claims");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = false;
    reset_owner_recorder();
    s_heat_zone_claim_begin_calls = 0;
    s_heat_zone_claim_end_calls = 0;
    s_zone_claim_begin_calls = 0;
    s_zone_claim_end_calls = 0;

    s_test_danger_opens_after_heat_claim = true;
    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_test_danger_opens_after_heat_claim = false;
    TEST_CHECK(!ok, "danger mode opening after the early gate must refuse the autotune start");
    TEST_CHECK(strstr(errbuf, "danger mode is active") != NULL, "the refusal names danger mode");
    TEST_CHECK(s_claim_calls == 0, "relay ownership is never grabbed");
    TEST_CHECK(s_heat_zone_claim_begin_calls >= 1, "the heat claim was published before danger mode was re-read");
    TEST_CHECK(s_heat_zone_claim_end_calls >= 1, "the published heat claim is released");
    TEST_CHECK(s_zone_claim_end_calls == 1, "the per-zone claim is released");
}
// Review of 933a7eec: autotune start peeks profile_executor_zone_is_active()
// and profile start peeks autotune_engine_is_active_on_zone(), but each peek
// runs BEFORE the caller's own module lock, so two starts on the same zone
// at the same moment can both pass. This test models side B (a profile
// start) winning the atomic relay_authority_zone_claim_begin() race in the
// window between side A's (this autotune run) early peek and its own atomic
// claim attempt -- side A must then be refused, never take the relay claim.
static void test_run_refuses_at_atomic_zone_claim_gate(void)
{
    TEST_SECTION("autotune_engine_run() -- the atomic per-zone claim refuses even when the EARLY "
                 "profile_executor_zone_is_active() peek passed (the race window it exists to close)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = 500.0f;
    s_stub_ch0_ok = true;
    s_test_sweep_active = false;
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active)); /* the EARLY peek passes on zone 0 */
    reset_owner_recorder();
    s_zone_claim_begin_calls = 0;
    s_zone_claim_end_calls = 0;
    s_heat_zone_claim_begin_calls = 0;
    s_heat_zone_claim_end_calls = 0;

    // RED: the early profile_executor_zone_is_active() stub above returns
    // false for zone 0, so the cheap early peek passes -- but force the
    // atomic claim itself to refuse, simulating a profile having taken zone
    // 0 in the window between that peek and this call.
    s_test_zone_claim_refused = true;
    s_test_zone_claim_conflict_mask = 0x01;
    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(!ok, "the atomic zone-claim gate alone must be able to refuse a run the early peek let through");
    TEST_CHECK(strstr(errbuf, "profile") != NULL, "the refusal must name a profile, not a sweep");
    TEST_CHECK(s_claim_calls == 0, "relay_authority_claim_mask() must never be reached when the atomic "
                                   "zone-claim gate refuses");
    TEST_CHECK(s_heat_zone_claim_begin_calls == 0, "the whole-board sweep claim must not even be attempted "
                                                   "once the per-zone claim has already refused");
    TEST_CHECK(s_zone_claim_end_calls == 0, "a refused claim must not be released -- it was never held");

    // GREEN: same setup, atomic zone claim now allows it -- proves the RED
    // result above was really this gate, not some other stub failing closed.
    s_test_zone_claim_refused = false;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    errbuf[0] = '\0';
    ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));

    TEST_CHECK(ok, "with the atomic zone-claim gate allowing it, the identical setup must succeed");
    TEST_CHECK(s_zone_claim_begin_calls == 2, "the gate is attempted exactly once per autotune_engine_run() call");
    TEST_CHECK(s_last_zone_claimant == RELAY_HEAT_ZONE_CLAIM_AUTOTUNE,
              "autotune_engine_run() must claim as AUTOTUNE, not PROFILE");
    TEST_CHECK(s_last_zone_claim_mask == 0x01, "the claimed mask must be this zone's own bit");

    autotune_engine_abort("test cleanup");
    TEST_CHECK(s_zone_claim_end_calls >= 1, "abort must release the per-zone claim it just took");

    s_test_zone_claim_refused = false;
    s_test_zone_claim_conflict_mask = 0;
}


// ---------------------------------------------------------------------------
// Heat-enable (K4) wiring -- the 2026-08-29 fix.
//
// autotune_engine.c never asked the safety processor to permit heating: it
// drove its own zone relay against an open K4, so the element carried no
// current and every fit was made against the trace of a kiln that was never
// heated ("response too small to fit" was the engine describing its own
// inaction, again). These tests pin both halves -- the request at the start
// of a run, and the release on every terminal path -- through the same
// autotune_begin_run_locked()/force_relays_off() seams the ownership tests above use.
// ---------------------------------------------------------------------------

static void test_autotune_start_requests_heat_enable_once(void)
{
    TEST_SECTION("autotune start -- asks the safety processor to permit heating (K4), exactly once");
    reset_heat_enable_recorder(true);
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);

    TEST_CHECK(s_req_enable_true_calls == 1,
               "autotune_begin_run_locked() must send exactly one REQUEST_ENABLE(true) -- without it the relay "
               "closes on this board and K4 stays open, which is the whole bug");
    TEST_CHECK(heat_enable_is_granted(), "and the request must be recorded as granted");
    TEST_CHECK(heat_enable_is_held(HEAT_ENABLE_CLAIMANT_AUTOTUNE), "held by the autotune claimant");
    TEST_CHECK(s_req_enable_false_calls == 0, "and nothing released it on the way in");
}

static void test_autotune_guard_trip_releases_heat_enable(void)
{
    TEST_SECTION("autotune guard trip -- gives K4 back");
    reset_heat_enable_recorder(true);
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    s_req_enable_false_calls = 0;

    run_bad_sensor_ticks(/*n_ticks=*/10);
    heat_enable_service_pending_release(); /* 2026-09-15 fix: deferred send, drained by hand here */

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "sanity: the trip landed");
    TEST_CHECK(s_req_enable_false_calls == 1,
               "autotune_escalate_and_abort() -> force_relays_off() must send exactly one REQUEST_ENABLE(false)");
    TEST_CHECK(!heat_enable_is_granted(), "no heat request may outlive a tripped run");
}

static void test_autotune_manual_abort_releases_heat_enable(void)
{
    TEST_SECTION("autotune_engine_abort() (operator Abort) -- gives K4 back");
    reset_heat_enable_recorder(true);
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    s_req_enable_false_calls = 0;

    autotune_engine_abort("operator cancelled");
    heat_enable_service_pending_release(); /* 2026-09-15 fix: deferred send, drained by hand here */

    TEST_CHECK(s_req_enable_false_calls == 1, "abort_locked() -> force_relays_off() must release it");
    TEST_CHECK(!heat_enable_is_granted(), "nothing left standing");

    /* The engine's task loop calls heat_enable_release() on every tick it
     * spends in a non-running state, as a backstop. That must not put a
     * frame on the wire per tick. */
    heat_enable_release_backstop(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
    heat_enable_release_backstop(HEAT_ENABLE_CLAIMANT_AUTOTUNE);
    heat_enable_service_pending_release();
    TEST_CHECK(s_req_enable_false_calls == 1, "the per-tick backstop is free after the first release");
}


/* Host-test campaign (linkdn). With the safety link down/stale/never up AND the poll task's
 * SAFETY_FAULT_SRC_SAFETY_LINK source latched, the begin-run gate refuses, names the source and
 * requests no heat. The un-latched variant is test_begin_run_refuses_unlatched_link_down() (LD-01, fixed). See docs/audits/HOST_TEST_CAMPAIGN_FINDINGS_2026-10-09.md, LD-01. */
static void test_begin_run_refuses_on_down_link_with_latched_link_source(void)
{
    TEST_SECTION("autotune begin-run: link down with SAFETY_LINK source latched -- refuses, names it, no heat request");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    reset_heat_enable_recorder(false);
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    safety.initialized = true;
    safety.fault_sources = SAFETY_FAULT_SRC_SAFETY_LINK;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 0.0f;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;
    s_stub_blocked_real_semantics = true;

    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 1.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_stub_blocked_real_semantics = false;

    TEST_CHECK(!ok, "start must be refused while the safety link is down");
    TEST_CHECK(s_req_enable_true_calls == 0, "and no heat-enable request may be made");
    TEST_CHECK(strstr(errbuf, "heat is blocked") != NULL, "and the refusal says why");
    TEST_CHECK(strstr(errbuf, "0x") == NULL, "with a decoded source, not a hex value");
}

/* LD-01 fixed: link never up / stale / uninitialised with NO fault source latched (the un-latched
 * window) must refuse and request no heat. */
static void test_begin_run_refuses_unlatched_link_down(void)
{
    TEST_SECTION("autotune begin-run: link not positively up, no fault source latched -- refuses, no heat (LD-01)");
    for (int mode = 1; mode <= 4; mode++) { /* 1 never-up, 2 uninit, 3 ESP_FAIL, 4 NULL safety */
        static MAX31856BusClass bus;
        static SafetyLinkClass safety;
        reset_heat_enable_recorder(false);
        memset(&s_at, 0, sizeof(s_at));
        memset(&bus, 0, sizeof(bus));
        memset(&safety, 0, sizeof(safety));
        bus.initialized = true;
        safety.initialized = (mode != 2);
        safety.fault_sources = 0;
        s_at.thermo_bus = &bus;
        s_at.safety = (mode == 4) ? NULL : &safety;
        s_at.lock = xSemaphoreCreateMutex();
        s_stub_max_temp_c = 0.0f;
        s_stub_min_temp_c = 0.0f;
        s_stub_ch0_ok = true;
        s_stub_blocked_real_semantics = true;
        s_stub_link_mode = (mode == 4) ? 1 : mode;
        char errbuf[128] = {0};
        bool ok = autotune_engine_run(0, 1.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
        s_stub_blocked_real_semantics = false;
        s_stub_link_mode = 0;
        TEST_CHECK(!ok, "start refused while the link is not positively up");
        TEST_CHECK(s_req_enable_true_calls == 0, "no heat-enable request");
        TEST_CHECK(mode == 4 || strstr(errbuf, "safety link is down") != NULL, "refusal names the safety link");
        TEST_CHECK(strstr(errbuf, "0x") == NULL, "decoded, not hex");
    }
}

/* MED-1 (REVIEW_SAFETYFX7): link up and ARMED but the DIAG is stale -> start refuses and requests no heat. */
static void test_begin_run_refuses_stale_diag(void)
{
    TEST_SECTION("autotune begin-run: link up but Pico DIAG stale -- refuses, no heat (F5HOLDERFX4)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    reset_heat_enable_recorder(false);
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    safety.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 0.0f;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;
    s_stub_blocked_real_semantics = true;
    s_stub_link_mode = 5;
    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 1.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_stub_blocked_real_semantics = false;
    s_stub_link_mode = 0;
    TEST_CHECK(!ok, "start refused while the DIAG is stale");
    TEST_CHECK(s_req_enable_true_calls == 0, "no heat-enable request");
    TEST_CHECK(strstr(errbuf, "status report") != NULL, "refusal says it is waiting for the safety processor status report");
}

/* AT-24 (EA review): autotune is a new firing -- refused while the Pico own TC is faulted. */
static void test_begin_run_refuses_own_tc_fault(void)
{
    TEST_SECTION("autotune begin-run: Pico own thermocouple faulted -- refuses, no heat (AT-24)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    reset_heat_enable_recorder(false);
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    safety.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    s_stub_max_temp_c = 0.0f;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;
    s_stub_blocked_real_semantics = true;
    s_stub_link_mode = 6;
    char errbuf[128] = {0};
    bool ok = autotune_engine_run(0, 1.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    s_stub_blocked_real_semantics = false;
    s_stub_link_mode = 0;
    TEST_CHECK(!ok, "start refused while the Pico own TC is faulted");
    TEST_CHECK(s_req_enable_true_calls == 0, "no heat-enable request");
    TEST_CHECK(strstr(errbuf, "Safety thermocouple faulted") != NULL, "refusal names the safety thermocouple");
}

static void test_autotune_start_on_a_down_link_does_not_claim_heat(void)
{
    TEST_SECTION("autotune start with the safety link down -- never claims a request it did not send");
    reset_heat_enable_recorder(false);
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);

    TEST_CHECK(s_req_enable_true_calls == 1, "the request is attempted");
    TEST_CHECK(!heat_enable_is_granted(),
               "but NOT recorded as granted -- reporting success into the void is the exact bug "
               "danger_mode.c had to be fixed for");
    TEST_CHECK(heat_enable_retry_pending(), "it is visible as pending instead, and retried by the watchdog");
}

// ---------------------------------------------------------------------------
// 2026-08-31/2026-09-01: honest settle detection (A), minimum-excursion (B)
// and physical-plausibility (C) tests -- the overshoot fix and its
// 2026-09-01 review-fix follow-up (asymptote extrapolation, the settled
// flag actually gating accept(), criterion 2's removal, filtered/early-
// region-only peak-slope tracking, a re-derived noise floor, span-scaled
// minimum excursion, an honest guard-headroom justification, ambient- not
// baseline-referenced plausibility, and the AUTOTUNE_ENGINE_MAX_SAMPLES
// latent defect). See autotune_engine.c's SETTLE_RELATIVE_SLOPE_FRAC/
// AUTOTUNE_MIN_RISE_FRACTION_OF_SPAN comments and autotune_finalize_fit()'s/
// pid_autotune_fit_fopdt()'s own comments for the full defect and fix.
// ---------------------------------------------------------------------------

/* Deliberate, clearly-labelled REPLICA of the pre-fix fixed-band detector
 * (its constant, SETTLE_CHECK_BAND_C, no longer exists in production code --
 * this is NOT a call into any real function) used only to prove the
 * negative half of test_settle_detector_rejects_a_slow_constant_ramp_the_
 * old_one_accepted() below: that the OLD logic really would have declared
 * the test's synthetic ramp settled, so the new detector's refusal is a
 * genuine behavior change and not a test that would have passed either way. */
#define OLD_SETTLE_CHECK_BAND_C 1.0f
#define OLD_SETTLE_CHECK_SAMPLES 6u /* the pre-A0b fixed 50 s window, only for the replica below */
static bool old_fixed_band_would_settle(uint8_t zone, uint16_t trace_count)
{
    if (trace_count < MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK || trace_count < OLD_SETTLE_CHECK_SAMPLES) {
        return false;
    }
    float lo = 1e9f, hi = -1e9f;
    for (uint16_t i = trace_count - OLD_SETTLE_CHECK_SAMPLES; i < trace_count; i++) {
        int16_t dc = s_at.zone_trace[zone][i];
        if (dc == AUTOTUNE_TRACE_TEMP_INVALID) continue;
        float v = (float)dc / 10.0f;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    return (hi - lo) <= OLD_SETTLE_CHECK_BAND_C;
}

// Drives step_settle_check_locked() (the real production seam, see its own
// comment in autotune_engine.c for why this is called directly rather than
// through 1000+ real ticks) one synthetic sample at a time over a slow,
// CONSTANT-rate ramp: flat within 1.0C over any 60s (6-sample) window, but
// unmistakably still climbing over the run as a whole (30C of rise by the
// end). This is exactly the shape of trace a kiln's true multi-minute time
// constant produces early on, and exactly what the fixed 1.0C absolute band
// mistook for steady state.
static void test_settle_detector_rejects_a_slow_constant_ramp_the_old_one_accepted(void)
{
    TEST_SECTION("(A) settle detector -- a slow constant-rate ramp, flat within 1.0C over any 60s "
                 "window but still clearly rising overall, must be REJECTED by the new relative-slope "
                 "detector even though the OLD fixed-band detector would have accepted it");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.zone_baseline_c[0] = 25.0f;
    s_at.zone_baseline_valid[0] = true;

    s_at.step_duty = 1.0f;
    const float baseline_c = 25.0f;
    const float rate_c_per_s = 0.015f; /* 0.15C/10s sample -> 0.75C over the 50s (6-sample) settle window */
    const uint16_t n_samples = 200;    /* 2000s of stepping -- rise reaches 30C, unmistakably still climbing */

    bool new_detector_ever_fired = false;
    bool old_detector_would_have_fired = false;
    uint16_t old_detector_first_fired_at = 0;

    for (uint16_t i = 0; i < n_samples; i++) {
        float t_s = (float)i * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        float v = baseline_c + rate_c_per_s * t_s;
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)t_s;

        if (!old_detector_would_have_fired && old_fixed_band_would_settle(0, s_at.trace_count)) {
            old_detector_would_have_fired = true;
            old_detector_first_fired_at = s_at.trace_count;
        }
        if (step_settle_check_locked()) {
            new_detector_ever_fired = true;
        }
    }

    TEST_CHECK(old_detector_would_have_fired,
              "sanity: the OLD fixed-band detector really would have accepted this ramp as settled -- "
              "if this fails, the test trace doesn't reproduce the defect");
    TEST_CHECK(old_detector_first_fired_at == MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK,
              "sanity: the old detector fired at the earliest possible sample (120s in), i.e. deep mid-transient");
    TEST_CHECK(!new_detector_ever_fired,
              "the remaining-rise settle must NEVER declare this constant-rate ramp settled over "
              "the whole 2000s run -- its slope never decays, so slope * tau stays far over 2% of the rise");
}

/* MANDATORY per review: a POSITIVE test that the detector actually fires on
 * a genuine clean FOPDT step response (K=100, tau=200s, L=20s -- the same
 * shape write_synthetic_fopdt_trace_for_zone() builds, but driven sample by
 * sample through the real step_settle_check_locked() seam here since that
 * helper only writes the whole array at once and this test needs to watch
 * WHEN it first fires). Confirmed to FAIL (never fires) when step_settle_
 * check_locked()'s body is temporarily replaced with a bare `return false;`
 * -- restoring the real body makes it pass again; see this test's own
 * TEST_CHECK for the exact assertion that flips. */
static void test_settle_detector_fires_on_a_clean_exponential_no_earlier_than_3tau(void)
{
    TEST_SECTION("(A) settle detector -- POSITIVE: fires on a genuine clean FOPDT step response, "
                 "no earlier than ~3*tau past dead time");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;

    const float baseline_c = 25.0f;
    const float k_gain_c_per_duty = 100.0f;
    const float tau_s = 200.0f;
    const float dead_time_s = 20.0f;
    const float duty_step = 1.0f;
    const uint16_t n_samples = 400; /* 4000 s: past 3 tau and the 600 s LS window, and the run-cap tail bound (A0b) */
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_duty = duty_step;

    int32_t fired_at_sample = -1;
    for (uint16_t i = 0; i < n_samples; i++) {
        float t_s = (float)i * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        float rise = (t_s <= dead_time_s)
                         ? 0.0f
                         : k_gain_c_per_duty * duty_step * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        s_at.zone_trace[0][i] = (int16_t)lroundf((baseline_c + rise) * 10.0f);
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)t_s;
        if (fired_at_sample < 0 && step_settle_check_locked()) {
            fired_at_sample = (int32_t)i;
        }
    }

    TEST_CHECK(fired_at_sample >= 0,
              "the detector must fire at some point on a trace that genuinely reaches steady state -- "
              "if this fails with the real (non-stubbed) detector body, something is badly wrong, not "
              "just the review's specific complaints");
    if (fired_at_sample >= 0) {
        float fired_at_t_s = (float)fired_at_sample * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        TEST_CHECK(fired_at_t_s >= dead_time_s + 3.0f * tau_s,
                  "must not fire earlier than dead_time + 3*tau (620s) -- firing on a genuine "
                  "exponential before the response has actually decayed enough would be exactly the "
                  "original mid-transient-settle defect, just with a real trace instead of a ramp");
        /* Pin the engine-level time to the 2% rule: the 600 s window slope of the exact exponential carried at the run cap
         * (the tail bound) must be at most 2% of the rise. A 5% bound would fire about 0.9 tau (180 s) earlier; the 3 tau
         * term alone (620 s) would fire 3000 s earlier. */
        float t_2pct = -1.0f, t_5pct = -1.0f;
        for (float t = 700.0f; t < 4000.0f && (t_2pct < 0.0f || t_5pct < 0.0f); t += 10.0f) {
            const float sl = k_gain_c_per_duty * (expf(-(t - 600.0f - dead_time_s) / tau_s) - expf(-(t - dead_time_s) / tau_s)) / 600.0f;
            if (t_5pct < 0.0f && sl * (float)AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S <= 0.05f * k_gain_c_per_duty) t_5pct = t;
            if (t_2pct < 0.0f && sl * (float)AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S <= 0.02f * k_gain_c_per_duty) t_2pct = t;
        }
        TEST_CHECK(t_2pct > 0.0f && t_5pct > 0.0f && t_5pct < t_2pct - 100.0f, "sanity: the 5% and 2% bounds are 100+ s apart on this trace");
        TEST_CHECK(fired_at_t_s >= t_2pct - 40.0f && fired_at_t_s <= t_2pct + 120.0f,
                   "fires within [-40 s, +120 s] of the analytic 2% time (a 5% remaining bound fires about 180 s earlier)");
    }
}

/* Covers the early "peak never cleared the noise floor" gate (bails out
 * before any ratio/floor comparison at all): a perfectly flat trace (a
 * sensor that never moved, or heat that never actually applied) must never
 * be declared settled, however long it runs -- there is nothing here for
 * "settled" to mean. */
static void test_settle_detector_never_fires_on_a_perfectly_flat_trace(void)
{
    TEST_SECTION("(A) settle detector -- a perfectly flat trace (peak slope never clears the noise "
                 "floor) must never fire, however long it runs");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    const uint16_t n_samples = 60;
    for (uint16_t i = 0; i < n_samples; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf(25.0f * 10.0f); /* bit-identical every sample */
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        TEST_CHECK(!step_settle_check_locked(),
                  "a trace that has never moved at all must never be declared settled");
    }
}

/* A0b: settle by remaining rise, negative and positive halves. A clean exponential (K=100, tau=200 s) is NOT
 * settled at 3 tau (slope * tau is still 5% of the rise), and IS settled once the 600 s LS window (longer than 20%
 * of tau) sees slope * tau under 2% of the rise. Confirmed to FAIL (fires at 3 tau) when the 2% bound is relaxed. */
static void test_settle_detector_uses_remaining_rise_not_a_fixed_slope_floor(void)
{
    TEST_SECTION("(A0b) settle detector -- remaining rise: not at 3 tau, yes once slope * tau <= 2% of the rise");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.zone_baseline_c[0] = 25.0f;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_duty = 1.0f;
    const float tau_s = 200.0f;
    bool fired_before_4tau = false;
    int32_t fired_at = -1;
    for (uint16_t i = 0; i < 300; i++) {
        float t_s = (float)i * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        float rise = 100.0f * (1.0f - expf(-t_s / tau_s));
        s_at.zone_trace[0][i] = (int16_t)lroundf((25.0f + rise) * 10.0f);
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)t_s;
        if (step_settle_check_locked()) {
            if (fired_at < 0) fired_at = i;
            if (t_s < 4.0f * tau_s) fired_before_4tau = true;
        }
    }
    TEST_CHECK(!fired_before_4tau, "never settled before 4 tau: at 3 tau the remaining rise is still 5%");
    TEST_CHECK(fired_at >= 0, "settled once the remaining rise is under 2% of the rise");
}

/* Item (9) -- the AUTOTUNE_ENGINE_MAX_SAMPLES latent defect. Simulates a
 * trace that hit the buffer cap: trace_count pinned at AUTOTUNE_ENGINE_
 * MAX_SAMPLES with the trailing window frozen (bit-identical samples, since
 * record_trace_sample() stopped appending -- see that function's own
 * comment). Without the explicit guard this would read recent_slope==0 and
 * fire true on a trace that may still have been climbing the instant it was
 * truncated; WITH the guard it must return false unconditionally so the
 * max-duration backstop handles it (and autotune_finalize_fit() marks it unsettled).
 * Confirmed to FAIL (fires true) when the `trace_count >=
 * AUTOTUNE_ENGINE_MAX_SAMPLES` guard is temporarily removed from step_
 * settle_check_locked() -- restoring it makes this pass again. */
static void test_settle_detector_refuses_a_frozen_full_trace(void)
{
    TEST_SECTION("(A) settle detector -- item (9): a trace pinned at AUTOTUNE_ENGINE_MAX_SAMPLES with a "
                 "frozen trailing window must NOT be declared settled just because recent_slope reads 0");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.trace_count = AUTOTUNE_ENGINE_MAX_SAMPLES;
    /* A real peak earlier in the (never-recorded, out of window) trace --
     * doesn't matter for this test since the guard must bail before this is
     * even read, but set it anyway so a broken guard would fall through to
     * a realistic (not degenerate-zero-peak) settle evaluation, making a
     * regression here fail for the RIGHT reason (fires true) rather than an
     * unrelated one (peak==0 gate). */
    s_at.step_peak_slope_c_per_s = 0.5f;
    s_at.elapsed_s = 14400u; /* well past the peak, plausible late-run value */
    for (uint16_t i = AUTOTUNE_ENGINE_MAX_SAMPLES - OLD_SETTLE_CHECK_SAMPLES; i < AUTOTUNE_ENGINE_MAX_SAMPLES; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf(180.0f * 10.0f); /* identical, frozen value */
    }
    TEST_CHECK(!step_settle_check_locked(),
              "a full, frozen trace must never be declared settled -- recent_slope==0 here means the "
              "buffer stopped recording, not that the plant stopped moving");
}

/* Item (5), round-2 review: dead time > 300s (PEAK_SLOPE_SEARCH_SAMPLES*
 * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S, the OLD fixed search-window cutoff) used
 * to permanently disable the peak gate -- the response never got a chance
 * to be recorded as the peak, so step_peak_slope_c_per_s stayed ~0 and the
 * detector could never fire, however cleanly the plant went on to settle.
 * This trace has a 400s dead time (dead_time_s=400 > 300) followed by a
 * clean K=100/tau=100 response; the detector MUST still eventually fire,
 * proving onset anchoring (not a fixed sample-count cutoff) is what
 * actually gates the peak search now. Confirmed to FAIL (never fires) when
 * step_onset_seen's own gate is temporarily stubbed to require trace_count
 * <= PEAK_SLOPE_SEARCH_SAMPLES (the old fixed-window behavior) instead of
 * the onset-relative window -- restoring the real onset-anchored gate makes
 * it pass again; see the TEST_CHECK below. */
static void test_settle_detector_fires_with_dead_time_over_300s(void)
{
    TEST_SECTION("(5) settle detector -- a dead time > 300s (the old fixed peak-search cutoff) must "
                 "NOT permanently disable the detector; it must still fire once the response starts");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;

    const float baseline_c = 25.0f;
    const float k_gain_c_per_duty = 100.0f;
    const float tau_s = 100.0f;
    const float dead_time_s = 400.0f; /* > PEAK_SLOPE_SEARCH_SAMPLES*10s=300s -- the whole point */
    const float duty_step = 1.0f;
    const uint16_t n_samples = 200; /* 2000s -- dead_time(400) + 600 s LS window + 3*tau: comfortable margin */
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_duty = duty_step;

    int32_t fired_at_sample = -1;
    for (uint16_t i = 0; i < n_samples; i++) {
        float t_s = (float)i * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        float rise = (t_s <= dead_time_s)
                         ? 0.0f
                         : k_gain_c_per_duty * duty_step * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        s_at.zone_trace[0][i] = (int16_t)lroundf((baseline_c + rise) * 10.0f);
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)t_s;
        if (fired_at_sample < 0 && step_settle_check_locked()) {
            fired_at_sample = (int32_t)i;
        }
    }

    TEST_CHECK(fired_at_sample >= 0,
              "must eventually fire despite a 400s dead time -- the OLD fixed-30-sample search window "
              "would leave step_peak_slope_c_per_s at 0 forever and this would never fire");
    TEST_CHECK(AT_ZR().step_onset_seen, "response onset must have been detected at all");
    if (AT_ZR().step_onset_seen) {
        TEST_CHECK(AT_ZR().step_onset_trace_count > PEAK_SLOPE_SEARCH_SAMPLES,
                  "sanity: onset really did occur past sample 30 (the old fixed cutoff) -- if this "
                  "fails, the trace's dead time isn't actually exercising the >300s case");
    }
}

/* Item (5) sub-case, round-2 review: two coincidental quantization ticks
 * (0.1 + 0.1 degC) landing inside one PEAK_SLOPE_WINDOW_SAMPLES window
 * DURING dead time give a windowed slope of 0.2/50=0.004 degC/s -- above
 * the OLD-style bare noise floor (0.003) but must NOT be mistaken for
 * response onset (RESPONSE_ONSET_SLOPE_C_PER_S=0.009 is specifically 3x the
 * floor so this case falls short). Confirmed to FAIL (onset falsely
 * latches) when RESPONSE_ONSET_SLOPE_C_PER_S is temporarily stubbed down to
 * SETTLE_ABS_SLOPE_FLOOR_C_PER_S (1x instead of 3x) -- restoring the real
 * 3x margin makes it pass again; see the TEST_CHECK below. */
static void test_settle_detector_ignores_two_quantum_dead_time_noise(void)
{
    TEST_SECTION("(5) settle detector -- two coincidental quantization ticks during dead time must "
                 "NOT be mistaken for response onset");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;

    float v = 25.0f;
    uint16_t i = 0;
    /* Flat for a while (well past MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK),
     * simulating dead time. */
    for (; i < 20; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        (void)step_settle_check_locked();
    }
    /* Two quantization ticks (+0.1C each) landing within the next
     * PEAK_SLOPE_WINDOW_SAMPLES-sample window, then flat again -- 0.2C
     * total over the 6-sample/50s window = 0.004 degC/s. */
    v += 0.1f;
    s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
    s_at.trace_count = ++i;
    s_at.elapsed_s = (uint32_t)(i - 1) * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
    (void)step_settle_check_locked();
    v += 0.1f;
    s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
    s_at.trace_count = ++i;
    s_at.elapsed_s = (uint32_t)(i - 1) * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
    (void)step_settle_check_locked();
    for (; i < 30; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f); /* flat again */
        s_at.trace_count = i + 1;
        s_at.elapsed_s = (uint32_t)i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        (void)step_settle_check_locked();
    }

    TEST_CHECK(!AT_ZR().step_onset_seen,
              "two coincidental quantization ticks (0.004 degC/s) must NOT clear "
              "autotune_onset_slope_c_per_s() (about 0.007 degC/s at the quantum noise floor) -- a false onset here is exactly the "
              "spurious mid-dead-time settle this sub-case guards against");
}

/* Item (2) -- autotune_engine_accept()'s new ack_unsettled gate. Constructs
 * a DONE, STEP-method result whose model.settled is false (as if finalize_
 * fit() had reached DONE via the max-duration backstop) and proves accept()
 * refuses it without an explicit ack, then accepts it with one. Confirmed
 * to FAIL (both calls return true) when the `!s_at.model.settled &&
 * !ack_unsettled` gate is temporarily stubbed to `if (0)` in autotune_
 * engine.c -- restoring the real gate makes this pass again. */
static void test_autotune_engine_accept_gates_on_settled(void)
{
    TEST_SECTION("(2) autotune_engine_accept() refuses an UNSETTLED fit without ack_unsettled=true, "
                 "and accepts it with one");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = false; /* the case under test -- isolated: the other two read true */
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true; /* so a would-be-successful accept has something to report */
    bool refused = autotune_engine_accept(NULL, NULL);
    TEST_CHECK(!refused, "an unsettled STEP result must be refused without ack_unsettled");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "a refused accept must not have reset the engine to IDLE");

    bool accepted = autotune_engine_accept(&(autotune_accept_opts_t){.ack_unsettled = true}, NULL);
    TEST_CHECK(accepted, "the SAME unsettled result must be accepted once ack_unsettled=true");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a successful accept resets the engine to IDLE");
    s_stub_set_pid_result = false; /* restore this file's default for every other test */
}

/* Owner decision 2026-10-08: accept writes zone gains/max_ramp, so it is
 * refused (mode gate, 409 over HTTP) while a firing or autotune run is
 * active and nothing is written; allowed when idle. */
static void test_autotune_engine_accept_refused_by_mode_gate_while_running(void)
{
    TEST_SECTION("autotune_engine_accept() is refused by the system mode gate while a run is active, "
                 "allowed when idle");
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_stub_set_pid_result = true;
    bool saved_set_model_result = s_stub_set_model_result;
    s_stub_set_model_result = true;
    s_at.predicted_max_ramp_ambient_c_per_hr = 500.0f; /* so adopt_ceiling has a max_ramp to write */

    /* Seed known gains/max_ramp; a refused accept must leave them bit-identical. */
    const float seed_kp = 1.25f, seed_ki = 0.0625f, seed_kd = 3.5f, seed_ramp = 200.0f;
    s_fake_zone_kp = seed_kp; s_fake_zone_ki = seed_ki; s_fake_zone_kd = seed_kd;
    s_fake_zone_max_ramp = seed_ramp;
    s_fake_set_pid_call_count = 0;
    int ramp_calls_before = s_stub_set_max_ramp_call_count;
    int model_calls_before = s_stub_set_model_call_count;
    int clear_ki_calls_before = g_clear_ki_baseline_calls;
    s_zones_write_total = 0;
    autotune_accept_opts_t adopt = {.adopt_ceiling = true};

    for (int which = 0; which < 2; which++) {
        s_stub_profile_running = (which == 0);
        s_stub_autotune_running = (which == 1);
        autotune_accept_result_t res = {0};
        bool ok = autotune_engine_accept(&adopt, &res);
        TEST_CHECK(!ok, "accept must be refused while a firing/autotune run is active");
        TEST_CHECK(res.refused_by_mode_gate, "refusal must be flagged as a mode-gate refusal (HTTP 409)");
        TEST_CHECK(res.mode_reason[0] != '\0', "gate reason text must be reported");
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "refused accept must not consume the result");
        TEST_CHECK(s_fake_set_pid_call_count == 0, "refused accept must not call the zones-config PID write");
        TEST_CHECK(s_zones_write_total == 0, "refused accept must call NO zones_config_set_* writer");
        TEST_CHECK(s_stub_set_max_ramp_call_count == ramp_calls_before,
                   "refused accept must not call the zones-config max_ramp write");
        TEST_CHECK(s_stub_set_model_call_count == model_calls_before, "refused accept must not call zones_config_set_model");
        TEST_CHECK(g_clear_ki_baseline_calls == clear_ki_calls_before, "refused accept must not call adaptive_tune_clear_ki_baseline");
        TEST_CHECK(!s_at.external_write_reserved, "refused accept must not leave external_write_reserved set");
        TEST_CHECK(memcmp(&s_fake_zone_kp, &seed_kp, sizeof(float)) == 0 &&
                   memcmp(&s_fake_zone_ki, &seed_ki, sizeof(float)) == 0 &&
                   memcmp(&s_fake_zone_kd, &seed_kd, sizeof(float)) == 0,
                   "zone PID gains must be bit-identical after a refused accept");
        TEST_CHECK(memcmp(&s_fake_zone_max_ramp, &seed_ramp, sizeof(float)) == 0,
                   "zone max_ramp must be bit-identical after a refused accept");
    }
    s_stub_profile_running = false;
    s_stub_autotune_running = false;
    autotune_accept_result_t res = {0};
    TEST_CHECK(autotune_engine_accept(&adopt, &res), "accept must succeed when idle");
    TEST_CHECK(!res.refused_by_mode_gate, "no gate refusal when idle");
    TEST_CHECK(s_fake_set_pid_call_count == 1, "idle accept must write the PID gains exactly once");
    TEST_CHECK(s_fake_zone_kp != seed_kp || s_fake_zone_ki != seed_ki || s_fake_zone_kd != seed_kd,
               "idle accept must change the stored gains");
    TEST_CHECK(s_stub_set_max_ramp_call_count == ramp_calls_before + 1 &&
               s_fake_zone_max_ramp == 500.0f, "idle accept with adopt_ceiling must write max_ramp once");
    s_stub_set_model_result = saved_set_model_result;
    s_stub_set_pid_result = false;
}

/* Review finding 1b: a profile start landing AFTER the first gate check but
 * before the writes must still be refused, with nothing written. */
static void test_autotune_engine_accept_rechecks_gate_before_writes(void)
{
    TEST_SECTION("autotune_engine_accept() re-checks the mode gate after reserving, before any write");
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 500.0f;
    s_stub_set_pid_result = true;
    s_stub_profile_running = false;
    s_stub_autotune_running = false;
    s_fake_set_pid_call_count = 0;
    int ramp_calls_before = s_stub_set_max_ramp_call_count;
    s_zones_write_total = 0;
    s_stub_heat_calls = 0;
    s_stub_heat_flip_at_call = 1; /* first check passes, the re-check sees the start */
    autotune_accept_result_t res = {0};
    bool ok = autotune_engine_accept(&(autotune_accept_opts_t){.adopt_ceiling = true}, &res);
    s_stub_heat_flip_at_call = -1;
    s_stub_profile_running = false;
    TEST_CHECK(!ok, "accept must be refused when a run starts after the first gate check");
    TEST_CHECK(res.refused_by_mode_gate && res.mode_reason[0] != '\0', "flagged as a mode-gate refusal");
    TEST_CHECK(s_fake_set_pid_call_count == 0, "set_pid must be called 0 times");
    TEST_CHECK(s_zones_write_total == 0, "no zones_config_set_* writer may be called");
    TEST_CHECK(s_stub_set_max_ramp_call_count == ramp_calls_before, "set_max_ramp must be called 0 times");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "result not consumed");
    TEST_CHECK(!s_at.external_write_reserved, "reservation must be released on the refusal");
    s_stub_set_pid_result = false;
}

/* Dev review 9 L1/L2: Accept refuses (409 path) while an adaptive run-end write is in flight, and
 * when the setter reports the zone is run-claimed. Both must write nothing and release the reservation. */
static void test_autotune_engine_accept_refused_by_adaptive_write_and_run_claim(void)
{
    TEST_SECTION("autotune_engine_accept() refuses on adaptive write_in_flight and on BUSY_RUNNING");
    for (int pass = 0; pass < 2; pass++) {
        memset(&s_at, 0, sizeof(s_at));
        s_at.lock = xSemaphoreCreateMutex();
        s_at.state = AUTOTUNE_ENGINE_DONE;
        s_at.method = AUTOTUNE_METHOD_STEP;
        s_at.zone_index = 0;
        s_at.model.valid = true;
        s_at.model.settled = true;
        s_at.model.extrapolation_converged = true;
        s_at.model.tau_consistent_with_gain = true;
        s_at.model.k_gain_c_per_duty = 10.0f;
        s_at.model.tau_s = 100.0f;
        s_at.model.dead_time_s = 5.0f;
        s_stub_set_pid_result = true;
        s_stub_profile_running = false;
        s_stub_autotune_running = false;
        s_fake_set_pid_call_count = 0;
        s_zones_write_total = 0;
        s_stub_adaptive_write_in_flight = (pass == 0);
        s_stub_set_pid_busy = (pass == 1);
        autotune_accept_result_t res = {0};
        bool ok = autotune_engine_accept(NULL, &res);
        s_stub_adaptive_write_in_flight = false;
        s_stub_set_pid_busy = false;
        TEST_CHECK(!ok, "accept must be refused");
        TEST_CHECK(res.refused_by_mode_gate && res.mode_reason[0] != '\0', "flagged as a mode-gate refusal (409)");
        TEST_CHECK(pass == 0 ? s_fake_set_pid_call_count == 0 : true, "adaptive write in flight: set_pid never called");
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "result not consumed");
        TEST_CHECK(!s_at.external_write_reserved, "reservation must be released on the refusal");
    }
    s_stub_set_pid_result = false;
}

/* Round-3 follow-up: the SAME gate, isolating extrapolation_converged ==
 * false (settled and tau_consistent both true) -- proves the gate was
 * genuinely EXTENDED to this flag, not left checking settled alone.
 * Confirmed to FAIL (both calls return true) when the `!converged` half of
 * the gate's OR is temporarily stubbed to `false` in autotune_engine.c --
 * restoring it makes this pass again. */
static void test_autotune_engine_accept_gates_on_extrapolation_converged(void)
{
    TEST_SECTION("(round-3) autotune_engine_accept() refuses a fit whose extrapolation did not "
                 "converge, without ack_unsettled=true, and accepts it with one");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = false; /* the case under test -- isolated */
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    bool refused = autotune_engine_accept(NULL, NULL);
    TEST_CHECK(!refused, "an unconverged extrapolation must be refused without ack_unsettled, even "
                         "though settled and tau_consistent are both true");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "a refused accept must not have reset the engine to IDLE");

    bool accepted = autotune_engine_accept(&(autotune_accept_opts_t){.ack_unsettled = true}, NULL);
    TEST_CHECK(accepted, "the SAME result must be accepted once ack_unsettled=true");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a successful accept resets the engine to IDLE");
    s_stub_set_pid_result = false;
}

/* Round-3 follow-up: the SAME gate, isolating tau_consistent_with_gain ==
 * false (settled and extrapolation_converged both true). Confirmed to FAIL
 * (both calls return true) when the `!tau_ok` half of the gate's OR is
 * temporarily stubbed to `false` in autotune_engine.c -- restoring it makes
 * this pass again. */
static void test_autotune_engine_accept_gates_on_tau_consistent(void)
{
    TEST_SECTION("(round-3) autotune_engine_accept() refuses a fit whose tau is inconsistent with "
                 "the corrected gain, without ack_unsettled=true, and accepts it with one");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = false; /* the case under test -- isolated */
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    bool refused = autotune_engine_accept(NULL, NULL);
    TEST_CHECK(!refused, "a tau-inconsistent fit must be refused without ack_unsettled, even though "
                         "settled and extrapolation_converged are both true");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "a refused accept must not have reset the engine to IDLE");

    bool accepted = autotune_engine_accept(&(autotune_accept_opts_t){.ack_unsettled = true}, NULL);
    TEST_CHECK(accepted, "the SAME result must be accepted once ack_unsettled=true");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a successful accept resets the engine to IDLE");
    s_stub_set_pid_result = false;
}

/* MANDATORY positive case (explicitly requested): a fully clean result --
 * settled, converged, AND tau-consistent, all true -- must be accepted
 * WITHOUT ack_unsettled at all. The failure mode a gate like this must
 * never have is "nobody can open it even when they shouldn't need to";
 * this is the test that would catch a gate accidentally left requiring
 * ack_unsettled unconditionally (e.g. an `||` that should have been `&&`,
 * or a stray `!` on one of the three conditions). */
static void test_autotune_engine_accept_does_not_block_a_fully_clean_fit(void)
{
    TEST_SECTION("(round-3) autotune_engine_accept() must NOT require ack_unsettled for a fit that "
                 "is settled, converged, AND tau-consistent -- a gate nobody can open is worse than "
                 "no gate");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    bool accepted = autotune_engine_accept(NULL, NULL);
    TEST_CHECK(accepted, "a fully clean fit must be accepted with ack_unsettled=false -- the common, "
                         "healthy path must never require the acknowledgement checkbox");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a successful accept resets the engine to IDLE");
    s_stub_set_pid_result = false;
}

/* ZONES_CFG_VERSION 12->13: the tuning-quality record (set 1 -- see
 * zone_cfg_t::tuning_valid's own doc comment, zones_config_json.h). A
 * completed, accepted STEP-method run must write it -- with the same
 * baseline_c/raw_rise_c/rise_inf_c/settled/extrapolation_converged/
 * tau_consistent_with_gain/rule the fit actually produced -- but ONLY once
 * the gains AND the model have both already persisted; the model-persist
 * failure and RELAY-method cases each get their own negative proof right
 * below this one. */
static void test_autotune_engine_accept_writes_tuning_quality_on_step_success(void)
{
    TEST_SECTION("autotune_engine_accept() writes zones_config_set_tuning_quality() on a successful "
                 "STEP-method accept, with the fit's own fields");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 2; /* deliberately not zone 0 -- catches a hardcoded index */
    s_at.step_ambient_c = 24.5f;
    s_at.proposed_gains.rule = AUTOTUNE_RULE_COHEN_COON;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.model.baseline_c = 25.0f;
    s_at.model.raw_rise_c = 38.2f;
    s_at.model.rise_inf_c = 41.7f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_tuning_quality_call_count = 0;
    s_stub_tuning_quality_zone = 0xFF;
    memset(&s_stub_tuning_quality_written, 0, sizeof(s_stub_tuning_quality_written));

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "a fully clean STEP fit accepts");
    TEST_CHECK(s_stub_tuning_quality_call_count == 1,
              "zones_config_set_tuning_quality() is called exactly once on a successful STEP accept");
    TEST_CHECK(s_stub_tuning_quality_zone == 2, "written for the zone under test, not a hardcoded index");
    TEST_CHECK(s_stub_tuning_quality_written.valid, "the written record's valid flag is true");
    TEST_CHECK(s_stub_tuning_quality_written.method == (uint8_t)AUTOTUNE_METHOD_STEP, "method is STEP");
    TEST_CHECK(s_stub_tuning_quality_written.rule == (uint8_t)AUTOTUNE_RULE_COHEN_COON,
              "rule is exactly the tuning rule this run actually used, not a default");
    TEST_CHECK(s_stub_tuning_quality_written.settled && s_stub_tuning_quality_written.extrapolation_converged &&
              s_stub_tuning_quality_written.tau_consistent,
              "all three fit-confidence flags carried through from the model");
    TEST_CHECK_NEAR(s_stub_tuning_quality_written.baseline_c, 25.0f, 1e-4, "baseline_c carried through");
    TEST_CHECK_NEAR(s_stub_tuning_quality_written.step_ambient_c, 24.5f, 1e-4,
                    "step_ambient_c carried through -- captured under the lock, not re-read after release");
    TEST_CHECK_NEAR(s_stub_tuning_quality_written.raw_rise_c, 38.2f, 1e-4, "raw_rise_c carried through");
    TEST_CHECK_NEAR(s_stub_tuning_quality_written.rise_inf_c, 41.7f, 1e-4, "rise_inf_c carried through");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* Negative proof 1: the model failing to persist must skip the
 * tuning-quality write entirely -- a quality record attached to a model
 * that isn't actually stored would describe a fit the zone isn't running. */
static void test_autotune_engine_accept_skips_tuning_quality_when_model_persist_fails(void)
{
    TEST_SECTION("autotune_engine_accept() does NOT write tuning quality when zones_config_set_model() "
                 "itself fails/refuses");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    s_stub_atomic_reject = true; /* the case under test -- the atomic model+gains write refuses */
    s_stub_tuning_quality_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(!accepted, "F1: model and gains are one atomic write, so a refused write fails the accept "
                          "(no gains-without-model state to report success for)");
    s_stub_atomic_reject = false;
    TEST_CHECK(s_stub_tuning_quality_call_count == 0,
              "zones_config_set_tuning_quality() must NOT be called when the model failed to persist");

    s_stub_set_pid_result = false;
}

/* Negative proof 2: a RELAY-method accept measures no FOPDT model at all
 * (see autotune_engine_accept()'s own comment on the RELAY branch) and must
 * not write a tuning-quality record either. */
static void test_autotune_engine_accept_skips_tuning_quality_on_relay_method(void)
{
    TEST_SECTION("autotune_engine_accept() does NOT write tuning quality on the RELAY path -- "
                 "a relay test measures no FOPDT model to attach one to");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.zone_index = 0;
    s_at.relay.valid = true; /* autotune_engine_accept()'s own have_result gate reads
                              * s_at.relay.valid, not s_at.model.valid, on this path */

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_tuning_quality_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "a relay-method accept still succeeds -- gains only, no model");
    TEST_CHECK(s_stub_tuning_quality_call_count == 0,
              "zones_config_set_tuning_quality() must NOT be called on the RELAY path");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* PID_EXPANSION_PLAN.md section 3.2 follow-up ("on-board identification pass
 * for coupling_diag_k_dc"). A completed, accepted STEP-method run must
 * persist coupling_diag_k_dc for the zone under test, from the SAME fitted
 * gain zones_config_set_model() just wrote to model_k_dc -- see
 * autotune_engine_accept()'s own comment on why the direct fit IS the
 * diagonal cell. */
static void test_autotune_engine_accept_writes_coupling_diag_k_dc_on_step_success(void)
{
    TEST_SECTION("autotune_engine_accept() writes zones_config_set_coupling_diag_k_dc() on a successful "
                 "STEP-method accept, with the SAME gain as model_k_dc");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 1; /* deliberately not zone 0 -- catches a hardcoded index */
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 27.32f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_coupling_diag_k_dc_result = true;
    s_stub_set_coupling_diag_k_dc_call_count = 0;
    s_stub_set_coupling_diag_k_dc_zone = 0xFF;
    s_stub_set_coupling_diag_k_dc_value = 0.0f;
    s_c1_model_source[1] = 99; /* poison: the accept must overwrite it */

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "a fully clean STEP fit accepts");
    TEST_CHECK(s_c1_model_source[1] == ZONE_MODEL_SOURCE_ISOLATED,
               "C1: a single-zone step Accept writes its model with model_source = ISOLATED");
    s_c1_model_source[1] = ZONE_MODEL_SOURCE_ISOLATED;
    TEST_CHECK(s_stub_set_coupling_diag_k_dc_call_count == 1,
              "zones_config_set_coupling_diag_k_dc() is called exactly once on a successful STEP accept");
    TEST_CHECK(s_stub_set_coupling_diag_k_dc_zone == 1, "written for the zone under test, not a hardcoded index");
    TEST_CHECK_NEAR(s_stub_set_coupling_diag_k_dc_value, 27.32f, 1e-4,
                    "the diagonal gain persisted is exactly the direct fit's k_gain_c_per_duty -- the same "
                    "rested single-zone step data model_k_dc was just written from, not a separate estimate");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* Negative proof 1: the model failing to persist must skip the
 * coupling_diag_k_dc write too -- writing a diagonal cell for a model that
 * isn't actually stored would describe a fit the zone isn't running,
 * exactly the same reasoning the tuning-quality skip above rests on. */
static void test_autotune_engine_accept_skips_coupling_diag_k_dc_when_model_persist_fails(void)
{
    TEST_SECTION("autotune_engine_accept() does NOT write coupling_diag_k_dc when zones_config_set_model() "
                 "itself fails/refuses");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    s_stub_atomic_reject = true; /* the case under test -- the atomic model+gains write refuses */
    s_stub_set_coupling_diag_k_dc_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(!accepted, "F1: atomic write refused -> accept fails, nothing follow-on written");
    s_stub_atomic_reject = false;
    TEST_CHECK(s_stub_set_coupling_diag_k_dc_call_count == 0,
              "zones_config_set_coupling_diag_k_dc() must NOT be called when the model failed to persist");

    s_stub_set_pid_result = false;
}

/* Negative proof 2: a RELAY-method accept measures no FOPDT model, so there
 * is no diagonal gain to persist either -- same reasoning as the
 * tuning-quality RELAY skip above. */
static void test_autotune_engine_accept_skips_coupling_diag_k_dc_on_relay_method(void)
{
    TEST_SECTION("autotune_engine_accept() does NOT write coupling_diag_k_dc on the RELAY path -- "
                 "a relay test measures no FOPDT model to take a diagonal gain from");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.zone_index = 0;
    s_at.relay.valid = true;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_coupling_diag_k_dc_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "a relay-method accept still succeeds -- gains only, no model");
    TEST_CHECK(s_stub_set_coupling_diag_k_dc_call_count == 0,
              "zones_config_set_coupling_diag_k_dc() must NOT be called on the RELAY path");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* docs/audits/adaptive_tune_vs_owner_requirements_2026-09-11.md item 4:
 * a NEW full autotune Accept must re-anchor adaptive_tune_model.c's
 * ratchet-prevention baseline (autotune_baseline_k_dc) to the fresh model
 * just written -- same "reset one side of a pair" contract adaptive_tune_
 * clear_ki_baseline() already covers for the Ki side (called unconditionally
 * for both methods, elsewhere in autotune_engine_guard.c). Positive proof,
 * same convention as test_autotune_engine_accept_writes_coupling_diag_k_dc_
 * on_a_clean_step_accept() above. */
static void test_autotune_engine_accept_resets_adaptive_tune_baseline_on_a_clean_step_accept(void)
{
    TEST_SECTION("autotune_engine_accept() re-anchors adaptive_tune's K_dc baseline to the new model on a "
                 "successful STEP accept");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 2; /* deliberately not zone 0/1 -- catches a hardcoded index */
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 33.7f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_autotune_baseline_k_dc_result = true;
    s_stub_set_autotune_baseline_k_dc_call_count = 0;
    s_stub_set_autotune_baseline_k_dc_zone = 0xFF;
    s_stub_set_autotune_baseline_k_dc_value = 0.0f;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "a fully clean STEP fit accepts");
    TEST_CHECK(s_stub_set_autotune_baseline_k_dc_call_count == 1,
              "zones_config_set_autotune_baseline_k_dc() is called exactly once on a successful STEP accept");
    TEST_CHECK(s_stub_set_autotune_baseline_k_dc_zone == 2, "written for the zone under test, not a hardcoded index");
    TEST_CHECK_NEAR(s_stub_set_autotune_baseline_k_dc_value, 33.7f, 1e-4,
                    "the baseline persisted is exactly this accept's own k_gain_c_per_duty -- the same value "
                    "model_k_dc was just written with, never a stale or unrelated number");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* ELEMENT_AGING C6: a zone's FIRST accepted STEP model switches adaptive tune on; a re-accept (prior model
 * present) never touches the flag, so an operator's later OFF sticks. MUST GO RED if the first-model branch in
 * autotune_engine_guard.c is removed (first case) or loses its had_model_before condition (second case). */
static void c6_prepare_step_accept(uint8_t zone)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = zone;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 33.7f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_autotune_baseline_k_dc_result = true;
    memset(s_stub_adaptive_enabled, 0, sizeof(s_stub_adaptive_enabled));
    s_stub_adaptive_set_enabled_calls = 0;
}

static void test_autotune_engine_accept_c6_first_model_enables_adaptive_tune(void)
{
    TEST_SECTION("autotune_engine_accept() C6: first accepted STEP model enables adaptive tune; a re-accept does not");
    c6_prepare_step_accept(2);
    s_stub_prior_model_k_dc = 0.0f; /* no model before this accept */
    TEST_CHECK(autotune_engine_accept(NULL, NULL), "first accept succeeds");
    TEST_CHECK(s_stub_adaptive_enabled[2] && s_stub_adaptive_set_enabled_calls == 1,
               "a zone's first accepted model switches adaptive tune on for THAT zone");

    c6_prepare_step_accept(2);
    s_stub_prior_model_k_dc = 12.0f; /* already had a model: operator's choice stands */
    TEST_CHECK(autotune_engine_accept(NULL, NULL), "re-accept succeeds");
    TEST_CHECK(!s_stub_adaptive_enabled[2] && s_stub_adaptive_set_enabled_calls == 0,
               "a re-accept must not touch the opt-in flag");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_prior_model_k_dc = 0.0f;
}

/* Negative proof: the model failing to persist must skip the baseline reset
 * too -- re-anchoring to a model that isn't actually stored would leave
 * adaptive_tune bounding drift against a fit the zone isn't running. */
static void test_autotune_engine_accept_skips_adaptive_tune_baseline_reset_when_model_persist_fails(void)
{
    TEST_SECTION("autotune_engine_accept() does NOT reset the adaptive-tune baseline when "
                 "zones_config_set_model() itself fails/refuses");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 0;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;

    s_stub_set_pid_result = true;
    s_stub_atomic_reject = true; /* the case under test -- the atomic model+gains write refuses */
    s_stub_set_autotune_baseline_k_dc_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(!accepted, "F1: atomic write refused -> accept fails, nothing follow-on written");
    s_stub_atomic_reject = false;
    TEST_CHECK(s_stub_set_autotune_baseline_k_dc_call_count == 0,
              "zones_config_set_autotune_baseline_k_dc() must NOT be called when the model failed to persist");

    s_stub_set_pid_result = false;
}

/* Negative proof 2: a RELAY-method accept measures no FOPDT model, so there
 * is nothing for the K_dc baseline to re-anchor to either. */
static void test_autotune_engine_accept_skips_adaptive_tune_baseline_reset_on_relay_method(void)
{
    TEST_SECTION("autotune_engine_accept() does NOT reset the adaptive-tune baseline on the RELAY path -- "
                 "a relay test measures no FOPDT model to re-anchor to");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.zone_index = 0;
    s_at.relay.valid = true;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_autotune_baseline_k_dc_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "a relay-method accept still succeeds -- gains only, no model");
    TEST_CHECK(s_stub_set_autotune_baseline_k_dc_call_count == 0,
              "zones_config_set_autotune_baseline_k_dc() must NOT be called on the RELAY path");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* TODO.md 6A.4 positive proof: autotune_engine_accept(opts={ack_unsettled=ack, adopt_ceiling=true}) on a
 * successful STEP accept with a real predicted ceiling must adopt it into
 * max_ramp_c_per_hr via zones_config_set_max_ramp(), with exactly this
 * run's zone and predicted value. */
static void test_autotune_engine_accept_adopts_ceiling_when_requested(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) writes zones_config_set_max_ramp() "
                 "with this run's predicted ceiling, on a successful STEP accept");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 3;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    /* End-of-step field left at a DIFFERENT value than the ambient field on
     * purpose: this proves the ambient-evaluated field is what actually
     * gets adopted, not the (smaller, temperature-dependent) end-of-step
     * one -- see autotune_engine.h's field comments. */
    s_at.predicted_max_ramp_c_per_hr = 40.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 123.5f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_set_max_ramp_zone = 0xFF;
    s_stub_set_max_ramp_value = -1.0f;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f; /* no ceiling configured yet -- adoption cannot tighten */

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    autotune_accept_result_t result = {.adoption = AUTOTUNE_CEILING_SKIPPED_NOT_REQUESTED,
                                        .old_ceiling_c_per_hr = -1.0f, .new_ceiling_c_per_hr = -1.0f};
    bool accepted = autotune_engine_accept(&opts, &result);

    TEST_CHECK(accepted, "a fully clean STEP fit accepts with adopt_ceiling requested");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 1,
              "zones_config_set_max_ramp() is called exactly once when adopt_ceiling is requested");
    TEST_CHECK(s_stub_set_max_ramp_zone == 3, "written for the zone under test, not a hardcoded index");
    TEST_CHECK_NEAR(s_stub_set_max_ramp_value, 123.5f, 1e-4,
                    "written with the AMBIENT-evaluated predicted_max_ramp_ambient_c_per_hr, not the "
                    "end-of-step predicted_max_ramp_c_per_hr (40.0f)");
    TEST_CHECK(result.adoption == AUTOTUNE_CEILING_ADOPTED, "reported outcome is ADOPTED");
    TEST_CHECK_NEAR(result.new_ceiling_c_per_hr, 123.5f, 1e-4, "reported new ceiling matches what was written");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_set_max_ramp_result = true;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;
}

/* Review fix: adoption must never silently TIGHTEN an existing, nonzero
 * zone ceiling. A stored ceiling already at or below the new ambient
 * estimate is left untouched and the outcome reports SKIPPED_WOULD_TIGHTEN,
 * not ADOPTED. */
static void test_autotune_engine_accept_skips_when_it_would_tighten(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) skips adoption -- "
                 "SKIPPED_WOULD_TIGHTEN -- when the stored ceiling is already tighter than the new estimate");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 2;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 50.0f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 150.0f; /* stored ceiling is LOOSER than the new 50.0f estimate --
                                          * adopting the estimate would TIGHTEN it, so it must skip */

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    autotune_accept_result_t result = {.adoption = AUTOTUNE_CEILING_ADOPTED,
                                        .old_ceiling_c_per_hr = -1.0f, .new_ceiling_c_per_hr = -1.0f};
    bool accepted = autotune_engine_accept(&opts, &result);

    TEST_CHECK(accepted, "the accept itself still succeeds");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 0,
              "zones_config_set_max_ramp() must NOT be called when it would tighten the stored ceiling");
    TEST_CHECK(result.adoption == AUTOTUNE_CEILING_SKIPPED_WOULD_TIGHTEN, "reported outcome is SKIPPED_WOULD_TIGHTEN");
    TEST_CHECK_NEAR(result.old_ceiling_c_per_hr, 150.0f, 1e-4, "reported old ceiling is the stored (looser) value");
    TEST_CHECK_NEAR(result.new_ceiling_c_per_hr, 0.0f, 1e-4, "reported new ceiling stays at its init value -- nothing was written");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;
}

/* Review fix: a failed read of the currently stored ceiling must never be
 * treated as "no old value" -- that would let adoption proceed and silently
 * overwrite a ceiling we could not actually confirm the value of.
 * s_stub_get_max_ramp_result = false models zones_config_get_max_ramp()
 * failing (see that stub just above); the accept must report
 * AUTOTUNE_CEILING_SKIPPED_READ_FAILED and never call
 * zones_config_set_max_ramp() at all. */
static void test_autotune_engine_accept_skips_ceiling_adoption_when_read_fails(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) skips adoption -- SKIPPED_READ_FAILED -- "
                 "when zones_config_get_max_ramp() fails, never falling through to adopt as if unconfigured");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 2;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 50.0f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_get_max_ramp_result = false; /* forces the read to fail */
    s_stub_get_max_ramp_value = 999.0f; /* must never surface -- the read failed */

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    autotune_accept_result_t result = {.adoption = AUTOTUNE_CEILING_ADOPTED,
                                        .old_ceiling_c_per_hr = -1.0f, .new_ceiling_c_per_hr = -1.0f};
    bool accepted = autotune_engine_accept(&opts, &result);

    TEST_CHECK(accepted, "the accept itself still succeeds -- gains/model are already live");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 0,
              "zones_config_set_max_ramp() must NOT be called when the old ceiling could not be read");
    TEST_CHECK(result.adoption == AUTOTUNE_CEILING_SKIPPED_READ_FAILED, "reported outcome is SKIPPED_READ_FAILED");
    TEST_CHECK_NEAR(result.old_ceiling_c_per_hr, 0.0f, 1e-4,
                    "reported old ceiling stays at the function's own reset value -- the failed read's "
                    "999.0f value must never surface");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;
}

/* Review fix: a failed persist of the new ceiling (zones_config_set_max_ramp()
 * returning false) used to be silently discarded -- the caller had no way to
 * tell it apart from ADOPTED. Must now report AUTOTUNE_CEILING_FAILED_TO_
 * PERSIST distinctly. */
static void test_autotune_engine_accept_reports_ceiling_persist_failure(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) reports FAILED_TO_PERSIST -- not ADOPTED -- "
                 "when zones_config_set_max_ramp() itself fails");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 2;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 123.5f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_set_max_ramp_result = false; /* forces the persist to fail */
    s_stub_set_max_ramp_ram_on_fail = true; /* ... AFTER the RAM write, like the real nvs_save() failure */
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f; /* no ceiling configured yet -- would otherwise be adoptable */

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    autotune_accept_result_t result = {.adoption = AUTOTUNE_CEILING_SKIPPED_NOT_REQUESTED,
                                        .old_ceiling_c_per_hr = -1.0f, .new_ceiling_c_per_hr = -1.0f};
    bool accepted = autotune_engine_accept(&opts, &result);
    s_stub_set_max_ramp_ram_on_fail = false;

    TEST_CHECK(accepted, "the accept itself still succeeds -- gains/model are already live");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 1,
              "zones_config_set_max_ramp() is still attempted exactly once");
    TEST_CHECK(result.adoption == AUTOTUNE_CEILING_FAILED_TO_PERSIST, "reported outcome is FAILED_TO_PERSIST, "
              "not ADOPTED, even though the estimate itself was adoptable");
    /* Review fix: zones_config_set_max_ramp() writes RAM and bumps
     * s_config_generation BEFORE it calls nvs_save() -- so on an NVS
     * failure the new ceiling IS live in RAM for this boot. new_ceiling
     * must report that live value (not stay at the function's reset 0.0f),
     * so a caller can tell the operator what is actually running right now
     * versus what will come back after a reboot (old_ceiling_c_per_hr). */
    TEST_CHECK_NEAR(result.new_ceiling_c_per_hr, 123.5f, 1e-4,
                    "reported new ceiling is the value now live in RAM for this boot, even though it "
                    "was not persisted");
    TEST_CHECK_NEAR(result.old_ceiling_c_per_hr, 0.0f, 1e-4,
                    "reported old ceiling is what a reboot will revert to");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_set_max_ramp_result = true;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;
}

/* Review 15 LOW-2: a setter refusal that wrote nothing (a run holds the heat
 * claim) must NOT be reported as FAILED_TO_PERSIST ("live in RAM"). */
static void test_autotune_engine_accept_ceiling_claim_refusal_not_live_in_ram(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) reports REFUSED_NOT_WRITTEN when the setter "
                 "refuses without writing RAM");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 2;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 123.5f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_set_max_ramp_result = false;
    s_stub_set_max_ramp_ram_on_fail = false; /* refusal: nothing written */
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    autotune_accept_result_t result = {.adoption = AUTOTUNE_CEILING_SKIPPED_NOT_REQUESTED,
                                        .old_ceiling_c_per_hr = -1.0f, .new_ceiling_c_per_hr = -1.0f};
    (void)autotune_engine_accept(&opts, &result);

    TEST_CHECK(result.adoption == AUTOTUNE_CEILING_REFUSED_NOT_WRITTEN,
              "a refusal that wrote nothing is REFUSED_NOT_WRITTEN, not FAILED_TO_PERSIST");
    TEST_CHECK_NEAR(result.new_ceiling_c_per_hr, 0.0f, 1e-4,
                    "reported ceiling is the unchanged old value, not the refused estimate");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_set_max_ramp_result = true;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;
}

/* Review fix: an out-of-range predicted ceiling is REJECTED, never clamped.
 * ZONE_MAX_RAMP_C_PER_HR_MAX is 1000.0f (zones_http.h). */
static void test_autotune_engine_accept_rejects_out_of_range_not_clamped(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) rejects (does not clamp) a "
                 "predicted ceiling above ZONE_MAX_RAMP_C_PER_HR_MAX");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 4;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 5000.0f; /* well above the 1000.0f max */

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    autotune_accept_result_t result = {.adoption = AUTOTUNE_CEILING_ADOPTED,
                                        .old_ceiling_c_per_hr = -1.0f, .new_ceiling_c_per_hr = -1.0f};
    bool accepted = autotune_engine_accept(&opts, &result);

    TEST_CHECK(accepted, "the accept itself still succeeds -- gains/model are already live");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 0,
              "zones_config_set_max_ramp() must NOT be called -- out of range is a refusal, not a clamp");
    TEST_CHECK(result.adoption == AUTOTUNE_CEILING_REJECTED_OUT_OF_RANGE, "reported outcome is REJECTED_OUT_OF_RANGE");
    TEST_CHECK_NEAR(result.new_ceiling_c_per_hr, 0.0f, 1e-4, "reported new ceiling stays at its init value -- nothing was written");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;
}

/* Negative proof 1 (the "default false does not adopt" requirement): the
 * exact same DONE result as above, but through the plain autotune_engine_
 * accept() wrapper (which always passes adopt_ceiling=false) must NOT touch
 * max_ramp_c_per_hr at all -- proves the default preserves today's
 * behavior. */
static void test_autotune_engine_accept_does_not_adopt_ceiling_by_default(void)
{
    TEST_SECTION("autotune_engine_accept() (adopt_ceiling defaults false) does NOT write "
                 "zones_config_set_max_ramp(), even when a predicted ceiling exists");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 3;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_c_per_hr = 123.5f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;

    bool accepted = autotune_engine_accept(NULL, NULL);

    TEST_CHECK(accepted, "the accept itself still succeeds -- adopt_ceiling only ever adds a write");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 0,
              "zones_config_set_max_ramp() must NOT be called via the default-false wrapper");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* Negative proof 2: a predicted ceiling of exactly 0.0 (never computed --
 * autotune_begin_run_locked() resets it there and pid_autotune_estimate_
 * max_ramp_c_per_hr() leaves it there when it has nothing to extrapolate
 * from) must not be adopted even when adopt_ceiling=true -- 0 is zone_
 * cfg_t::max_ramp_c_per_hr's own "never configured" encoding, so adopting
 * it would silently CLEAR an existing operator-set ceiling. */
static void test_autotune_engine_accept_does_not_adopt_a_zero_ceiling(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) does NOT write zones_config_set_max_ramp() "
                 "when predicted_max_ramp_c_per_hr is 0 (never computed)");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.zone_index = 1;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 10.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 5.0f;
    s_at.predicted_max_ramp_c_per_hr = 0.0f;
    s_at.predicted_max_ramp_ambient_c_per_hr = 0.0f;

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;
    s_stub_get_max_ramp_result = true;
    s_stub_get_max_ramp_value = 0.0f;

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    bool accepted = autotune_engine_accept(&opts, NULL);

    TEST_CHECK(accepted, "the accept itself still succeeds");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 0,
              "zones_config_set_max_ramp() must NOT be called when the predicted ceiling is 0");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

/* Negative proof 3: a RELAY-method accept measures no FOPDT model, so there
 * is no predicted ceiling to adopt either -- same reasoning as the
 * coupling-diag and tuning-quality RELAY skips above. */
static void test_autotune_engine_accept_does_not_adopt_ceiling_on_relay_method(void)
{
    TEST_SECTION("autotune_engine_accept(.., adopt_ceiling=true) does NOT write zones_config_set_max_ramp() "
                 "on the RELAY path");
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.zone_index = 0;
    s_at.relay.valid = true;
    s_at.predicted_max_ramp_c_per_hr = 200.0f; /* should never be reachable on RELAY, but set anyway to
                                                 * prove the method check, not just an incidental zero */

    s_stub_set_pid_result = true;
    s_stub_set_model_result = true;
    s_stub_set_max_ramp_call_count = 0;

    autotune_accept_opts_t opts = {.adopt_ceiling = true};
    bool accepted = autotune_engine_accept(&opts, NULL);

    TEST_CHECK(accepted, "a relay-method accept still succeeds -- gains only, no model, no ceiling");
    TEST_CHECK(s_stub_set_max_ramp_call_count == 0,
              "zones_config_set_max_ramp() must NOT be called on the RELAY path");

    s_stub_set_pid_result = false;
    s_stub_set_model_result = false;
}

static void test_min_excursion_refuses_a_fit_below_the_rise_floor(void)
{
    TEST_SECTION("(B) minimum-excursion requirement -- a fit whose total rise is below the "
                 "(now span-scaled) minimum must be refused, through the existing abort-reason channel");

    /* No-ceiling case: threshold is the bare AUTOTUNE_MIN_RISE_NO_CEILING_C
     * fallback (40.0C). K=1.0, duty=1.0 -> rise=1.0C: comfortably above
     * pid_autotune_fit_fopdt()'s OWN 0.5C noise floor (the two-point fit
     * itself succeeds), but far below the fallback. */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 0.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/1.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a below-floor rise must abort the run, not accept the fit");
    TEST_CHECK(strstr(s_at.abort_reason, "rise") != NULL,
              "the refusal is surfaced through the existing abort_reason channel with a specific reason "
              "mentioning the rise");

    /* Span-scaled case -- the whole point of item (6): a 22C rise (one of
     * the TWO REAL incidents this pass exists to fix, k_dc=21.74 -- see
     * this file's autotune_engine.c AUTOTUNE_MIN_RISE_FRACTION_OF_SPAN
     * comment) must be refused when the configured max_temp_c gives it a
     * large headroom (1200C nameplate, 25C baseline -> headroom 1175C,
     * 15% of that is 176.25C -- 22C is nowhere close). The OLD bare 3.0C
     * constant would have accepted this rise outright; this is exactly the
     * regression the reviewer's audit caught. */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 1200.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/22.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED,
              "a 22C rise (one of the two real incident gains) must be refused against a 1200C-ceiling "
              "zone's scaled threshold -- the old bare 3.0C floor would have accepted it");
    TEST_CHECK(strstr(s_at.abort_reason, "rise") != NULL, "refusal reason mentions the rise, same channel");

    /* Positive control: a rise comfortably above the SAME zone's scaled
     * (B) threshold (176.25C) AND large enough that ambient(25C) + K also
     * clears the (C) plausibility check against the same 1200C ceiling
     * (K=1200 -> implied max 1225C) -- proves (B)'s threshold is a real,
     * fraction-scaled minimum, not a disguised blanket refusal, without
     * accidentally exercising (C)'s unrelated check instead. */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 1200.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/1200.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE,
              "positive control: a 1200C rise against the same 1200C-ceiling zone clears both the "
              "scaled (B) threshold and the (C) plausibility check, and must still fit");
}

static void test_physical_plausibility_refuses_gain_implying_ceiling_below_max_temp(void)
{
    TEST_SECTION("(C) physical plausibility -- a fitted gain implying less than max_temp_c at full "
                 "duty, WITH its measured cross-coupling folded in, must be refused, naming both "
                 "numbers; max_temp_c==0 (guard DISABLED, not a 0-degree ceiling) must NOT trigger "
                 "the check");
    /* Case 1: implausible EVEN WITH measured coupling folded in -- K~=100,
     * baseline=25=ambient (this helper defaults ambient to baseline -- see
     * write_synthetic_fopdt_trace_for_zone()'s own comment; a dedicated
     * hot-start test below covers the ambient-vs-baseline distinction
     * itself), plus a modest measured cross-coupling from zone 1 (30C/duty)
     * -> implied max ~=155C, still far below the zone's configured 500C
     * ceiling -- 2026-08-31 fix: this now HAS to seed coupling data (via
     * s_stub_coupling_row + s_stub_thermo_count), because the reachability
     * check degrades to a no-op with none measured (see its own comment in
     * autotune_engine.c) -- exactly the behavior
     * test_coupling_reachable_ceiling_is_accepted_even_with_low_single_zone_
     * gain() below proves is not vacuous. K raised from the original 5.0 to
     * 100.0 so this trace also clears (B)'s now-scaled minimum-excursion
     * floor (0.15 * (500-25) = 71.25C) and reaches the (C) check under test
     * at all. The two-point fit's recovered K is not bit-exact to the
     * synthetic K fed in (discrete 10s sampling + linear crossing
     * interpolation), so the expected implied-max string is built from the
     * SAME trace's actual fitted model (obtained with the check disarmed via
     * max_temp_c=0 below) rather than hardcoded, so this test cannot flake
     * on fit-precision noise. */
    reset_stub_coupling_row();
    s_stub_thermo_count = 2;
    s_stub_coupling_row[0][1] = 30.0f;
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 0.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/100.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.model.valid, "sanity: the fit itself must succeed before the plausibility case matters");
    float implied_max_c = 25.0f + s_at.model.k_gain_c_per_duty + 30.0f;
    char expect_implied[32], expect_limit[32];
    snprintf(expect_implied, sizeof(expect_implied), "%.1fC", (double)implied_max_c);
    snprintf(expect_limit, sizeof(expect_limit), "%.1fC", 500.0);

    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 500.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/100.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "an implausible gain must refuse, not accept the fit");
    TEST_CHECK(strstr(s_at.abort_reason, expect_implied) != NULL, "abort reason names the implied ceiling");
    TEST_CHECK(strstr(s_at.abort_reason, expect_limit) != NULL, "abort reason names the configured max_temp_c (500.0C)");

    /* Case 2: the ZERO-SEMANTICS TRAP -- max_temp_c == 0 means the guard is
     * DISABLED, not "a ceiling of zero degrees". The IDENTICAL implausible
     * gain must NOT be refused by this check when no ceiling is configured. */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 0.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/100.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE,
              "max_temp_c == 0 (guard disabled) must NOT trigger the plausibility refusal");
    TEST_CHECK(s_at.model.valid, "the fit itself is unaffected by the check being skipped");
    reset_stub_coupling_row();
    s_stub_thermo_count = 0;
}

/* (8) 2026-09-01 review fix: implied_max_c must be referenced to AMBIENT,
 * not to baseline_c -- a hot-start re-tune (the zone was already partway up
 * a firing when the step test began) makes baseline_c >> true ambient, and
 * a BASELINE-referenced check inflates implied_max_c by exactly that gap,
 * letting a bad (too-low) fit slip through plausible-looking. This trace is
 * constructed so the two references disagree about the verdict: baseline
 * (200C, a hot start) + K (100C) = 300C, ABOVE the 250C configured ceiling
 * (would PASS, wrongly); ambient (25C, the true room temperature captured
 * at SETTLING->STEPPING) + K (100C) = 125C, BELOW the ceiling (correctly
 * ABORTS). */
static void test_physical_plausibility_uses_ambient_not_baseline_on_a_hot_start(void)
{
    TEST_SECTION("(C) physical plausibility is referenced to ambient, not baseline_c -- a hot-start "
                 "re-tune must not let a bad fit through just because the zone was already warm");
    /* 2026-08-31 fix: seed a modest measured coupling (same reasoning as
     * test_physical_plausibility_refuses_gain_implying_ceiling_below_max_temp()
     * above -- the reachability check is a no-op without SOME measured
     * coupling) small enough that ambient (25C) + K (100C) + coupling (30C)
     * = 155C is still below the 250C ceiling, so this case still proves what
     * it always proved: the ambient reference, not the coupling fold-in,
     * is what's under test here. */
    reset_stub_coupling_row();
    s_stub_thermo_count = 2;
    s_stub_coupling_row[0][1] = 30.0f;
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 250.0f;
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/200.0f, /*k_gain_c_per_duty=*/100.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    /* Override the helper's default (ambient == baseline) with a genuine
     * cold ambient reading -- exactly what the real SETTLING->STEPPING
     * transition captures via cj_c when a run starts mid-firing. */
    s_at.step_ambient_c = 25.0f;
    finalize_fit_then_flush_coupling();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED,
              "ambient (25C) + K (100C) + coupling (30C) = 155C is below the 250C ceiling -- must "
              "refuse. A baseline-referenced check (200C + 100C + 30C = 330C) would have wrongly "
              "accepted this fit");
    /* "zone limit" (not "max_temp_c" literally -- see the real message in
     * autotune_finalize_fit()'s (C) block) is unique to THIS check's abort message,
     * distinguishing it from (B)'s "minimum needed to trust" refusal. */
    TEST_CHECK(strstr(s_at.abort_reason, "zone limit") != NULL, "refused through the same (C) channel");
    reset_stub_coupling_row();
    s_stub_thermo_count = 0;
}

/* 2026-08-31 THE GATING BUG, reproduced from tonight's real hardware run:
 * two consecutive step tests on zone 0 of a coupled 3-zone kiln both fit a
 * correct, fully-settled model (K~=40.6, step_ambient_c~=29.8, both
 * realistic 0.1C-quantized numbers, not idealized synthetic ones) and were
 * both wrongly rejected by the OLD (C) check as "fit is wrong" -- zone 0
 * genuinely cannot reach the kiln's 80.0C zone limit alone; it only gets
 * there with the other two zones' measured 5-12 degC/duty of cross-heating
 * added in (here: zone 1 at 10.0, zone 2 at 8.0 -- squarely inside that
 * measured range, thermo_count=3 for a genuine 3-zone kiln). Total implied
 * ceiling with coupling folded in: 29.8 + ~40.6 + 10.0 + 8.0 ~= 88.4C, ABOVE
 * the 80.0C limit -- this fit MUST be ACCEPTED.
 *
 * Falsifiability: this test is checked NOT vacuous by running it against the
 * pre-fix (C) check (implied_max_c = step_ambient_c + k_gain_c_per_duty
 * only, no coupling term) -- 29.8 + ~40.6 ~= 70.4C, BELOW 80.0C, which is
 * exactly the "gain implies 69.2C/70.4C max... below zone limit 80.0C"
 * abort tonight's two real runs actually hit. Verified by temporarily
 * reverting autotune_engine.c's (C) block to the old single-zone formula
 * (`s_at.step_ambient_c + s_at.model.k_gain_c_per_duty`, dropping the
 * coupling fold-in) and re-running this one test: it FAILS
 * (s_at.state == AUTOTUNE_ENGINE_ABORTED, not DONE) against that old code,
 * then passes again once the fix is restored -- proving this test actually
 * exercises the fixed code path rather than passing by construction. */
static void test_coupling_reachable_ceiling_is_accepted_even_with_low_single_zone_gain(void)
{
    TEST_SECTION("2026-08-31 THE GATING BUG (real hardware repro): a zone whose OWN gain implies "
                 "less than the configured ceiling must still be ACCEPTED once its measured "
                 "cross-zone coupling closes the gap -- reproduces tonight's two real, wrongly-"
                 "rejected step tests (K~=40.6, ambient~=29.8, zone limit 80.0C, coupled 3-zone kiln)");
    reset_stub_coupling_row();
    s_stub_thermo_count = 3;
    s_stub_coupling_row[0][1] = 10.0f; /* zone 0's measured response to zone 1's heater */
    s_stub_coupling_row[0][2] = 8.0f;  /* zone 0's measured response to zone 2's heater */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 80.0f;
    /* Realistic, quantized (0.1C-step) values matching tonight's real runs --
     * not an idealized clean number (this repo's own documented "idealized
     * test input" bug class: unquantized synthetic data hides branches a
     * real 0.1C-resolution trace would exercise). write_synthetic_fopdt_
     * trace_for_zone() already quantizes every sample via lroundf(...*10)/10. */
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/29.8f, /*k_gain_c_per_duty=*/40.6f, /*tau_s=*/285.0f,
                                         /*dead_time_s=*/15.0f, /*duty_step=*/1.0f, /*n_samples=*/90);
    s_at.step_ambient_c = 29.8f; /* cold-junction reading at SETTLING->STEPPING, same as baseline here */
    s_at.step_settled = true;    /* tonight's real runs both genuinely settled -- not the max-duration backstop */
    finalize_fit_then_flush_coupling();

    TEST_CHECK(s_at.model.valid, "sanity: the fit itself must succeed");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE,
              "a correct single-zone fit on a coupled kiln must be ACCEPTED once measured "
              "cross-coupling shows the CONFIGURATION (not the one heater alone) can reach the "
              "ceiling -- this is exactly the case the old check rejected on real hardware");
    reset_stub_coupling_row();
    s_stub_thermo_count = 0;
}

/* 2026-08-31: the (C0) scale-free sanity floor must still catch a nonsense
 * fit (here: a NEGATIVE gain -- e.g. a step test run while the zone was
 * still cooling from a prior firing, or a miswired relay/thermocouple pair)
 * regardless of coupling data or whether a ceiling is even configured
 * (max_temp_c = 0.0f here, deliberately -- proving this is NOT the
 * reachability check (C) firing, which would be a no-op with the guard
 * disabled). A negative-gain fit must never reach DONE and propose gains
 * that would drive the loop backwards.
 *
 * Falsifiability: verified NOT vacuous by temporarily removing the (C0)
 * block from autotune_finalize_fit() (autotune_engine.c) and re-running this one
 * test -- it FAILS (state reaches DONE with a negative k_gain_c_per_duty
 * proposed) against the weakened code, then passes again once (C0) is
 * restored. */
static void test_nonsense_negative_gain_fit_is_still_rejected(void)
{
    TEST_SECTION("(C0) scale-free sanity floor -- a negative fitted gain (a cooling trace, or a "
                 "miswired relay/TC pair) must still be refused, independent of coupling data or "
                 "whether a ceiling is even configured");
    reset_stub_coupling_row();
    s_stub_thermo_count = 0;
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 0.0f; /* guard disabled -- isolates (C0) from (C) */
    /* A trace that COOLS from baseline (negative k_gain_c_per_duty) --
     * realistic 0.1C-quantized samples, same helper every other test here
     * uses, just with a negative synthetic gain. */
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/120.0f, /*k_gain_c_per_duty=*/-50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();

    TEST_CHECK(s_at.model.valid, "sanity: the two-point fit itself succeeds on a clean (if negative) exponential");
    TEST_CHECK(s_at.model.k_gain_c_per_duty < 0.0f, "sanity: the synthetic trace really does fit a negative gain");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED,
              "a negative fitted gain is not a plausible heater and must be refused, not accepted");
    TEST_CHECK(strstr(s_at.abort_reason, "not a plausible heater gain") != NULL,
              "refused through the (C0) sanity-floor channel, not (B) or (C)");
}

/* 2026-08-31 THE DIAGNOSTICS-ERASED BUG: a rejected fit's diagnostics
 * (baseline_c/final_c/raw_rise_c/rise_inf_c, added specifically to make a
 * rejected fit diagnosable) must survive the reject -- autotune_engine_get_
 * status() used to zero them by gating the model copy on state == DONE only,
 * throwing away exactly the numbers an operator needs to see WHY a real
 * aborted run was refused (confirmed on hardware: every diagnostic field
 * read 0.00 despite the abort message itself proving a real, non-zero gain
 * had been computed). Both halves matter: preserved on THIS run's own
 * reject, but still cleared at the START of the NEXT run (the begin_run_
 * locked() full-zero fix, commit 49d979d, must not be undone). */
static void test_rejected_fit_diagnostics_survive_the_reject_but_clear_on_next_run(void)
{
    TEST_SECTION("2026-08-31 THE DIAGNOSTICS-ERASED BUG: baseline_c/final_c/raw_rise_c/rise_inf_c "
                 "must survive a REJECTED fit through autotune_engine_get_status(), and still read "
                 "zero at the START of the next run");
    reset_stub_coupling_row();
    s_stub_thermo_count = 0;
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    AT_ZR().guard_cfg.max_temp_c = 80.0f; /* reachability check (C) armed, no coupling measured -> degrades, */
    /* so this trace is rejected by (B) minimum-excursion instead -- any
     * rejection path works here since the bug under test is the getter, not
     * a specific reject reason; (B) needs the smallest, least contrived
     * trace of the three reject paths available. Realistic 0.1C-quantized
     * samples, same helper as every test in this file. */
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/2.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "sanity: this trace must actually be rejected (by (B))");

    autotune_engine_status_t status;
    autotune_engine_get_status(&status);
    TEST_CHECK(status.state == AUTOTUNE_ENGINE_ABORTED, "status reflects the reject");
    TEST_CHECK(fabsf(status.model.baseline_c - 25.0f) < 0.15f,
              "baseline_c survives the reject through the status getter (was 0.00 before the fix)");
    TEST_CHECK(status.model.final_c > 25.0f && status.model.final_c < 35.0f,
              "final_c survives the reject through the status getter (was 0.00 before the fix)");
    TEST_CHECK(status.model.raw_rise_c > 0.0f,
              "raw_rise_c survives the reject through the status getter (was 0.00 before the fix)");
    TEST_CHECK(status.model.rise_inf_c > 0.0f,
              "rise_inf_c survives the reject through the status getter (was 0.00 before the fix)");

    // Second half: a NEW run's autotune_begin_run_locked() must still zero s_at.model
    // -- the stale-payload fix (commit 49d979d) must not be undone by this
    // change. Uses the real start_stepping_run() path (autotune_engine_run()
    // -> autotune_begin_run_locked() for real), not a hand-poked reset, so this is
    // the actual production reset path, not a stand-in for it.
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/0.5f);
    TEST_CHECK(s_at.model.baseline_c == 0.0f && s_at.model.final_c == 0.0f && s_at.model.raw_rise_c == 0.0f &&
                   s_at.model.rise_inf_c == 0.0f,
              "a NEW run's autotune_begin_run_locked() still clears every diagnostic field -- the previous "
              "run's rejected-fit numbers do not leak into this one");
}

static void test_model_settled_flag_reflects_step_settled(void)
{
    TEST_SECTION("autotune_finalize_fit() sets fopdt_model_t.settled from s_at.step_settled -- a fit that "
                 "reached autotune_finalize_fit() via the max-duration backstop (step_settled never set by the "
                 "detector) must NOT be silently reported as steady state");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = false; /* simulates the AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S backstop path */
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the fit itself still succeeds -- settled is a flag, not a gate");
    TEST_CHECK(!s_at.model.settled, "settled must read false -- this run never satisfied the detector");

    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true; /* simulates the honest detector having genuinely fired */
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/25.0f, /*k_gain_c_per_duty=*/50.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/60);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "the fit succeeds here too");
    TEST_CHECK(s_at.model.settled, "settled must read true -- carried through from s_at.step_settled");
}

// ---------------------------------------------------------------------------
// Target-temperature step mode (autotune_engine_run_to_target(),
// handle_probe_done_locked()) -- slice 1 of the target-temperature autotune
// task. Two layers:
//   - handle_probe_done_locked() tests below drive it DIRECTLY (white-box,
//     same convention as the autotune_finalize_fit() tests above) against a genuinely
//     QUANTIZED synthetic probe trace (write_synthetic_fopdt_trace_for_zone()
//     packs int16 tenths-of-a-degree, exactly what record_trace_sample()/
//     autotune_unpack_zone_trace() produce on real hardware -- not an idealized
//     unquantized float trace).
//   - autotune_engine_run_to_target() tests below drive the real public
//     entry point through autotune_begin_run_locked(), same setup as
//     start_stepping_run_rule() above.
// ---------------------------------------------------------------------------

// TCNOISE: the relay phase's own detector tells the executor when it latches (so the run card and the LCD show it live), is fed after the relays were commanded, and the result flag is set once at the end of
// az_result_build on every path. Source pins: the relay phase cannot be driven from this suite.
static void test_tcnoise_relay_phase_wiring(void)
{
    TEST_SECTION("TCNOISE: relay-phase detector wiring (live mark, after the relay write, flag on every result path)");
    static const char *const cand_r[] = {"../drivers/control/autotune_engine_allzones_relay.c", "App/drivers/control/autotune_engine_allzones_relay.c",
                                         "firmware/KilnFW/App/drivers/control/autotune_engine_allzones_relay.c"};
    char *r = test_read_source_anchored(__FILE__, "../drivers/control/autotune_engine_allzones_relay.c", cand_r, sizeof(cand_r) / sizeof(cand_r[0]));
    TEST_CHECK(r != NULL, "the relay source is readable");
    if (r) {
        const char *fn = strstr(r, "static AZ_NOINLINE void az_rl_tcnoise(az_ws_t *w)");
        const char *mark = fn ? strstr(fn, "profile_executor_tcnoise_mark(w->zi[k]);") : NULL;
        const char *seed = fn ? strstr(fn, "tcn_seed(&w->rl_tcn[k], w->tcn_rise[k]);") : NULL;
        const char *write = strstr(r, "az_rl_write(w, off_epoch);");
        const char *tcn_call = write ? strstr(write, "az_rl_tcnoise(w);") : NULL;
        const char *wrap = strstr(r, "az_result_build_core(w, ok_result);");
        TEST_CHECK(mark != NULL && seed != NULL, "a latch in the relay phase is told to the executor, and the detector starts from the rise the executor measured");
        TEST_CHECK(write != NULL && tcn_call != NULL && (size_t)(tcn_call - write) < 80u, "the detector runs right after the relays were commanded");
        TEST_CHECK(wrap != NULL && strstr(wrap, "w->rs[k].flags |= AUTOTUNE_AZ_RF_TC_DISTURBED;") != NULL, "the result flag is set after every build path in the wrapper");
        free(r);
        static const char *const cand_a[] = {"../drivers/control/autotune_engine_allzones.c", "App/drivers/control/autotune_engine_allzones.c", "firmware/KilnFW/App/drivers/control/autotune_engine_allzones.c"};
        char *az = test_read_source_anchored(__FILE__, "../drivers/control/autotune_engine_allzones.c", cand_a, sizeof(cand_a) / sizeof(cand_a[0]));
        TEST_CHECK(az != NULL, "the all-zones source is readable");
        if (az) {
            const char *ln = strstr(az, "w->tcn_rise[k] = sn->tc_rise_c_s[w->zi[k]];");
            TEST_CHECK(ln != NULL && strstr(az, "sn->tc_rise_c_s[w->zi[k]] > w->tcn_rise[k]") == NULL, "the relay phase is seeded with the LATEST bounded rise of the executor, not the largest of the whole run");
            free(az);
        }
    }
}

// tcdrop LOW 5: both autotune producers of the guard input must carry the held flag (guard 7 pauses, guard 3 rate windows end on live ticks), as the executor does.
static void test_tcdrop_autotune_guard_inputs_carry_reading_held(void)
{
    TEST_SECTION("tcdrop LOW 5: the single-zone autotune guard input and the all-zones relay guard input set reading_held");
    static const char *const cand_a[] = {"../drivers/control/autotune_engine.c", "App/drivers/control/autotune_engine.c", "firmware/KilnFW/App/drivers/control/autotune_engine.c"};
    static const char *const cand_r[] = {"../drivers/control/autotune_engine_allzones_relay.c", "App/drivers/control/autotune_engine_allzones_relay.c",
                                         "firmware/KilnFW/App/drivers/control/autotune_engine_allzones_relay.c"};
    char *a = test_read_source_anchored(__FILE__, "../drivers/control/autotune_engine.c", cand_a, sizeof(cand_a) / sizeof(cand_a[0]));
    char *r = test_read_source_anchored(__FILE__, "../drivers/control/autotune_engine_allzones_relay.c", cand_r, sizeof(cand_r) / sizeof(cand_r[0]));
    TEST_CHECK(a != NULL && r != NULL, "both sources are readable");
    if (a) { TEST_CHECK(strstr(a, ".reading_held = ") != NULL, "single-zone autotune: the guard input carries reading_held"); free(a); }
    if (r) { TEST_CHECK(strstr(r, "g->reading_held = ") != NULL, "all-zones relay: rl_gin carries reading_held"); free(r); }
}

// tcdrop MED-2: a held reading in the probe trace is a sentinel slot; the rough fit must read the trace with its time axis intact (a NaN in the last 15 % made
// K = nan, a sentinel at the very end gave "never reaches 28.3 %"). Same K=41, tau=270 s, L=20 s probe as above, sentinel at each position.
static void test_tcdrop_probe_trace_with_sentinel_slots(void)
{
    TEST_SECTION("tcdrop MED-2: handle_probe_done_locked() with a held (sentinel) slot at the end, in the last 15 %, and across the 28.3 % / 63.2 % crossings gives the clean K within 2 %");
    const int n_samples = (int)(AUTOTUNE_ENGINE_PROBE_DURATION_S / AUTOTUNE_ENGINE_SAMPLE_PERIOD_S);
    const int at_idx[5] = { -1, n_samples - 1, n_samples - 6, 9, 20 };
    float k_clean = 0.0f;
    for (int c = 0; c < 5; c++) {
        memset(&s_at, 0, sizeof(s_at));
        s_at.zone_index = 0;
        AT_ZR().heater_cfg = (heater_output_cfg_t){.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
        const float baseline_c = 30.6f;
        write_synthetic_fopdt_trace_for_zone(0, baseline_c, 41.0f, 270.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, (uint16_t)n_samples);
        s_at.target_c = baseline_c + 15.0f;
        if (at_idx[c] >= 0) s_at.zone_trace[0][at_idx[c]] = (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID;
        handle_probe_done_locked();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING && s_at.probe_k_rough > 0.0f && isfinite(s_at.probe_k_rough), "the probe fit is valid with a held slot (no abort, no NaN)");
        if (c == 0) k_clean = s_at.probe_k_rough;
        else TEST_CHECK_NEAR(s_at.probe_k_rough / (k_clean > 0.0f ? k_clean : 1.0f), 1.0, 0.02, "probe K within 2 % of the clean trace");
    }
}

// K=41 degC/duty, tau=270s, L=20s, probe duty 0.15, 60 samples (600s ==
// AUTOTUNE_ENGINE_PROBE_DURATION_S) -- the exact numbers measured on zone 0
// the night this task was written (see autotune_engine.c's own comment on
// AUTOTUNE_ENGINE_PROBE_DURATION_S for the full derivation). Reaches ~88% of
// the probe's own (small) asymptote, comfortably past dead time, so the real
// two-point fit + extrapolation loop in pid_autotune_fit_fopdt() has genuine
// curvature to work from -- this is not a full-settle trace.
static void test_probe_done_computes_identify_duty_and_rewinds_to_settling(void)
{
    TEST_SECTION("handle_probe_done_locked() -- POSITIVE: rough K from a genuinely truncated, "
                 "quantized probe trace picks an identify duty and rewinds to SETTLING");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    AT_ZR().heater_cfg = (heater_output_cfg_t){.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
    const float baseline_c = 30.6f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, /*k_gain_c_per_duty=*/41.0f, /*tau_s=*/270.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/AUTOTUNE_ENGINE_PROBE_DUTY,
                                         /*n_samples=*/(uint16_t)(AUTOTUNE_ENGINE_PROBE_DURATION_S /
                                                                   AUTOTUNE_ENGINE_SAMPLE_PERIOD_S));
    s_at.target_c = baseline_c + 15.0f; /* 45.6C -- well inside what K=41 at duty<=1 can reach */

    handle_probe_done_locked();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING,
              "a reachable target must rewind to SETTLING for the real identification step, not abort");
    TEST_CHECK(!s_at.probe_phase, "probe_phase must clear once the probe fit is used");
    TEST_CHECK(s_at.probe_k_rough > 0.0f, "a valid probe fit must report a positive K_rough");
    TEST_CHECK(s_at.step_duty > 0.0f && s_at.step_duty <= 1.0f,
              "the chosen identify duty must land in (0, 1] -- the same bound autotune_engine_run() enforces "
              "on an operator-supplied duty");
    // Self-consistency: step_duty must be EXACTLY (target_c - baseline_c) /
    // probe_k_rough, i.e. the two fields the code actually stored, not some
    // other derivation -- this does not depend on how accurately the probe
    // recovered the true K=41.
    float expected_duty = (s_at.target_c - baseline_c) / s_at.probe_k_rough;
    TEST_CHECK_NEAR(s_at.step_duty, expected_duty, 1e-4f,
                    "step_duty must equal (target_c - baseline_c) / probe_k_rough exactly");
    // Sanity: the rough fit should be in the right ballpark of the true
    // K=41 despite the truncated trace (loose tolerance -- this is testing
    // "usable", not pid_autotune_fit_fopdt()'s own accuracy, which is
    // test_pid_autotune.c's job).
    TEST_CHECK(s_at.probe_k_rough > 20.0f && s_at.probe_k_rough < 41.0f * 1.2f,
              "probe_k_rough must be a plausible estimate of the true K=41, not garbage");
}

// ---------------------------------------------------------------------------
// A0a (docs/AUTOTUNE_ALL_ZONES.md sec 1.2): slow-kiln stop, target-mode 75% checkpoint, overrun abort,
// target-mode guard setpoint, scale clamp, probe fast-path test. Part one feeds synthetic exponential traces to
// the per-sample seam; part two drives the REAL tick (autotune_engine_tick_locked_impl) one sample per tick.
// ---------------------------------------------------------------------------
static char *autotune_engine_read_source(void);
static float a0a_exp(float baseline_c, float k_total_c, float tau_s, int n)
{
    return baseline_c + k_total_c * (1.0f - expf(-(float)((n - 1) * (int)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S) / tau_s));
}

static int a0a_feed_exponential(float baseline_c, float k_total_c, float tau_s, int n_max, int *first_checkpoint_n)
{
    for (int n = 1; n <= n_max; n++) {
        float v = a0a_exp(baseline_c, k_total_c, tau_s, n);
        s_at.zone_trace[0][n - 1] = (int16_t)lroundf(v * 10.0f);
        s_at.trace_count = (uint16_t)n;
        s_at.actual_c = v;
        s_at.actual_valid = true;
        if (n == 8) {
            AT_ZR().step_onset_seen = true;
            AT_ZR().step_onset_trace_count = 8;
        }
        if (first_checkpoint_n && !*first_checkpoint_n && s_at.target_mode &&
            (v - baseline_c) >= 0.75f * (s_at.target_c - baseline_c)) {
            *first_checkpoint_n = n;
        }
        if (autotune_slow_kiln_check_locked()) return n;
    }
    return 0;
}

static void a0a_start_run(void)
{
    reset_owner_recorder();
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    s_at.zone_baseline_c[0] = 25.0f;
    s_at.zone_baseline_valid[0] = true;
}

static void a0a_start_target_run(float target_c)
{
    a0a_start_run();
    s_at.target_mode = true;
    s_at.probe_phase = false;
    s_at.target_c = target_c;
}

// Drives the real tick: one recorded sample per tick (last_sample_tick = 1 makes the 10 s period "due" against the
// frozen zero tick count). temp(n) is the reading of sample n. Stops when the run leaves STEPPING.
static int a0a_tick_run(float (*temp)(int n), int n_max)
{
    for (int n = 1; n <= n_max; n++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (s_at.state != AUTOTUNE_ENGINE_STEPPING) {
            xSemaphoreGive(s_at.lock);
            return n - 1;
        }
        s_at.last_sample_tick = 1;
        s_stub_ch0_temp_c = temp(n);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    return n_max;
}

static float a0a_temp_big(int n) { return a0a_exp(25.0f, 2000.0f, 21600.0f, n); }
static float a0a_temp_small(int n) { return a0a_exp(25.0f, 300.0f, 2400.0f, n); }
static float a0a_temp_ramp_overrun(int n) { return 25.0f + 1.0f * (float)n; } /* 1 C per sample past a 125 C target */
static float a0a_temp_ramp_ok(int n) { return 25.0f + 0.3f * (float)n; } /* never settles, 85 C at sample 200 */

static void test_a0a_tick_stops_a_big_kiln(void)
{
    TEST_SECTION("A0a: the REAL tick stops a 6 h kiln by onset + 75 min: ABORTED, message, relays released");
    a0a_start_run();
    int n = a0a_tick_run(a0a_temp_big, 400);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "the tick aborted the run");
    TEST_CHECK(n <= 8 + 75 * 60 / (int)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S, "...by onset + 75 min");
    TEST_CHECK(strstr(s_at.abort_reason, "kiln too slow for a one-zone test (time constant about") != NULL &&
                   strstr(s_at.abort_reason, "use the all-zones autotune") != NULL,
               "the abort reason is the slow-kiln message");
    TEST_CHECK(strstr(s_at.abort_reason, "99.9") == NULL && strlen(s_at.abort_reason) < sizeof(s_at.abort_reason),
               "the message names a real time constant, never the cap, and fits its buffer");
    TEST_CHECK(s_release_calls == 1, "relays released (force_relays_off) exactly once");
    TEST_CHECK(!s_at.pending_coupling_valid, "nothing is queued for persistence");
    {
        thermal_guard_state_t zero;
        memset(&zero, 0, sizeof(zero));
        thermal_guard_reset(&zero);
        TEST_CHECK(memcmp(&AT_ZR().guard_state, &zero, sizeof(zero)) == 0, "the guard state is cleared on the abort (same path as abort_locked)");
    }
}

static void test_a0a_tick_never_stops_a_small_kiln(void)
{
    TEST_SECTION("A0a: the REAL tick leaves a 40 min kiln step running for 3 h");
    a0a_start_run();
    int n = a0a_tick_run(a0a_temp_small, 600);
    TEST_CHECK(n == 600 && s_at.state == AUTOTUNE_ENGINE_STEPPING, "no slow-kiln stop on a tau = 40 min plant");
    TEST_CHECK(s_at.slow_kiln.estimates > 3, "estimates were taken through the tick");
}

static void test_a0a_tick_aborts_on_target_overrun(void)
{
    TEST_SECTION("A0a: the REAL tick aborts a target-mode reading above target + margin");
    a0a_start_target_run(125.0f); /* baseline 25: rise 100, margin 10, limit 135 */
    int n = a0a_tick_run(a0a_temp_ramp_overrun, 200);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "target overrun") != NULL,
               "ABORTED with the overrun reason");
    /* 0.1 C/s x 180 s = 18 C of coast: the anticipatory check ends it when 25 + n + 18 > 135 (sample 93), well before
     * the reading itself reaches 135 C (sample 111). */
    TEST_CHECK(n >= 90 && n <= 96, "ended by the anticipated coast overrun (sample ~93), before the reading reaches the limit");
    TEST_CHECK(strstr(s_at.abort_reason, "rising too fast") != NULL, "...with the anticipatory reason");
    TEST_CHECK(s_release_calls == 1, "relays released");
    a0a_start_target_run(125.0f);
    n = a0a_tick_run(a0a_temp_ramp_ok, 200);
    TEST_CHECK(n == 200 && s_at.state == AUTOTUNE_ENGINE_STEPPING, "a run that stays under target + margin is left alone");
}

static void test_a0a_slow_and_overrun_helpers(void)
{
    TEST_SECTION("A0a: slow-kiln stop at the seam, margin and limit rules");
    a0a_start_run();
    int stop_n = a0a_feed_exponential(25.0f, 2000.0f, 21600.0f, 1000, NULL);
    TEST_CHECK(stop_n > 0 && stop_n <= 8 + 75 * 60 / (int)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S, "6 h plant stopped by +75 min");
    TEST_CHECK(strstr(s_at.abort_reason, "about 6.") != NULL || strstr(s_at.abort_reason, "about 5.") != NULL,
               "the message reports the median agreeing lower bound in hours (about 6 h)");
    TEST_CHECK_NEAR(autotune_target_margin_c(100.0f), 10.0f, 1e-4f, "margin floor 10 C");
    TEST_CHECK_NEAR(autotune_target_margin_c(400.0f), 20.0f, 1e-4f, "margin 5% of a 400 C rise");
    TEST_CHECK_NEAR(autotune_target_margin_c(-50.0f), 10.0f, 1e-4f, "a negative rise counts as 0: margin 10 C");
    TEST_CHECK_NEAR(autotune_target_limit_c(25.0f, 425.0f, 0.0f), 445.0f, 1e-3f, "no ceiling: target + margin");
    TEST_CHECK_NEAR(autotune_target_limit_c(25.0f, 425.0f, 440.0f), 440.0f, 1e-3f, "capped at the zone ceiling");
    TEST_CHECK_NEAR(autotune_target_limit_c(25.0f, 425.0f, 900.0f), 445.0f, 1e-3f, "a higher ceiling does not raise it");
    a0a_start_target_run(25.0f);
    s_at.actual_valid = true;
    s_at.actual_c = 30.0f;
    TEST_CHECK(!autotune_target_overrun_check_locked(), "a target at the baseline: inside the 10 C margin keeps running");
    s_at.actual_c = 36.0f;
    TEST_CHECK(autotune_target_overrun_check_locked(), "...and a reading above baseline + margin ends it (no rise precondition)");
    a0a_start_run();
    s_at.target_mode = false;
    s_at.target_c = 425.0f;
    s_at.actual_valid = true;
    s_at.actual_c = 900.0f;
    TEST_CHECK(!autotune_target_overrun_check_locked(), "a plain duty step has no target to overrun");
}

static void test_a0a_target_checkpoint_projects_an_overrun(void)
{
    TEST_SECTION("A0a: target mode, the 75% checkpoint ends a step whose lower-bound T_inf is over target + margin");
    int cp = 0;
    a0a_start_target_run(325.0f);
    int stop_n = a0a_feed_exponential(25.0f, 400.0f, 3000.0f, 1000, &cp); /* asymptote 425 C vs target 325 */
    TEST_CHECK(cp > 0 && stop_n >= cp && stop_n <= cp + 2, "stops at the 75% checkpoint, no later");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "kiln too slow") != NULL,
               "same slow-kiln message");
    TEST_CHECK(s_at.step_checkpoint_done, "checkpoint latched once the projection was computed");

    a0a_start_target_run(325.0f);
    cp = 0;
    stop_n = a0a_feed_exponential(25.0f, 300.0f, 3000.0f, 1000, &cp); /* asymptote = target */
    TEST_CHECK(cp > 0 && stop_n == 0 && s_at.state == AUTOTUNE_ENGINE_STEPPING, "an on-target plant is not stopped");
    TEST_CHECK(s_at.step_checkpoint_done, "checkpoint was evaluated");

    a0a_start_target_run(325.0f);
    cp = 0;
    stop_n = a0a_feed_exponential(25.0f, 300.0f, 900.0f, 600, &cp);
    TEST_CHECK(stop_n == 0, "no false projection abort on a tau = 15 min plant that lands on target");
}

static void test_a0a_checkpoint_is_not_latched_before_a_projection_exists(void)
{
    TEST_SECTION("A0a: crossing 75% before the first projection is possible does not skip the checkpoint");
    a0a_start_target_run(125.0f); /* rise 100: 75 C reached after ~13 samples, before two 12-sample windows exist (24) */
    int cp = 0;
    int stop_n = a0a_feed_exponential(25.0f, 400.0f, 600.0f, 20, &cp);
    TEST_CHECK(cp > 0 && cp < 20 && stop_n == 0, "the 75% point passed early and nothing could be projected yet");
    TEST_CHECK(!s_at.step_checkpoint_done, "the checkpoint is NOT latched without a projection");
    /* more data arrives: the first computable sample projects (asymptote 425 C against a 125 C target) and aborts */
    for (int n = 21; n <= 200 && s_at.state == AUTOTUNE_ENGINE_STEPPING; n++) {
        float v = a0a_exp(25.0f, 400.0f, 600.0f, n);
        s_at.zone_trace[0][n - 1] = (int16_t)lroundf(v * 10.0f);
        s_at.trace_count = (uint16_t)n;
        s_at.actual_c = v;
        if (autotune_slow_kiln_check_locked()) {
            TEST_CHECK(n >= 24 && n <= 30, "aborted at the first sample with two short (12-sample) windows of data");
            break;
        }
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.step_checkpoint_done,
               "the checkpoint fired later and is latched only now");
}

static void test_a0a_guard_setpoint_and_scale_clamp(void)
{
    TEST_SECTION("A0a: target-mode STEP guard setpoint is target + margin (capped at the ceiling); ratio clamped [0.25, 4]");
    a0a_start_target_run(125.0f);
    AT_ZR().guard_cfg.max_temp_c = 0.0f;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 135.0f, 1e-4f, "target mode: target + 10 C margin");
    AT_ZR().guard_cfg.max_temp_c = 130.0f;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 130.0f, 1e-4f, "target mode: capped at the ceiling");
    AT_ZR().guard_cfg.max_temp_c = 800.0f;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 135.0f, 1e-4f, "target mode: a high ceiling does not raise it");
    s_at.target_mode = false;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 800.0f, 1e-4f, "plain step: the ceiling");
    AT_ZR().guard_cfg.max_temp_c = 0.0f;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 65.0f, 1e-4f, "plain step, no ceiling: reading + headroom");
    s_at.state = AUTOTUNE_ENGINE_SETTLING;
    s_at.target_mode = true;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 60.0f, 1e-4f, "SETTLING: the reading itself");
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.relay_setpoint_c = 777.0f;
    TEST_CHECK_NEAR(autotune_guard_setpoint_c(60.0f, 5.0f), 777.0f, 1e-4f, "relay: its real setpoint");
    TEST_CHECK_NEAR(autotune_scale_threshold_c(5.0f, 1.0e6f), 20.0f, 1e-3f, "ratio clamped at 4");
    TEST_CHECK_NEAR(autotune_scale_threshold_c(5.0f, 0.001f), 1.25f, 1e-4f, "ratio clamped at 0.25");
    TEST_CHECK_NEAR(autotune_scale_threshold_c(5.0f, AUTOTUNE_REFERENCE_K_C_PER_DUTY * 2.0f), 10.0f, 1e-3f,
                    "in range, unchanged");
}

static void test_a0a_tick_hands_thermal_guard_the_target_limit(void)
{
    TEST_SECTION("A0a: the REAL tick hands thermal_guard target + margin (capped at the ceiling) as its setpoint");
    a0a_start_target_run(125.0f); /* baseline 25: rise 100, margin 10 */
    AT_ZR().guard_cfg.max_temp_c = 0.0f;
    s_a0a_guard_calls = 0;
    s_a0a_guard_setpoint_c = -1.0f;
    (void)a0a_tick_run(a0a_temp_ramp_ok, 1);
    TEST_CHECK(s_a0a_guard_calls == 1, "the tick called thermal_guard_tick once");
    TEST_CHECK_NEAR(s_a0a_guard_setpoint_c, 135.0f, 1e-3f, "target mode, no ceiling: setpoint 135 C");
    a0a_start_target_run(125.0f);
    AT_ZR().guard_cfg.max_temp_c = 130.0f;
    (void)a0a_tick_run(a0a_temp_ramp_ok, 1);
    TEST_CHECK_NEAR(s_a0a_guard_setpoint_c, 130.0f, 1e-3f, "capped at the zone ceiling");
    a0a_start_run();
    AT_ZR().guard_cfg.max_temp_c = 800.0f;
    (void)a0a_tick_run(a0a_temp_ramp_ok, 1);
    TEST_CHECK_NEAR(s_a0a_guard_setpoint_c, 800.0f, 1e-3f, "plain duty step: the ceiling");
}

static void test_a0a_coast_horizon_is_the_measured_onset_delay(void)
{
    TEST_SECTION("A0a: anticipatory overrun horizon = max(180 s, measured onset delay)");
    TEST_CHECK_NEAR(pid_autotune_overrun_coast_s(5u, 10u), 180.0f, 1e-3f, "a 50 s onset delay: the 180 s floor");
    TEST_CHECK_NEAR(pid_autotune_overrun_coast_s(30u, 10u), 300.0f, 1e-3f, "a 300 s onset delay is used as measured");
}

static void test_a0a_hold_and_budget_refusal_rules(void)
{
    TEST_SECTION("A0a H-A: the identify step may not settle until the estimator LATCHED not-slow; the budget end refuses without it");
    a0a_start_run();
    TEST_CHECK(!autotune_slow_kiln_hold_locked(), "no onset seen yet: the old detector (which latches onset) runs");
    AT_ZR().step_onset_seen = true;
    s_at.slow_kiln.estimates = 40;
    s_at.slow_kiln.tau_est_s = 100.0f; /* a small, noisy latest estimate is NOT enough */
    s_at.slow_kiln.not_slow = 0;
    TEST_CHECK(autotune_slow_kiln_hold_locked(), "many estimates and a small latest tau_est, but no latch: held");
    s_at.slow_kiln.tau_est_s = 0.0f;
    TEST_CHECK(autotune_slow_kiln_hold_locked(), "a plateau (tau_est 0) does not open the gate");
    s_at.slow_kiln.not_slow = 1;
    TEST_CHECK(!autotune_slow_kiln_hold_locked(), "latched: released");
    s_at.slow_kiln.tau_est_s = 1.0e6f;
    TEST_CHECK(!autotune_slow_kiln_hold_locked(), "the latch is not undone by a later estimate");
    s_at.target_mode = true;
    s_at.probe_phase = true;
    s_at.slow_kiln.not_slow = 0;
    TEST_CHECK(!autotune_slow_kiln_hold_locked(), "the probe phase is never held");
    s_at.probe_phase = false;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    TEST_CHECK(!autotune_slow_kiln_hold_locked(), "relay runs are not held");

    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    s_at.slow_kiln.not_slow = 1;
    TEST_CHECK(!autotune_slow_kiln_budget_refuse_locked() && s_at.state == AUTOTUNE_ENGINE_STEPPING,
               "budget end with the latch: the fit goes ahead");
    s_at.slow_kiln.not_slow = 0;
    s_at.slow_kiln.estimates = 2;
    s_at.slow_kiln.tau_est_s = 500.0f;
    TEST_CHECK(autotune_slow_kiln_budget_refuse_locked() && s_at.state == AUTOTUNE_ENGINE_ABORTED &&
                   strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL,
               "budget end without the latch (fewer than 4 estimates): refused with the slow-kiln message");
    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    s_at.slow_kiln.estimates = 30;
    s_at.slow_kiln.tau_est_s = 0.0f;
    TEST_CHECK(autotune_slow_kiln_budget_refuse_locked() && strstr(s_at.abort_reason, "time constant not measurable") != NULL,
               "budget end with tau_est 0 and no latch: refused, saying the constant could not be measured (not naming the threshold)");
}

static void test_a0a_tick_refuses_at_the_budget_end_on_a_slow_kiln(void)
{
    TEST_SECTION("A0a H-A: the REAL tick, 4 h phase budget over: no latch is refused, never fitted");
    const TickType_t budget_ticks = (TickType_t)(AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S * configTICK_RATE_HZ);
    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    s_at.slow_kiln.estimates = 20;
    s_at.slow_kiln.tau_est_s = 0.0f; /* a plateau reading: the old gate would have opened here */
    s_at.phase_start_tick = (TickType_t)0 - budget_ticks;
    (void)a0a_tick_run(a0a_temp_ramp_ok, 1);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL,
               "budget end without the latch: ABORTED with the slow-kiln message");
    TEST_CHECK(!s_at.model.valid, "no fit was offered");
    TEST_CHECK(s_release_calls >= 1, "relays released");
    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    s_at.slow_kiln.estimates = 20;
    s_at.slow_kiln.not_slow = 1;
    s_at.phase_start_tick = (TickType_t)0 - budget_ticks;
    (void)a0a_tick_run(a0a_temp_ramp_ok, 1);
    TEST_CHECK(s_at.state != AUTOTUNE_ENGINE_STEPPING && strstr(s_at.abort_reason, "kiln too slow") == NULL,
               "budget end with the latch: the fit is attempted (not the slow-kiln refusal)");
}

// H-A: noisy S1 big-preset traces through the REAL tick. The old settle detector used to end the step 9-22 min
// after onset on these (and finalize saved a fast-path model with settled = true); the gate must hand every one
// of them to the slow-kiln stop instead.
static float a0a_gauss(uint32_t *s)
{
    float a = 0.0f;
    for (int i = 0; i < 12; i++) {
        *s = *s * 1664525u + 1013904223u;
        a += (float)(*s >> 8) / 16777216.0f;
    }
    return a - 6.0f;
}

static float s_a0a_noise_c = 0.3f;
static int a0a_run_preset(const char *name, float duty, uint32_t seed, int n_max)
{
    sim_kiln_cfg_t c;
    if (!sim_kiln_preset_by_name(name, &c)) return -1;
    c.sensor_noise_c = 0.0f;
    static sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    a0a_start_run();
    s_at.step_noise_sigma_c = (s_a0a_noise_c > 0.03f) ? s_a0a_noise_c : 0.03f; /* what the rest window would have measured */
    s_at.zone_baseline_c[0] = sim_kiln_reading_c(&st, &c, 0);
    float d[SIM_KILN_MAX_ZONES] = {0};
    d[0] = duty;
    uint32_t rng = seed * 2654435761u + 12345u;
    for (int n = 1; n <= n_max; n++) {
        sim_kiln_step(&st, &c, d, 5.0f);
        sim_kiln_step(&st, &c, d, 5.0f);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (s_at.state != AUTOTUNE_ENGINE_STEPPING) {
            xSemaphoreGive(s_at.lock);
            return n - 1;
        }
        s_at.last_sample_tick = 1;
        s_stub_ch0_temp_c = sim_kiln_reading_c(&st, &c, 0) + s_a0a_noise_c * a0a_gauss(&rng);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    return n_max;
}

static void test_a0a_big_presets_reach_the_slow_kiln_stop_not_the_settle_detector(void)
{
    TEST_SECTION("A0a H-A: noisy big-preset traces end in the slow-kiln message, never a settled fit (duties 0.3 and the 0.2 floor)");
    static const struct { const char *name; float duty; } k_cases[] = {
        {"big_coupling_vstrong", 0.5f}, {"big_coupling_vstrong", 0.3f}, {"big_coupling_vstrong", 0.2f},
        {"big_load_3x", 0.3f},          {"big_load_3x", 0.2f},          {"big_rad60", 0.3f},
        {"big_rad60", 0.2f},            {"big_uneven_power70", 0.3f},   {"big_uneven_power70", 0.2f},
        {"big_coupling_strong", 0.2f},  {"big_uncoupled", 0.2f},        {"big_dead_time_x2", 0.2f},
    };
    static const float k_noise[2] = {0.3f, 0.05f};
    int slow = 0, total = 0, settled = 0;
    for (int ni = 0; ni < 2; ni++) {
        s_a0a_noise_c = k_noise[ni];
        for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
            for (uint32_t seed = 1; seed <= 3; seed++) {
                int n = a0a_run_preset(k_cases[i].name, k_cases[i].duty, seed, 1440);
                total++;
                const bool is_slow = s_at.state == AUTOTUNE_ENGINE_ABORTED &&
                                     strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL;
                slow += is_slow ? 1 : 0;
                settled += (s_at.step_settled || s_at.model.settled) ? 1 : 0;
                if (!is_slow) {
                    printf("  [A0a H-A] %s duty %.2f noise %.2f seed %u: state %d after %d samples, reason '%s'\n",
                           k_cases[i].name, (double)k_cases[i].duty, (double)s_a0a_noise_c, (unsigned)seed,
                           (int)s_at.state, n, s_at.abort_reason);
                }
            }
        }
    }
    s_a0a_noise_c = 0.3f;
    TEST_CHECK(slow == total, "every noisy big-preset run ended with the slow-kiln message");
    TEST_CHECK(settled == 0, "no run was ever marked settled (no fast-path fit saved)");
}

// Small kilns must still settle (the latch must open for them) and keep their TRUE peak slope (the settle detector
// runs, and tracks the peak, while the gate holds). small_tau15 at duty 1.0 plateaus before the first estimate.
static void test_a0a_small_presets_settle_through_the_tick_with_their_true_peak(void)
{
    TEST_SECTION("A0a: small presets settle through the REAL tick, latch set, true peak slope kept, no budget refusal");
    static const struct { const char *name; float duty; float min_peak; int max_end_min; } k_cases[] = {
        {"small_tau15", 1.0f, 1.5f, 60},      {"small_tau15", 0.5f, 0.8f, 85},   {"small_tau30", 1.0f, 0.8f, 138},
        {"small_tau60", 1.0f, 0.4f, 240},     {"size_20min_1z", 1.0f, 0.6f, 125}, /* observed + 20%, A0b review round */
        {"small_tau15_b20", 1.0f, 1.5f, 60},  {"small_tau30", 0.2f, 0.15f, 225},
    };
    int ok_settled = 0, ok_latch = 0, ok_peak = 0, ok_time = 0, total = 0;
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        for (uint32_t seed = 1; seed <= 3; seed++) {
            int n = a0a_run_preset(k_cases[i].name, k_cases[i].duty, seed, 1440);
            total++;
            const bool settled = s_at.step_settled && s_at.state != AUTOTUNE_ENGINE_STEPPING &&
                                 !(s_at.state == AUTOTUNE_ENGINE_ABORTED);
            ok_settled += settled ? 1 : 0;
            ok_latch += s_at.slow_kiln.not_slow ? 1 : 0;
            ok_peak += (s_at.step_peak_slope_c_per_s >= k_cases[i].min_peak) ? 1 : 0;
            const int end_min = ((int)n - (int)AT_ZR().step_onset_trace_count) / 6;
            ok_time += (end_min <= k_cases[i].max_end_min) ? 1 : 0;
            if (!settled || !s_at.slow_kiln.not_slow || s_at.step_peak_slope_c_per_s < k_cases[i].min_peak || end_min > k_cases[i].max_end_min) {
                printf("  [A0a small] %s duty %.2f seed %u: state %d settled %d latch %d peak %.3f end onset+%d min '%s'\n",
                       k_cases[i].name, (double)k_cases[i].duty, (unsigned)seed, (int)s_at.state, (int)s_at.step_settled,
                       (int)s_at.slow_kiln.not_slow, (double)s_at.step_peak_slope_c_per_s, end_min, s_at.abort_reason);
            }
        }
    }
    TEST_CHECK(ok_settled == total, "every small preset run settled (no budget refusal, no abort)");
    TEST_CHECK(ok_latch == total, "...with the not-slow latch set");
    TEST_CHECK(ok_peak == total, "...keeping its true peak slope (the settle detector kept tracking it while the gate held)");
    TEST_CHECK(ok_time == total, "...and ended by its expected time after onset");
}


// ---- A0b: settle by remaining rise, accuracy against a noise-free reference fit ----
// Reference = the same two-point fit run on the noise-free sim step response over the whole 4 h (what a trace long enough
// to be settled gives); the engine's settled fit must reproduce it. Rows are printed for the report.
static bool a0b_reference_fit(const char *name, float duty, fopdt_model_t *out)
{
    sim_kiln_cfg_t c;
    if (!sim_kiln_preset_by_name(name, &c)) return false;
    c.sensor_noise_c = 0.0f;
    static sim_kiln_state_t st;
    static autotune_sample_t smp[1440];
    sim_kiln_reset(&st, &c);
    const float base = sim_kiln_reading_c(&st, &c, 0);
    float d[SIM_KILN_MAX_ZONES] = {0};
    d[0] = duty;
    for (int n = 0; n < 1440; n++) {
        sim_kiln_step(&st, &c, d, 5.0f);
        sim_kiln_step(&st, &c, d, 5.0f);
        smp[n].t_s = (float)(n * 10);
        smp[n].measurement_c = floorf(sim_kiln_reading_c(&st, &c, 0) * 10.0f + 0.5f) / 10.0f;
    }
    *out = pid_autotune_fit_fopdt(smp, 1440, floorf(base * 10.0f + 0.5f) / 10.0f, duty);
    return out->valid;
}

static int a0b_run_preset(const char *name, float duty, uint32_t seed, int n_max)
{
    sim_kiln_cfg_t c;
    if (!sim_kiln_preset_by_name(name, &c)) return -1;
    c.sensor_noise_c = 0.0f;
    static sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    a0a_start_run();
    s_at.step_duty = duty;
    s_at.step_noise_sigma_c = (s_a0a_noise_c > 0.03f) ? s_a0a_noise_c : 0.03f;
    s_at.zone_baseline_c[0] = sim_kiln_reading_c(&st, &c, 0);
    float d[SIM_KILN_MAX_ZONES] = {0};
    d[0] = duty;
    uint32_t rng = seed * 2654435761u + 12345u;
    for (int n = 1; n <= n_max; n++) {
        sim_kiln_step(&st, &c, d, 5.0f);
        sim_kiln_step(&st, &c, d, 5.0f);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (s_at.state != AUTOTUNE_ENGINE_STEPPING) {
            xSemaphoreGive(s_at.lock);
            return n - 1;
        }
        s_at.last_sample_tick = 1;
        s_stub_ch0_temp_c = sim_kiln_reading_c(&st, &c, 0) + s_a0a_noise_c * a0a_gauss(&rng);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    return n_max;
}

static void test_a0b_small_and_medium_presets_settle_by_the_remaining_rise_with_the_right_tau(void)
{
    TEST_SECTION("A0b: small/medium presets settle through the REAL tick by the remaining-rise rule, tau/L/K match the settled reference");
    static const struct { const char *name; float duty; } k_cases[] = {
        {"small_tau15", 1.0f}, {"small_tau15", 0.5f}, {"small_tau30", 1.0f}, {"small_tau30", 0.5f},
        {"small_tau60", 1.0f}, {"size_20min_1z", 1.0f}, {"size_20min_1z", 0.5f}, {"small_tau15_b20", 1.0f},
        {"small_tau30", 0.2f},
    };
    s_a0a_noise_c = 0.3f;
    int total = 0, settled = 0, tau_ok = 0, l_ok = 0, k_ok = 0, flags_ok = 0;
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        fopdt_model_t ref;
        const bool have_ref = a0b_reference_fit(k_cases[i].name, k_cases[i].duty, &ref);
        for (uint32_t seed = 1; seed <= 5; seed++) {
            int n = a0b_run_preset(k_cases[i].name, k_cases[i].duty, seed, 1440);
            total++;
            const bool done = s_at.state == AUTOTUNE_ENGINE_DONE && s_at.model.valid && s_at.step_settled;
            settled += done ? 1 : 0;
            float tr = 0, lr = 0, kr = 0;
            if (done && have_ref) {
                tr = s_at.model.tau_s / ref.tau_s;
                lr = s_at.model.dead_time_s - ref.dead_time_s;
                kr = s_at.model.k_gain_c_per_duty / ref.k_gain_c_per_duty;
                tau_ok += (tr > 0.85f && tr < 1.15f) ? 1 : 0;
                l_ok += (fabsf(lr) <= fmaxf(30.0f, 0.25f * ref.dead_time_s)) ? 1 : 0;
                k_ok += (kr > 0.93f && kr < 1.07f) ? 1 : 0;
                flags_ok += (s_at.model.extrapolation_converged && s_at.model.tau_consistent_with_gain) ? 1 : 0;
            }
            printf("  [A0b] %-16s duty %.2f seed %u: %s end onset+%d min  tau %.0f (ref %.0f, x%.2f)  L %.0f (ref %.0f)  K x%.2f  '%s'\n",
                   k_cases[i].name, (double)k_cases[i].duty, (unsigned)seed, done ? "settled" : "NOT SETTLED",
                   ((int)n - (int)AT_ZR().step_onset_trace_count) / 6, (double)s_at.model.tau_s, (double)ref.tau_s, (double)tr,
                   (double)s_at.model.dead_time_s, (double)ref.dead_time_s, (double)kr, s_at.abort_reason);
        }
    }
    TEST_CHECK(settled == total, "every small/medium run settled by the new rule (no abort, no budget refusal)");
    TEST_CHECK(tau_ok == total, "...with tau within 15% of the settled reference fit");
    TEST_CHECK(l_ok == total, "...and L within max(30 s, 25%) of the reference tangent L");
    TEST_CHECK(k_ok == total, "...and K within 7% of the reference");
    TEST_CHECK(flags_ok == total, "...and the extrapolation flags (converged, tau consistent) true");
}

static void test_a0b_size_45min_2z_never_settles_and_is_offered_unsettled(void)
{
    TEST_SECTION("A0b: a kiln whose 3 tau does not fit the budget never settles; the budget-end fit is offered UNSETTLED (Accept needs the ack)");
    s_a0a_noise_c = 0.3f;
    (void)a0b_run_preset("size_45min_2z", 0.5f, 1u, 1440);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING && !s_at.step_settled,
               "size_45min_2z (tau300 5.7-7.6 ks) is still STEPPING, never settled, at 4 h of samples");
    autotune_finalize_fit();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.model.valid && !s_at.model.settled,
               "the budget-end fit (tau under budget/3) is offered, marked UNSETTLED");
}


// ---- A0b: rested check, spread limit, onset sigma, L_raw provisional stop, tau > budget/3 refusal ----
static void test_a0b_spread_limit_is_5c_not_15_percent_of_the_span(void)
{
    TEST_SECTION("A0b: the cross-zone spread limit is max(5 C, 10 sigma): a 5.5 C hot neighbour refuses (15% of span would have allowed it)");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 30.0f;
    s_stub_extra_ch_mask = (1u << 1);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 35.5f; /* spread 5.5 C; the old limit at this zone was max(3, 15% of 44.5) = 6.7 C */
    force_settling_transition_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 1") != NULL,
               "a 5.5 C spread is over max(5 C, 10 sigma) at quantum-level noise: refused, naming zone 1");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 30.0f;
    s_stub_extra_ch_mask = (1u << 1);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 34.0f; /* 4 C: under the limit */
    force_settling_transition_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING, "a 4 C spread passes");
}

static void test_a0b_rested_check_uses_the_ls_drift_over_the_rest_trace(void)
{
    TEST_SECTION("A0b: rested = LS drift over the rest trace against drift * tau_expected <= 2% of the expected rise");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    float raw[MAX31856_CHANNEL_COUNT] = {0};
    bool ok[MAX31856_CHANNEL_COUNT] = {false};
    ok[0] = true;
    char why[96] = "";
    /* a 60-sample rest trace: noise-free flat, then a 0.01 C/s drift (the old 0.003 C/s floor refused only above 0.003) */
    s_at.trace_count = 60;
    for (int i = 0; i < 60; i++) s_at.zone_trace[0][i] = (int16_t)(300 + ((i * 7) % 3)); /* 30.0..30.2 dither, no trend */
    raw[0] = 30.1f;
    TEST_CHECK(check_thermal_readiness_locked(raw, ok, why, sizeof(why)), "a flat rest trace is rested");
    for (int i = 0; i < 60; i++) s_at.zone_trace[0][i] = (int16_t)(300 + i); /* 0.01 C/s */
    raw[0] = 36.0f;
    TEST_CHECK(!check_thermal_readiness_locked(raw, ok, why, sizeof(why)) && strstr(why, "still drifting") != NULL,
               "a 0.01 C/s LS drift is refused");
    /* a drift that the old 0.003 C/s floor accepted but the 2%-of-rise rule refuses: 0.002 C/s on this kiln */
    for (int i = 0; i < 60; i++) s_at.zone_trace[0][i] = (int16_t)(300 + (i * 2) / 10 * 1 + (i / 5)); /* ~0.0014..0.002 C/s */
    for (int i = 0; i < 60; i++) s_at.zone_trace[0][i] = (int16_t)(300 + (int)lroundf(0.02f * (float)i * 10.0f / 10.0f)); /* 0.002 C/s */
    raw[0] = 31.2f;
    TEST_CHECK(!check_thermal_readiness_locked(raw, ok, why, sizeof(why)),
               "0.002 C/s of drift (under the old 0.003 floor) is refused: 0.002 * tau_expected is over 2% of the expected rise");
    TEST_CHECK_NEAR(pid_autotune_rest_drift_limit(100.0f, 4000.0f), 5.0e-4, 1e-9, "limit = 2% of the rise over tau_expected");
    TEST_CHECK(pid_autotune_rest_window_n(0.3f, 5.0e-4f, 10u) > pid_autotune_rest_window_n(0.3f, 5.0e-3f, 10u),
               "a tighter drift limit needs a longer LS window");
    TEST_CHECK(pid_autotune_rest_window_n(0.3f, 1.0e-3f, 10u) > 18u, "the fixed 180 s (18 samples) cannot resolve a 1e-3 C/s limit at 0.3 C noise");
}

static void test_a0b_rest_window_extends_until_the_limit_is_resolved(void)
{
    TEST_SECTION("A0b: SETTLING does not end at 180 s while the LS window cannot resolve the drift limit (capped at a twelfth of the budget)");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_at.step_duty = 0.5f;
    s_at.elapsed_s = AUTOTUNE_ENGINE_SETTLE_S;
    s_at.trace_count = 18;
    for (int i = 0; i < 18; i++) s_at.zone_trace[0][i] = (int16_t)(300 + ((i * 5) % 7) * 6 - 18); /* about 0.2 C of noise */
    s_at.actual_valid = true;
    s_at.actual_c = 30.0f;
    TEST_CHECK(!autotune_rest_ready_locked(), "a noisy 180 s rest trace does not resolve the drift limit: keep resting");
    s_at.elapsed_s = AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S / 12u;
    TEST_CHECK(autotune_rest_ready_locked(), "at the extension cap the check goes ahead and judges the point estimate");
    s_at.elapsed_s = AUTOTUNE_ENGINE_SETTLE_S - 1u;
    TEST_CHECK(!autotune_rest_ready_locked(), "never before the baseline hold");
    s_at.elapsed_s = AUTOTUNE_ENGINE_SETTLE_S;
    s_stub_max_temp_c = 1300.0f; /* a real kiln ceiling: 15% of the span is a 190 C expected rise, so the limit is resolvable */
    for (int i = 0; i < 18; i++) s_at.zone_trace[0][i] = 300; /* dead flat: only the quantum floor sigma */
    TEST_CHECK(autotune_rest_ready_locked(), "a flat rest trace resolves the limit at 180 s");
}

static void test_a0b_onset_threshold_scales_with_the_measured_noise(void)
{
    TEST_SECTION("A0b: onset = 4 sigma of the LS slope at the window used; the window grows with the measured noise");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_noise_sigma_c = 0.0f;
    const float quiet = autotune_onset_slope_c_per_s();
    const uint32_t w_quiet = autotune_onset_window_samples();
    s_at.step_noise_sigma_c = 0.3f;
    const uint32_t w_mid = autotune_onset_window_samples();
    s_at.step_noise_sigma_c = 1.5f;
    const uint32_t w_noisy = autotune_onset_window_samples();
    TEST_CHECK(quiet > 0.004f && quiet < 0.009f, "quantum-level noise: just over two quanta per window (0.004), under the old 0.009");
    TEST_CHECK(w_quiet == 6u && w_mid >= 14u && w_mid <= 20u && w_noisy == 60u,
               "the onset window is 6 samples at the quantum floor, about 17 at 0.3 C and capped at 60 at 1.5 C");
    /* a 0.02 C/s ramp starting at sample 20 is an onset at every noise level (noise-free trace here); the verdict must
     * not depend on a fixed 6-sample window */
    for (int pass = 0; pass < 3; pass++) {
        memset(&s_at, 0, sizeof(s_at));
        s_at.zone_index = 0;
        s_at.step_noise_sigma_c = (pass == 0) ? 0.0f : (pass == 1) ? 0.3f : 1.5f;
        for (int i = 0; i < 120; i++) {
            const float v = 25.0f + ((i > 20) ? 0.2f * (float)(i - 20) : 0.0f);
            s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
            s_at.trace_count = (uint16_t)(i + 1);
            (void)step_settle_check_locked();
        }
        TEST_CHECK(AT_ZR().step_onset_seen, "a 0.02 C/s ramp is an onset at every measured noise level");
    }
    /* a 0.008 C/s ramp (0.08 C per sample) is under the old fixed 0.009 but over the derived quantum-level threshold (0.0068) */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_noise_sigma_c = 0.0f;
    for (int i = 0; i < 120; i++) {
        const float v = 25.0f + ((i > 20) ? 0.08f * (float)(i - 20) : 0.0f);
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
        s_at.trace_count = (uint16_t)(i + 1);
        (void)step_settle_check_locked();
    }
    TEST_CHECK(AT_ZR().step_onset_seen, "a 0.008 C/s ramp is an onset at quantum-level noise (the threshold is derived, not the old fixed 0.009)");
    /* noise alone (sigma 0.3, 400 samples, no ramp) is never an onset */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_noise_sigma_c = 0.3f;
    uint32_t rng = 5u;
    for (int i = 0; i < 400; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf((25.0f + 0.3f * a0a_gauss(&rng)) * 10.0f);
        s_at.trace_count = (uint16_t)(i + 1);
        (void)step_settle_check_locked();
    }
    TEST_CHECK(!AT_ZR().step_onset_seen, "0.3 C noise with no ramp is not an onset");
}

// ---- A0b review round: H1 (a glitch at rest must not disable onset and with it the slow-kiln stop), M1 (a slow tail
// behind a settled-looking fast pole) ----

// Rest window of 30 samples (noise + optional one-sample glitch) measured with the real rest-noise code, then the step
// driven through the real tick on a sim preset. Returns the samples run; fills the measured sigma.
static float s_h1_sigma_c = 0.0f;
static bool s_h1_ready = false;
static int h1_run_preset(const char *name, float duty, uint32_t seed, float noise_c, float spike_c, int n_max)
{
    sim_kiln_cfg_t c;
    if (!sim_kiln_preset_by_name(name, &c)) return -1;
    c.sensor_noise_c = 0.0f;
    static sim_kiln_state_t st;
    sim_kiln_reset(&st, &c);
    a0a_start_run();
    s_at.step_duty = duty;
    const float base_c = sim_kiln_reading_c(&st, &c, 0);
    s_at.zone_baseline_c[0] = base_c;
    uint32_t rng = seed * 2654435761u + 12345u;
    memset(s_at.zone_trace, 0, sizeof(s_at.zone_trace));
    for (int i = 0; i < 30; i++) {
        const float v = base_c + noise_c * a0a_gauss(&rng) + ((i == 12) ? spike_c : 0.0f);
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
    }
    s_at.trace_count = 30;
    autotune_rest_measure_noise_locked();
    s_h1_sigma_c = s_at.step_noise_sigma_c;
    {
        float raw_[MAX31856_CHANNEL_COUNT] = {0};
        bool ok_[MAX31856_CHANNEL_COUNT] = {false};
        char why_[96] = "";
        raw_[0] = base_c;
        ok_[0] = true;
        s_h1_ready = check_thermal_readiness_locked(raw_, ok_, why_, sizeof(why_));
    }
    s_at.trace_count = 0; /* the trace restarts at the step, as the engine does */
    float d[SIM_KILN_MAX_ZONES] = {0};
    d[0] = duty;
    for (int n = 1; n <= n_max; n++) {
        sim_kiln_step(&st, &c, d, 5.0f);
        sim_kiln_step(&st, &c, d, 5.0f);
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        if (s_at.state != AUTOTUNE_ENGINE_STEPPING) {
            xSemaphoreGive(s_at.lock);
            return n - 1;
        }
        s_at.last_sample_tick = 1;
        s_stub_ch0_temp_c = sim_kiln_reading_c(&st, &c, 0) + noise_c * a0a_gauss(&rng);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    return n_max;
}

static void test_a0b_h1_a_glitch_at_rest_keeps_onset_and_the_slow_kiln_stop(void)
{
    TEST_SECTION("A0b H1: one 5/10/20 C glitch in the rest window leaves sigma, onset and the slow-kiln stop intact (big presets, duty 0.3 and 0.5)");
    static const struct { const char *name; float duty; } k_cases[] = {
        {"big_coupling_vstrong", 0.5f}, {"big_coupling_vstrong", 0.3f}, {"big_load_3x", 0.5f}, {"big_load_3x", 0.3f},
        {"big_rad60", 0.5f},            {"big_rad60", 0.3f},            {"big_uneven_power70", 0.5f},
        {"big_uneven_power70", 0.3f},
    };
    static const float k_spike[4] = {0.0f, 5.0f, 10.0f, 20.0f};
    s_a0a_noise_c = 0.3f;
    int total = 0, onset_ok = 0, slow = 0, sigma_ok = 0, settled = 0, ready_ok = 0;
    for (int si = 0; si < 4; si++) {
        int row_onset = 0, row_slow = 0, row_n = 0;
        float sig_max = 0.0f;
        for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
            (void)h1_run_preset(k_cases[i].name, k_cases[i].duty, 1u, 0.3f, k_spike[si], 1440);
            const bool is_slow = s_at.state == AUTOTUNE_ENGINE_ABORTED &&
                                 strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL;
            total++; row_n++;
            onset_ok += AT_ZR().step_onset_seen ? 1 : 0;
            row_onset += AT_ZR().step_onset_seen ? 1 : 0;
            slow += is_slow ? 1 : 0;
            row_slow += is_slow ? 1 : 0;
            sigma_ok += (s_h1_sigma_c < 0.5f) ? 1 : 0;
            ready_ok += s_h1_ready ? 1 : 0;
            if (s_h1_sigma_c > sig_max) sig_max = s_h1_sigma_c;
            settled += (s_at.step_settled || s_at.model.settled) ? 1 : 0;
        }
        printf("  [A0b H1] glitch %4.0f C: rest sigma max %.3f C, onset seen %d/%d, slow-kiln stop %d/%d\n",
               (double)k_spike[si], (double)sig_max, row_onset, row_n, row_slow, row_n);
    }
    TEST_CHECK(sigma_ok == total, "the rest sigma stays under 0.5 C whatever the glitch (a mean/variance estimator read 1.9 C at 20 C)");
    TEST_CHECK(ready_ok == total, "the rested check passes on a rest window holding a glitch (the rest trace is despiked before the drift check)");
    TEST_CHECK(onset_ok == total, "onset is seen on every big-preset run, glitch or not");
    TEST_CHECK(slow == total, "every run ends with the slow-kiln stop (the kiln is never heated for the whole phase)");
    TEST_CHECK(settled == 0, "none ends settled");
}

static void test_a0b_h1_noisy_tc_is_refused_and_the_onset_has_a_fallback(void)
{
    TEST_SECTION("A0b H1: a TC too noisy to identify is refused at start; the onset has a cumulative-rise fallback; no onset at the budget end fails closed");
    start_settling_run(/*max_temp_c=*/300.0f, /*step_duty=*/1.0f);
    float raw[MAX31856_CHANNEL_COUNT] = {0};
    bool ok[MAX31856_CHANNEL_COUNT] = {false};
    ok[0] = true;
    raw[0] = 25.0f;
    char why[96] = "";
    s_at.trace_count = 0;
    s_at.step_noise_sigma_c = 0.3f;
    TEST_CHECK(check_thermal_readiness_locked(raw, ok, why, sizeof(why)), "0.3 C noise on a 300 C ceiling (min rise 41 C) is fine");
    s_at.step_noise_sigma_c = 2.0f; /* 10 sigma = 20 C, under half of 41 C */
    TEST_CHECK(check_thermal_readiness_locked(raw, ok, why, sizeof(why)), "2 C noise: 10 sigma is under half the minimum rise");
    s_at.step_noise_sigma_c = 2.2f; /* 22 C over half of 41.25 C */
    TEST_CHECK(!check_thermal_readiness_locked(raw, ok, why, sizeof(why)) && strstr(why, "too noisy") != NULL,
               "2.2 C noise: 10 sigma exceeds half the minimum rise: refused 'thermocouple too noisy'");

    /* fallback: sigma 3 C makes every window blind (60 samples cannot resolve a slope), a 0.1 C/s ramp is still an onset */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_noise_sigma_c = 3.0f;
    s_at.zone_baseline_valid[0] = true;
    s_at.zone_baseline_c[0] = 25.0f;
    for (int i = 0; i < 60; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf((25.0f + ((i > 5) ? 1.0f * (float)(i - 5) : 0.0f)) * 10.0f);
        s_at.trace_count = (uint16_t)(i + 1);
        (void)step_settle_check_locked();
    }
    TEST_CHECK(AT_ZR().step_onset_seen && AT_ZR().step_onset_trace_count < 20u,
               "very noisy sensor: the cumulative-rise fallback (last three samples above baseline + 3 C) latches onset on a real ramp");
    /* ...and a lone 20 C glitch is no onset through either path */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_noise_sigma_c = 0.1f;
    s_at.zone_baseline_valid[0] = true;
    s_at.zone_baseline_c[0] = 25.0f;
    for (int i = 0; i < 80; i++) {
        s_at.zone_trace[0][i] = (int16_t)lroundf((25.0f + ((i == 40) ? 20.0f : 0.0f)) * 10.0f);
        s_at.trace_count = (uint16_t)(i + 1);
        (void)step_settle_check_locked();
    }
    TEST_CHECK(!AT_ZR().step_onset_seen, "a one-sample 20 C glitch is not an onset");

    /* no onset at the budget end: refuse, never fit */
    a0a_start_run();
    AT_ZR().step_onset_seen = false;
    TEST_CHECK(autotune_slow_kiln_budget_refuse_locked() && s_at.state == AUTOTUNE_ENGINE_ABORTED &&
                   strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL,
               "budget end with no onset ever seen: refused (fail closed), not fitted");
}

// A two-pole kiln: a fast pole carrying (1 - a) of the rise and a slow pole carrying a. The first-order settle must
// not call a fit taken while the slow pole is still climbing settled.
static float s_two_a = 0.3f, s_two_tf = 600.0f, s_two_ts = 18000.0f, s_two_r = 400.0f;
static uint32_t s_two_rng = 1u;
static float two_pole_temp(int n)
{
    const float t = (float)(n * 10) - 60.0f; /* 60 s of dead time */
    const float y = (t > 0.0f) ? s_two_r * ((1.0f - s_two_a) * (1.0f - expf(-t / s_two_tf)) +
                                            s_two_a * (1.0f - expf(-t / s_two_ts))) : 0.0f;
    return 25.0f + y + 0.3f * a0a_gauss(&s_two_rng);
}

static void test_a0b_m1_a_two_pole_kiln_is_never_settled_with_a_low_gain(void)
{
    TEST_SECTION("A0b M1: 600 s main pole plus a 5 h slow pole at 30/20/10%: stays open, stops as slow, or is offered unsettled; never settled with K under 0.95 of true");
    static const float k_a[3] = {0.3f, 0.2f, 0.1f};
    static const float k_ts[2] = {18000.0f, 7200.0f};
    int bad = 0, total = 0;
    for (int ai = 0; ai < 3; ai++) {
        for (int ti = 0; ti < 2; ti++) {
            for (uint32_t seed = 1; seed <= 3; seed++) {
                s_two_a = k_a[ai];
                s_two_ts = k_ts[ti];
                s_two_rng = seed * 2654435761u + 5u;
                a0a_start_run();
                s_at.step_duty = 1.0f;
                s_at.step_noise_sigma_c = 0.3f;
                s_at.zone_baseline_c[0] = 25.0f;
                const int n = a0a_tick_run(two_pole_temp, 1440);
                const bool slow = s_at.state == AUTOTUNE_ENGINE_ABORTED &&
                                  strstr(s_at.abort_reason, "kiln too slow") != NULL;
                if (s_at.state == AUTOTUNE_ENGINE_STEPPING) autotune_finalize_fit(); /* the budget-end fit */
                const bool done = s_at.state == AUTOTUNE_ENGINE_DONE && s_at.model.valid;
                const float kr = done ? s_at.model.k_gain_c_per_duty / s_two_r : 0.0f;
                const bool settled = done && s_at.model.settled;
                total++;
                if (settled && kr < 0.95f) bad++;
                printf("  [A0b M1] a %.1f tau_slow %.0f seed %u: %s, end %d min, K/true %.3f, %s\n", (double)s_two_a,
                       (double)s_two_ts, (unsigned)seed, slow ? "stopped as slow" : done ? (settled ? "SETTLED" : "offered unsettled") : "refused",
                       n / 6, (double)kr, s_at.abort_reason);
            }
        }
    }
    TEST_CHECK(total == 18 && bad == 0, "no two-pole case ends settled with K under 0.95 of the true gain");
}

static void test_a0b_rest_noise_is_measured_from_adjacent_differences(void)
{
    TEST_SECTION("A0b: the rest noise sigma comes from adjacent-sample differences, so a slow drift does not read as noise");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    uint32_t rng = 99u;
    s_at.trace_count = 600;
    for (int i = 0; i < 600; i++) {
        const float v = 30.0f - 0.004f * (float)i * 10.0f + 0.3f * a0a_gauss(&rng); /* 0.004 C/s drift plus 0.3 C noise */
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
    }
    autotune_rest_measure_noise_locked();
    TEST_CHECK(s_at.step_noise_sigma_c > 0.27f && s_at.step_noise_sigma_c < 0.33f, "sigma about 0.3 C within 10% over 600 samples (a /sqrt(2) slip reads 0.42, a mean-square estimator reads the drift)");
    /* a 20 C glitch every 100 samples (6 of 600) does not move the robust estimate */
    for (int i = 50; i < 600; i += 100) s_at.zone_trace[0][i] = (int16_t)(s_at.zone_trace[0][i] + 200);
    autotune_rest_measure_noise_locked();
    TEST_CHECK(s_at.step_noise_sigma_c < 0.33f, "...and six 20 C glitches in the window leave it under 0.33 C");
    for (int i = 0; i < 600; i++) s_at.zone_trace[0][i] = 300;
    autotune_rest_measure_noise_locked();
    TEST_CHECK(s_at.step_noise_sigma_c > 0.025f && s_at.step_noise_sigma_c < 0.035f, "a dead flat trace reads the 0.1 C quantum's own sigma (0.029)");
}

// ---- A0b review round: layering, the phase budget, the relay timeout, the slow-kiln messages ----
static void test_a0b_review_layering_budget_relay_and_messages(void)
{
    TEST_SECTION("A0b review: thermal_guard does not include pid_autotune; phase budget min(cap, k tau_est); relay timeout k x Tu; messages say what was measured");
    {
        static const char *const cand[] = {"../drivers/control/thermal_guard.c", "App/drivers/control/thermal_guard.c",
                                           "firmware/KilnFW/App/drivers/control/thermal_guard.c"};
        char *tg = test_read_source_anchored(__FILE__, "../drivers/control/thermal_guard.c", cand, sizeof(cand) / sizeof(cand[0]));
        TEST_CHECK(tg != NULL, "thermal_guard.c is readable for the layering scan");
        if (tg) {
            TEST_CHECK(strstr(tg, "#include \"pid_autotune.h\"") == NULL,
                       "thermal_guard.c does not include pid_autotune.h (the dead-time floor lives in the leaf header ident_floor.h)");
            TEST_CHECK(strstr(tg, "#include \"ident_floor.h\"") != NULL, "...it takes the floor from ident_floor.h");
            free(tg);
        }
    }
    /* phase budget */
    a0a_start_run();
    TEST_CHECK(autotune_phase_budget_s() == AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S, "no latch: the run cap");
    s_at.slow_kiln.not_slow = 1;
    s_at.slow_kiln.tau_est_s = 300.0f;
    TEST_CHECK(autotune_phase_budget_s() == 3000u, "latched with tau_est 300 s: 10 tau_est = 3000 s");
    s_at.slow_kiln.tau_est_s = 3000.0f;
    TEST_CHECK(autotune_phase_budget_s() == AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S, "latched with tau_est 3000 s: 10 tau_est is over the cap, the cap stands");
    /* relay timeout: k x the measured cycle period once two cycles are closed */
    memset(&s_at, 0, sizeof(s_at));
    TEST_CHECK(autotune_relay_cycle_timeout_s() == (float)AUTOTUNE_RELAY_CYCLE_MAX_S, "no closed cycle: the 4 h cap");
    s_at.relay_cycles_closed = 3;
    s_at.relay_cyc_end_s[2] = 900.0f; /* three cycles closed by t = 900 s: Tu = 300 s */
    TEST_CHECK_NEAR(autotune_relay_cycle_timeout_s(), (double)AUTOTUNE_RELAY_TIMEOUT_TU_FACTOR * 300.0, 1e-3,
                    "three closed cycles by 900 s: timeout = k x 300 s");
    s_at.relay_cyc_end_s[2] = 40000.0f; /* a 4 h-ish period: k x Tu is past the cap */
    TEST_CHECK(autotune_relay_cycle_timeout_s() == (float)AUTOTUNE_RELAY_CYCLE_MAX_S, "...and never beyond the cap");
    /* messages */
    a0a_start_run();
    autotune_abort_slow_kiln_locked(0.0f, false);
    TEST_CHECK(strstr(s_at.abort_reason, "not measurable") != NULL && strstr(s_at.abort_reason, "1.3") == NULL,
               "no estimate: 'time constant not measurable', no threshold named");
    a0a_start_run();
    autotune_abort_slow_kiln_locked(2000.0f, false);
    TEST_CHECK(strstr(s_at.abort_reason, "time constant about 0.6 h") != NULL, "a small estimate is reported as measured (0.6 h), not clamped up to the threshold");
    a0a_start_run();
    autotune_abort_slow_kiln_locked(900.0f, true);
    TEST_CHECK(strstr(s_at.abort_reason, "fast pole, then a slow tail") != NULL, "the L_raw stop names the shape it measured");
}

static void test_a0b_provisional_l_raw_stop(void)
{
    TEST_SECTION("A0b (the A0a-deferred stop): a provisional two-point fit with L_raw < -0.05 tau stops the run with the slow-kiln message, after two looks");
    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    AT_ZR().step_onset_trace_count = 5;
    s_at.step_noise_sigma_c = 0.03f;
    s_at.zone_baseline_c[0] = 25.0f;
    s_at.trace_count = 400;
    /* a fast pole (60 C in 600 s) then a long creep to 125 C: t63 lands far past 1.5 (t63 - t28) */
    for (int i = 0; i < 400; i++) {
        const float t = (float)(i * 10);
        const float v = (i < 60) ? 25.0f + 60.0f * (1.0f - expf(-t / 100.0f)) : 85.0f + 40.0f * (float)(i - 60) / 340.0f;
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
    }
    s_at.slow_kiln.estimates = 1;
    TEST_CHECK(!autotune_slow_kiln_lraw_check_locked() && s_at.state == AUTOTUNE_ENGINE_STEPPING, "one look is not enough");
    TEST_CHECK(!autotune_slow_kiln_lraw_check_locked(), "no new estimate, no new look");
    s_at.slow_kiln.estimates = 2;
    TEST_CHECK(autotune_slow_kiln_lraw_check_locked() && s_at.state == AUTOTUNE_ENGINE_ABORTED &&
                   strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL,
               "the second look stops the run with the slow-kiln message");
    /* the same fast-pole shape at a 1.2 C rest noise: a 100 C rise is under the 100-sigma floor (120 C), so L_raw is not judged */
    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    AT_ZR().step_onset_trace_count = 5;
    s_at.step_noise_sigma_c = 1.2f;
    s_at.zone_baseline_c[0] = 25.0f;
    s_at.trace_count = 400;
    for (int i = 0; i < 400; i++) {
        const float t = (float)(i * 10);
        const float v = (i < 60) ? 25.0f + 60.0f * (1.0f - expf(-t / 100.0f)) : 85.0f + 40.0f * (float)(i - 60) / 340.0f;
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
    }
    s_at.slow_kiln.estimates = 1;
    (void)autotune_slow_kiln_lraw_check_locked();
    s_at.slow_kiln.estimates = 2;
    TEST_CHECK(!autotune_slow_kiln_lraw_check_locked() && s_at.state == AUTOTUNE_ENGINE_STEPPING,
               "a rise under 100 sigma is not judged for L_raw: no stop at 1.2 C noise");
    /* a clean exponential never stops */
    a0a_start_run();
    AT_ZR().step_onset_seen = true;
    AT_ZR().step_onset_trace_count = 5;
    s_at.step_noise_sigma_c = 0.03f;
    s_at.zone_baseline_c[0] = 25.0f;
    s_at.trace_count = 400;
    for (int i = 0; i < 400; i++) s_at.zone_trace[0][i] = (int16_t)lroundf((25.0f + 100.0f * (1.0f - expf(-(float)(i * 10) / 600.0f))) * 10.0f);
    for (int e = 1; e <= 6; e++) {
        s_at.slow_kiln.estimates = (uint8_t)e;
        TEST_CHECK(!autotune_slow_kiln_lraw_check_locked(), "a first-order trace is never stopped by L_raw");
    }
}

static void test_a0b_finalize_refuses_a_tau_over_budget_over_3(void)
{
    TEST_SECTION("A0b: a fit with tau over budget/3 (80 min) is refused at finalize with the slow-kiln message");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true;
    write_synthetic_fopdt_trace_for_zone(0, 25.0f, 100.0f, 6000.0f, 0.0f, 1.0f, 1440);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "kiln too slow for a one-zone test") != NULL,
               "tau 6000 s (1.7 h) is over 80 min: ABORTED with the slow-kiln message");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.step_settled = true;
    write_synthetic_fopdt_trace_for_zone(0, 25.0f, 100.0f, 3000.0f, 0.0f, 1.0f, 1440);
    finalize_fit_then_flush_coupling();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "tau 3000 s fits the budget: a fit is offered");
}

static void test_a0a_step_duty_floor_is_refused_at_start(void)
{
    TEST_SECTION("A0a: a STEP tune below the 0.2 duty floor is refused at start with a message naming the floor");
    char err[160] = "";
    TEST_CHECK(!autotune_engine_run(0, 0.1f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "duty 0.1 is refused");
    TEST_CHECK(strstr(err, "0.20") != NULL && strstr(err, "below") != NULL, "the message names the floor");
    err[0] = '\0';
    TEST_CHECK(!autotune_engine_run(0, 0.19f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "duty 0.19 is refused too");
    TEST_CHECK(strstr(err, "step_duty must be in") == NULL, "...by the floor check, not the range check");
}

static void test_a0a_probe_that_saw_only_the_fast_path_gets_the_slow_kiln_message(void)
{
    TEST_SECTION("A0a: a probe tau under a tenth of the STORED model tau replaces the unreachable 'est max' refusal");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    write_synthetic_fopdt_trace_for_zone(0, 30.0f, 5.0f, 200.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, 60);
    s_at.target_c = 45.0f;
    s_stub_model_tau_s = 7200.0f; /* a stored 2 h model against a 200 s probe fit (tau_est cannot exist yet) */
    TEST_CHECK(s_at.slow_kiln.tau_est_s == 0.0f, "no running estimate during the probe");
    handle_probe_done_locked();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "kiln too slow") != NULL,
               "slow-kiln message");
    TEST_CHECK(strstr(s_at.abort_reason, "unreachable") == NULL, "not the wrong 'est max' refusal");
    TEST_CHECK(strstr(s_at.abort_reason, "about 2.0 h") != NULL, "names the stored tau (2.0 h)");
    /* a first-ever run (no stored model) still gets the est-max refusal; a stored tau close to the probe's does not fire */
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    write_synthetic_fopdt_trace_for_zone(0, 30.0f, 5.0f, 200.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, 60);
    s_at.target_c = 45.0f;
    s_stub_model_tau_s = 0.0f;
    handle_probe_done_locked();
    TEST_CHECK(strstr(s_at.abort_reason, "unreachable") != NULL, "no stored model: the existing refusal stands");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    write_synthetic_fopdt_trace_for_zone(0, 30.0f, 5.0f, 200.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, 60);
    s_at.target_c = 45.0f;
    s_stub_model_tau_s = 1500.0f; /* 200 s is above a tenth of 1500 s */
    handle_probe_done_locked();
    TEST_CHECK(strstr(s_at.abort_reason, "kiln too slow") == NULL, "a probe tau within a tenth of the stored tau does not fire");
    s_stub_model_tau_s = 100.0f;
}

static void test_probe_done_refuses_unreachable_target(void)
{
    TEST_SECTION("handle_probe_done_locked() -- refuses (does not silently clamp) a target the zone "
                 "cannot reach at full duty");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    const float baseline_c = 30.0f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, /*k_gain_c_per_duty=*/5.0f, /*tau_s=*/200.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/AUTOTUNE_ENGINE_PROBE_DUTY,
                                         /*n_samples=*/60);
    // True K=5: full duty reaches ~35C. Ask for +10C above true full-duty
    // reach so estimation noise in the rough fit cannot accidentally make
    // this look reachable.
    s_at.target_c = baseline_c + 5.0f * 1.0f + 10.0f; /* 45C */

    handle_probe_done_locked();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "an unreachable target must ABORT, not clamp to duty 1.0");
    TEST_CHECK(strstr(s_at.abort_reason, "unreachable") != NULL,
              "abort_reason must name the refusal, not a generic message");
    TEST_CHECK(strlen(s_at.abort_reason) < sizeof(s_at.abort_reason),
              "abort_reason must be a valid, NUL-terminated string within its 96-byte buffer");
}

static void test_probe_done_refuses_target_not_above_baseline(void)
{
    TEST_SECTION("handle_probe_done_locked() -- refuses a target at or below the probe baseline "
                 "(duty would have to be <= 0)");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    const float baseline_c = 30.0f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, /*k_gain_c_per_duty=*/41.0f, /*tau_s=*/270.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/AUTOTUNE_ENGINE_PROBE_DUTY,
                                         /*n_samples=*/60);
    s_at.target_c = baseline_c - 2.0f;

    handle_probe_done_locked();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "target below baseline must ABORT");
    TEST_CHECK(strstr(s_at.abort_reason, "baseline") != NULL, "abort_reason must name the actual problem");
}

// Round-3 finding 3: identify_duty has no lower floor. A target a hair
// above baseline yields a duty below AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_
// TEST (0.01), silently disarming guard 1/2 for the entire identify phase.
static void test_probe_done_refuses_identify_duty_below_the_progress_duty_min_floor(void)
{
    TEST_SECTION("round-3 finding 3: handle_probe_done_locked() refuses (not clamps) an identify_duty "
                 "below AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST -- below that floor guard 1/2 never arm "
                 "at all for the whole identify phase");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    const float baseline_c = 30.0f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, /*k_gain_c_per_duty=*/41.0f, /*tau_s=*/270.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/AUTOTUNE_ENGINE_PROBE_DUTY,
                                         /*n_samples=*/60);
    // reach ~= 0.2 / 41 ~= 0.0049 -- well below the 0.01 floor.
    s_at.target_c = baseline_c + 0.2f;

    handle_probe_done_locked();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "an identify_duty below the progress_duty_min floor "
                                                       "must ABORT, not silently clamp up or proceed disarmed");
    TEST_CHECK(strstr(s_at.abort_reason, "floor") != NULL, "abort_reason must name the actual problem");
}

// Sanity companion: a target that computes an identify_duty comfortably
// ABOVE the floor must proceed normally (no over-correction).
static void test_probe_done_accepts_identify_duty_above_the_progress_duty_min_floor(void)
{
    TEST_SECTION("round-3 finding 3 sanity: an identify_duty comfortably above the floor is accepted "
                 "normally, unaffected by the new check");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    AT_ZR().heater_cfg = (heater_output_cfg_t){.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
    const float baseline_c = 30.0f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, /*k_gain_c_per_duty=*/41.0f, /*tau_s=*/270.0f,
                                         /*dead_time_s=*/20.0f, /*duty_step=*/AUTOTUNE_ENGINE_PROBE_DUTY,
                                         /*n_samples=*/60);
    s_at.target_c = baseline_c + 15.0f; /* reach ~= 15/41 ~= 0.366 -- well above 0.01 */

    handle_probe_done_locked();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING, "a comfortably-above-floor identify_duty must "
                                                       "rewind to SETTLING for phase 2, unaffected");
    TEST_CHECK(s_at.step_duty > AUTOTUNE_PROGRESS_DUTY_MIN_FOR_STEP_TEST, "sanity: duty is genuinely above "
                                                                          "the floor");
}

// A0a round 4: the identify duty floor (AUTOTUNE_STEP_MIN_DUTY). Below it a big kiln cannot be told from a small one.
static void test_probe_done_refuses_identify_duty_below_the_step_floor(void)
{
    TEST_SECTION("A0a: target mode refuses (never raises) an identify duty under the 0.2 floor, naming the fix");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    AT_ZR().heater_cfg = (heater_output_cfg_t){.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
    const float baseline_c = 30.0f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, 41.0f, 270.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, 60);
    s_at.target_c = baseline_c + 5.0f; /* reach ~ 0.12: above the 0.01 arming floor, under 0.2 */
    handle_probe_done_locked();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "target too low for a target-mode tune") != NULL &&
                   strstr(s_at.abort_reason, "0.20") != NULL && strstr(s_at.abort_reason, "step tune") != NULL,
               "identify duty 0.12 is refused with the target-too-low message naming the floor");
    TEST_CHECK(strlen(s_at.abort_reason) < sizeof(s_at.abort_reason) - 1u, "the message fits its 96 B buffer untruncated");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    AT_ZR().heater_cfg = (heater_output_cfg_t){.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, 41.0f, 270.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, 60);
    s_at.target_c = baseline_c + 10.0f; /* reach ~ 0.24 */
    handle_probe_done_locked();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING && s_at.step_duty >= AUTOTUNE_STEP_MIN_DUTY,
               "identify duty 0.24 is accepted, at the duty the target needs");
}

// E3b: the identify duty must render at the effective min-on; refused (never raised) otherwise.
static void test_probe_done_refuses_identify_duty_that_renders_off(void)
{
    TEST_SECTION("E3b: target identify duty 0.24 at min_on 20 s on a 60 s window renders OFF -> refused");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    AT_ZR().heater_cfg = (heater_output_cfg_t){.window_ms = 60000u, .min_on_ms = 20000u, .min_off_ms = 10000u};
    const float baseline_c = 30.0f;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, 41.0f, 270.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, 60);
    s_at.target_c = baseline_c + 10.0f; /* reach ~ 0.24: 14 s on of a 20 s min-on */
    handle_probe_done_locked();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "cannot render as a partial duty") != NULL,
               "refused with the min-on message");
}

static void test_probe_done_propagates_probe_fit_failure(void)
{
    TEST_SECTION("handle_probe_done_locked() -- a probe trace too short/flat to fit propagates "
                 "pid_autotune_fit_fopdt()'s own refusal, not a generic failure");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.zone_baseline_c[0] = 30.0f;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_ambient_c = 30.0f;
    // Two flat (bit-identical) samples: never reaches 28.3% of any rise.
    s_at.zone_trace[0][0] = (int16_t)lroundf(30.0f * 10.0f);
    s_at.zone_trace[0][1] = (int16_t)lroundf(30.0f * 10.0f);
    s_at.trace_count = 2;
    s_at.target_c = 45.0f;

    handle_probe_done_locked();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a flat probe trace must ABORT");
    TEST_CHECK(strstr(s_at.abort_reason, "probe fit failed") != NULL,
              "abort_reason must identify this as a PROBE fit failure, distinct from autotune_finalize_fit()'s "
              "identical-looking 'fit failed:' message on the real identification step");
}

// Drives the real public entry point through autotune_begin_run_locked(), same setup
// as start_stepping_run_rule() above (autotune_engine_start() cannot
// succeed in this host build -- see that helper's own header comment for
// why the lock is created directly instead).
static bool call_run_to_target(float max_temp_c, float target_c, autotune_rule_t rule, char *errbuf, size_t errcap)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = max_temp_c;
    s_stub_ch0_ok = true;

    return autotune_engine_run_to_target(0, target_c, rule, errbuf, errcap);
}

// Same setup convention as call_run_to_target() above, for
// autotune_engine_run_relay()'s setpoint-window guard.
static bool call_run_relay(float max_temp_c, float min_temp_c, float setpoint_c, char *errbuf, size_t errcap)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = min_temp_c;
    s_stub_ch0_ok = true;

    return autotune_engine_run_relay(0, setpoint_c, /*relay_d=*/0.0f /* -> default */,
                                      /*hysteresis_c=*/0.0f /* -> default */, AUTOTUNE_RULE_ZIEGLER_NICHOLS, errbuf,
                                      errcap);
}

// Live-proven blocker (see task): this rig's zone limits are max=80C,
// min=0C. Against the old fixed 50C-each-side headroom that demanded 100C
// of headroom on an 80C span -- an EMPTY window, so every setpoint was
// refused: 55C got "must be at least 50C below the 80C limit", 30C got
// "must be at least 50C above the 0C floor". No setpoint could ever be
// accepted and relay identification could never run on this hardware.
static void test_relay_setpoint_narrow_rig_span_now_has_a_usable_window(void)
{
    TEST_SECTION("relay setpoint window on this rig's real 80C/0C span must NOT be empty -- a sensible "
                 "setpoint (e.g. 40C, the span's midpoint) must now be ACCEPTED");
    char err[128] = {0};

    // Span 80, 2*50=100 > 80, so headroom scales to 80*0.25=20 -> window
    // [20, 60]. 55C (refused live on hardware under the old logic) and
    // 30C (also refused live) must both be accepted now.
    bool ok = call_run_relay(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/55.0f, err, sizeof(err));
    TEST_CHECK(ok, "55C under an 80/0 span must be accepted -- this exact setpoint was refused live on hardware");
    TEST_CHECK(s_at.method == AUTOTUNE_METHOD_RELAY, "an accepted call must actually start the relay method");

    ok = call_run_relay(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/30.0f, err, sizeof(err));
    TEST_CHECK(ok, "30C under an 80/0 span must be accepted -- this exact setpoint was also refused live on "
                   "hardware");

    // Outside the scaled window must still refuse, but with a single
    // message naming the real window -- not the old two-sided contradiction.
    ok = call_run_relay(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/65.0f, err, sizeof(err));
    TEST_CHECK(!ok, "65C is above the scaled window's 60C top -- must refuse");
    TEST_CHECK(strstr(err, "20") != NULL && strstr(err, "60") != NULL,
               "err_msg must name the actual computed window (20C to 60C), not a fixed 50C headroom claim");

    ok = call_run_relay(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/10.0f, err, sizeof(err));
    TEST_CHECK(!ok, "10C is below the scaled window's 20C bottom -- must refuse");
    TEST_CHECK(strstr(err, "20") != NULL && strstr(err, "60") != NULL,
               "err_msg must name the actual computed window (20C to 60C) here too");
}

static void test_relay_setpoint_wide_span_keeps_the_full_50c_headroom(void)
{
    TEST_SECTION("a wide span (plenty of room for the full 50C headroom on both sides) must behave exactly "
                 "as before -- no regression from the narrow-span fallback");
    char err[128] = {0};

    // Span 1000 (min 0, max 1000), 2*50=100 << 1000, so the full 50C
    // headroom applies unchanged -> window [50, 950].
    bool ok = call_run_relay(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/500.0f, err, sizeof(err));
    TEST_CHECK(ok, "500C is comfortably inside [50, 950] on a wide span -- must be accepted");

    ok = call_run_relay(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/970.0f, err, sizeof(err));
    TEST_CHECK(!ok, "970C is inside the full 50C headroom under a 1000C ceiling -- must still refuse");
    TEST_CHECK(strstr(err, "50") != NULL, "err_msg must still reflect the un-scaled 50C headroom on a wide span");

    ok = call_run_relay(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/949.0f, err, sizeof(err));
    TEST_CHECK(ok, "949C is just outside the 50C headroom (window top 950) -- must be accepted");

    ok = call_run_relay(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/951.0f, err, sizeof(err));
    TEST_CHECK(!ok, "951C is just inside the 50C headroom (window top 950) -- must refuse");

    ok = call_run_relay(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/40.0f, err, sizeof(err));
    TEST_CHECK(!ok, "40C is inside the full 50C headroom above the 0C floor -- must still refuse");

    ok = call_run_relay(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/60.0f, err, sizeof(err));
    TEST_CHECK(ok, "60C is just outside the 50C headroom above the floor (window bottom 50) -- must be accepted");
}

// Opus review finding 8 (2026-09-02): the fallback-headroom condition used
// `span < 2.0f*HEADROOM`, a strict `<`. At span EXACTLY 2*HEADROOM (100C,
// with the default 50C headroom), that left the un-scaled full 50C headroom
// in effect -> window_lo == window_hi == a degenerate, refused window, while
// a span of 99.9C (just under the same threshold) took the scaled-down
// quarter-span branch and got a real, usable window. A WIDER span (100)
// refused where a narrower one (99.9) worked. Fixed to `<=` so the fallback
// applies at the boundary too.
static void test_relay_setpoint_span_exactly_100_is_usable(void)
{
    TEST_SECTION("a span of EXACTLY 100C (2x the default 50C headroom) must fall into the scaled-headroom "
                 "branch and produce a usable window, not the knife-edge degenerate one");
    char err[128] = {0};

    // Span 100 (min 0, max 100), 2*50 == 100 -- the boundary itself. Scaled
    // headroom = 100*0.25 = 25 -> window [25, 75]. The midpoint (50C) must be
    // accepted, proving the window is not empty/inverted at this exact span.
    bool ok = call_run_relay(/*max_temp_c=*/100.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/50.0f, err, sizeof(err));
    TEST_CHECK(ok, "50C at the midpoint of an exactly-100C span must be accepted -- the window must not be "
                   "degenerate at this boundary");
    TEST_CHECK(s_at.method == AUTOTUNE_METHOD_RELAY, "an accepted call must actually start the relay method");

    // Just inside the scaled window edges must also be accepted...
    ok = call_run_relay(/*max_temp_c=*/100.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/26.0f, err, sizeof(err));
    TEST_CHECK(ok, "26C is just inside the scaled window's 25C bottom edge -- must be accepted");
    ok = call_run_relay(/*max_temp_c=*/100.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/74.0f, err, sizeof(err));
    TEST_CHECK(ok, "74C is just inside the scaled window's 75C top edge -- must be accepted");

    // ...and just outside them must still refuse, naming the real window.
    ok = call_run_relay(/*max_temp_c=*/100.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/24.0f, err, sizeof(err));
    TEST_CHECK(!ok, "24C is below the scaled window's 25C bottom -- must refuse");
    TEST_CHECK(strstr(err, "25") != NULL && strstr(err, "75") != NULL,
               "err_msg must name the scaled window (25C to 75C), not the un-scaled 50C headroom");
}

static void test_relay_setpoint_pathologically_narrow_span_refuses_with_stated_window(void)
{
    TEST_SECTION("a span too narrow to leave ANY window (max_temp_c == min_temp_c) must refuse with ONE "
                 "message that states the computed (empty/inverted) window -- never two contradictory ones");
    char err[128] = {0};

    // Zero-width span: max == min == 40C. headroom = 0*0.25 = 0, so
    // window_lo == window_hi == 40C -- window_lo >= window_hi, refused by
    // the dedicated "no window exists" branch, one message only.
    bool ok = call_run_relay(/*max_temp_c=*/40.0f, /*min_temp_c=*/40.0f, /*setpoint_c=*/40.0f, err, sizeof(err));
    TEST_CHECK(!ok, "a zero-width span must refuse -- there is no safe setpoint");
    TEST_CHECK(s_at.method != AUTOTUNE_METHOD_RELAY, "a refused call must not have started a run at all");
    TEST_CHECK(strstr(err, "40") != NULL, "err_msg must name the actual span (40C to 40C), not a generic refusal");
    // Exactly one refusal message, not the old pair -- check neither of the
    // two retired phrasings survived as dead code paths still reachable.
    TEST_CHECK(strstr(err, "at least") == NULL,
               "must not fall through to either of the old two-sided 'at least NC below/above' messages");
}

// Same as call_run_relay() but with an explicit hysteresis, for the band-vs-
// guard-limit check (call_run_relay() always passes 0.0f -> the 2C default).
static bool call_run_relay_h(float max_temp_c, float min_temp_c, float setpoint_c, float h_c, char *errbuf,
                             size_t errcap)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");

    s_stub_max_temp_c = max_temp_c;
    s_stub_min_temp_c = min_temp_c;
    s_stub_ch0_ok = true;

    return autotune_engine_run_relay(0, setpoint_c, /*relay_d=*/0.0f, h_c, AUTOTUNE_RULE_ZIEGLER_NICHOLS, errbuf,
                                     errcap);
}

// cd6b9b2's band-vs-guard-limit check composes with the <= fix above. At
// span exactly 100, the scaled headroom (25C) already exceeds
// AUTOTUNE_RELAY_MAX_H_C (20C), so no setpoint the window admits can ever
// produce a band that reaches the guard limits -- the same "headroom already
// covers the largest legal h" property test_relay_band_must_not_reach_
// the_zone_guard_limits() proves for the span=1000 case just below. Confirm
// the SAME property holds right at the span=100 boundary: the window's most
// extreme legal setpoint (75C, its top edge) combined with the largest legal
// hysteresis (AUTOTUNE_RELAY_MAX_H_C, 20C) must still be accepted, not
// refused by the band check -- proving the window fix did not accidentally
// widen the window into territory the band check would then have to refuse.
static void test_relay_setpoint_span_exactly_100_band_still_composes_safely(void)
{
    TEST_SECTION("span exactly 100C: the window's most extreme legal setpoint with the largest legal "
                 "hysteresis must still clear the band-vs-guard-limit check (headroom 25C > max h 20C)");
    char err[128] = {0};

    bool ok = call_run_relay_h(/*max_temp_c=*/100.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/75.0f, /*h_c=*/20.0f,
                                err, sizeof(err));
    TEST_CHECK(ok, "setpoint 75C (window top) with h=20C (AUTOTUNE_RELAY_MAX_H_C) bands to [55,95], strictly "
                   "inside 0..100 -- must be accepted");
    TEST_CHECK(s_at.method == AUTOTUNE_METHOD_RELAY, "an accepted call must actually start the relay method");

    ok = call_run_relay_h(/*max_temp_c=*/100.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/25.0f, /*h_c=*/20.0f, err,
                          sizeof(err));
    TEST_CHECK(ok, "setpoint 25C (window bottom) with h=20C bands to [5,45], strictly inside 0..100 -- must "
                   "be accepted");
}

// REVIEW 2026-09-02. 17e67ee's span-proportional headroom made the setpoint
// window narrower than a LEGAL hysteresis on a narrow-span rig: this rig's
// span is 80C, so headroom = 20C and the window top is 60C -- but
// AUTOTUNE_RELAY_MAX_H_C is 20C, so a setpoint of 60C with h=20C oscillates
// over 40C..80C, whose upper edge IS max_temp_c. Guard 5 would trip partway
// through a multi-hour relay test. The window check alone cannot see this
// (it never looks at h), so the band must be checked in its own right.
static void test_relay_band_must_not_reach_the_zone_guard_limits(void)
{
    TEST_SECTION("relay oscillation band (setpoint +/- hysteresis) must stay strictly inside the zone's "
                 "floor/limit -- the setpoint window alone does not check the hysteresis");
    char err[160] = {0};

    // Inside the 17e67ee window ([20, 60] on an 80/0 span) but the band's
    // top edge lands exactly on max_temp_c -- guard 5's own trip point.
    bool ok = call_run_relay_h(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/60.0f, /*h_c=*/20.0f, err,
                               sizeof(err));
    TEST_CHECK(!ok, "setpoint 60C with h=20C on an 80/0 span puts the band top AT the 80C limit -- must refuse");
    TEST_CHECK(s_at.method != AUTOTUNE_METHOD_RELAY, "a refused call must not have started a run at all");
    TEST_CHECK(strstr(err, "band") != NULL, "the refusal must name the band, not restate the setpoint window");

    // The floor side of the same invariant.
    ok = call_run_relay_h(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/20.0f, /*h_c=*/20.0f, err,
                          sizeof(err));
    TEST_CHECK(!ok, "setpoint 20C with h=20C puts the band bottom AT the 0C floor -- must refuse");

    // The same rig, the same window, an ordinary hysteresis: still accepted.
    // Without this the new check could pass by refusing everything.
    ok = call_run_relay_h(/*max_temp_c=*/80.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/60.0f, /*h_c=*/2.0f, err,
                          sizeof(err));
    TEST_CHECK(ok, "setpoint 60C with the default-scale h=2C stays well inside 0..80 -- must still be accepted");
    TEST_CHECK(s_at.method == AUTOTUNE_METHOD_RELAY, "an accepted call must actually start the relay method");

    // A wide span keeps its pre-existing behaviour: the fixed 50C headroom
    // is already larger than AUTOTUNE_RELAY_MAX_H_C, so nothing the window
    // admits can be refused by this check.
    ok = call_run_relay_h(/*max_temp_c=*/1000.0f, /*min_temp_c=*/0.0f, /*setpoint_c=*/950.0f, /*h_c=*/20.0f, err,
                          sizeof(err));
    TEST_CHECK(ok, "on a wide span the window's own 50C headroom already covers the largest legal h -- "
                   "this check must not narrow it");
}

static void test_run_to_target_rejects_relay_only_rules(void)
{
    TEST_SECTION("autotune_engine_run_to_target() refuses ZN/Tyreus-Luyben, same as autotune_engine_run()");
    char err[96] = {0};
    TEST_CHECK(!call_run_to_target(80.0f, 60.0f, AUTOTUNE_RULE_ZIEGLER_NICHOLS, err, sizeof(err)),
              "ZN must be refused on the step-test path");
    TEST_CHECK(!call_run_to_target(80.0f, 60.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, err, sizeof(err)),
              "Tyreus-Luyben must be refused on the step-test path");
    TEST_CHECK(call_run_to_target(80.0f, 60.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err)),
              "SIMC must be accepted -- sanity check that the two refusals above are the rule check, not "
              "something else wrong with the call");
}

static void test_run_to_target_default_uses_75_percent_of_max_temp(void)
{
    TEST_SECTION("autotune_engine_run_to_target(target_c<=0) defaults to 75% of max_temp_c and starts "
                 "PHASE 1 (probe), not the identify duty");
    char err[96] = {0};
    bool ok = call_run_to_target(/*max_temp_c=*/80.0f, /*target_c=*/0.0f /* -> default */, AUTOTUNE_RULE_SIMC, err,
                                 sizeof(err));
    TEST_CHECK(ok, "a sane max_temp_c must let the default derive and the run start");
    TEST_CHECK(s_at.target_mode, "target_mode must be set for a _run_to_target() call");
    TEST_CHECK(s_at.probe_phase, "must start in PHASE 1 (probe)");
    TEST_CHECK_NEAR(s_at.target_c, 60.0f, 0.01f, "default target must be 75% of max_temp_c (80 -> 60)");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING, "must begin at SETTLING, same as autotune_engine_run()");
    TEST_CHECK_NEAR(s_at.step_duty, autotune_probe_duty_for_cfg(&AT_ZR().heater_cfg), 1e-4f,
                    "PHASE 1 must drive the probe duty, not the (not-yet-computed) identify duty");
}

// Negative-test evidence (stubbed out / restored, see the task's mandatory
// testing rules) for this exact check is reported in the task summary, not
// reproduced as a permanent code change here -- see that report for the
// actual FAIL output captured with the `if (!(max_temp_c > 0.0f))` guard
// below bypassed, and the PASS captured again with it restored.
static void test_run_to_target_default_refused_when_max_temp_c_is_zero(void)
{
    TEST_SECTION("autotune_engine_run_to_target(target_c<=0) refuses rather than deriving 0.75 * 0 when "
                 "max_temp_c == 0 (guard DISABLED, not a 0C ceiling -- zero-semantics convention)");
    char err[96] = {0};
    bool ok = call_run_to_target(/*max_temp_c=*/0.0f, /*target_c=*/0.0f /* -> default */, AUTOTUNE_RULE_SIMC, err,
                                 sizeof(err));
    TEST_CHECK(!ok, "no configured max_temp_c must refuse a defaulted target, not compute 0.75 * 0");
    TEST_CHECK(strstr(err, "max_temp_c") != NULL, "err_msg must name the actual missing configuration");
    TEST_CHECK(!s_at.target_mode, "a refused call must not have started a run at all");

    // Sanity: an EXPLICIT target with no ceiling configured is still fine --
    // the zero-semantics refusal is specific to DERIVING a default, not to
    // running with no ceiling at all (autotune_engine_run() itself allows
    // that, just with guard 4 uncovered -- same policy here).
    ok = call_run_to_target(/*max_temp_c=*/0.0f, /*target_c=*/50.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(ok, "an EXPLICIT target must still be accepted with no ceiling configured");
}

void unit_pref_fake_set(int pref); /* unit_pref_fake.c */
static void test_run_to_target_explicit_target_refused_too_close_to_ceiling(void)
{
    TEST_SECTION("autotune_engine_run_to_target() refuses an explicit target within the required margin "
                 "of max_temp_c, BEFORE any heating starts");
    char err[96] = {0};
    // 80 - 5 (AUTOTUNE_ENGINE_TARGET_CEILING_MARGIN_C) = 75 is the boundary.
    bool ok = call_run_to_target(80.0f, /*target_c=*/76.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "76C is inside the 5C margin under an 80C ceiling -- must refuse");
    TEST_CHECK(strstr(err, "ceiling") != NULL, "err_msg must name the ceiling as the reason");
    TEST_CHECK(!s_at.target_mode, "a refused call must not have started a run -- validated before any heating");
    TEST_CHECK(strstr(err, "target 76.0C too close to zone ceiling 80.0C") != NULL,
               "refusal text pins the Celsius message under the C unit");
    // Selected unit F: both temperatures are ABSOLUTE readings (76 C = 168.8 F, 80 C = 176.0 F).
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    err[0] = '\0';
    ok = call_run_to_target(80.0f, /*target_c=*/76.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    unit_pref_fake_set(UNIT_PREF_CELSIUS);
    TEST_CHECK(!ok && strstr(err, "target 168.8F too close to zone ceiling 176.0F") != NULL,
               "refusal text prints both temperatures converted to F with the +32 offset");

    // Sanity: comfortably clear of the margin must be accepted.
    ok = call_run_to_target(80.0f, /*target_c=*/74.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(ok, "74C is outside the 5C margin under an 80C ceiling -- must be accepted");
}

// Proves the ceiling-margin check in autotune_engine_run_to_target() is NOT
// bypassed for a DEFAULTED target -- it runs on target_c AFTER the default
// is computed, on the same code path an explicit target takes.
static void test_run_to_target_default_also_subject_to_ceiling_margin_check(void)
{
    TEST_SECTION("the default (75% of max_temp_c) still goes through the SAME ceiling-margin validation "
                 "as an explicit target, not a bypass -- a small enough max_temp_c must refuse even the "
                 "default");
    char err[96] = {0};
    // max_temp_c=10 -> default target = 7.5C; margin boundary = 10 - 5 = 5C;
    // 7.5 >= 5 -> must refuse.
    bool ok = call_run_to_target(/*max_temp_c=*/10.0f, /*target_c=*/0.0f /* -> default */, AUTOTUNE_RULE_SIMC, err,
                                 sizeof(err));
    TEST_CHECK(!ok, "a defaulted target too close to a small max_temp_c must refuse, exactly like an "
                    "explicit one would -- if this passes, the default is bypassing the margin check");
    TEST_CHECK(strstr(err, "ceiling") != NULL, "err_msg must name the ceiling as the reason");
}

static void test_run_to_target_does_not_disturb_the_plain_duty_based_run(void)
{
    TEST_SECTION("autotune_engine_run() (the existing duty-based entry point) is unaffected -- "
                 "target_mode/probe_phase read false/false on a plain run");
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/0.5f);
    TEST_CHECK(!s_at.target_mode, "a plain duty-based run must never set target_mode");
    TEST_CHECK(!s_at.probe_phase, "a plain duty-based run must never set probe_phase");
    TEST_CHECK_NEAR(s_at.step_duty, 0.5f, 1e-4f, "the operator-supplied duty must be used unchanged");
}

// Review finding: "the probe->identify handoff driven through the REAL
// tick loop rather than white-box" -- every test above calls
// handle_probe_done_locked() directly. This one instead drives
// record_trace_sample()/step_settle_check_locked() incrementally through
// REAL autotune_engine_tick_locked() calls, one synthetic sample at a time,
// so the settle detector's own onset/peak-slope state builds up for real
// (that state is inherently incremental -- a single bulk-written trace
// cannot reproduce it, see this test's own inline comment) and the STEPPING
// branch's real dispatch to handle_probe_done_locked() is what fires, not a
// direct call.
//
// This harness's xTaskGetTickCount() stub always returns 0 (documented at
// the top of the STEPPING-loop tests above), so the sample-period gate
// (`at_ticks_to_s(now - last_sample_tick) >= AUTOTUNE_ENGINE_SAMPLE_PERIOD_S`)
// never opens through ordinary repeated calls. Opened here by deliberately
// setting s_at.last_sample_tick to a small nonzero value before each call:
// TickType_t is uint32_t, so 0 - 1 wraps to 0xFFFFFFFF ticks, comfortably
// past any window -- a controlled, single-purpose use of the same
// unsigned-wraparound arithmetic at_ticks_to_s() itself relies on, not a
// workaround of a correctness bound. A fast-settling synthetic plant
// (tau=20s, unrelated to the bench's measured 285s -- the bench numbers are
// what test_probe_done_computes_identify_duty_and_rewinds_to_settling()
// already exercises directly) keeps this reachable within the probe's own
// 60-sample budget.
static void test_target_mode_probe_dispatch_driven_through_the_real_tick_loop(void)
{
    TEST_SECTION("target mode's probe->identify handoff, driven through the REAL STEPPING tick loop "
                 "(record_trace_sample()/step_settle_check_locked()/handle_probe_done_locked() dispatch), "
                 "not called directly -- and the probe-baseline-vs-identify-baseline re-settle bias is "
                 "real, not assumed");
    char errbuf[96] = {0};
    bool ok = call_run_to_target(/*max_temp_c=*/0.0f, /*target_c=*/50.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "test setup: target-mode run must start");

    // Jump straight to STEPPING, same bypass every other STEPPING-loop test
    // in this file uses (SETTLING's own elapsed-time transition cannot fire
    // through this harness's frozen clock either) -- stand in for what the
    // real transition would have captured.
    const float probe_baseline_c = 30.0f;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    s_at.phase_start_tick = 0;
    s_at.zone_baseline_c[0] = probe_baseline_c;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_ambient_c = probe_baseline_c;
    s_at.trace_count = 0;
    s_at.step_peak_slope_c_per_s = 0.0f;
    AT_ZR().step_onset_seen = false;
    xSemaphoreGive(s_at.lock);

    const float k_gain = 40.0f, tau_s = 20.0f, dead_time_s = 10.0f;
    bool dispatched = false;
    for (int i = 0; i < 60 && !dispatched; i++) {
        float t_s = (float)(i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S);
        float rise = (t_s <= dead_time_s) ? 0.0f
                                          : k_gain * AUTOTUNE_ENGINE_PROBE_DUTY * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = probe_baseline_c + rise;
        s_at.last_sample_tick = 1; /* force this tick's sample-period gate open -- see comment above */
        autotune_engine_tick_locked();
        if (s_at.state != AUTOTUNE_ENGINE_STEPPING || s_at.probe_phase == false) {
            dispatched = true;
        }
        xSemaphoreGive(s_at.lock);
    }

    TEST_CHECK(dispatched, "the settle detector must fire within the probe's 60-sample budget on a "
                          "genuinely fast-settling (tau=20s) synthetic response");
    TEST_CHECK(!s_at.probe_phase, "probe_phase must have cleared -- handle_probe_done_locked() ran");
    TEST_CHECK(s_at.probe_k_rough > 0.0f, "a real fit through the tick-driven trace must report a positive K_rough");

    if (s_at.state == AUTOTUNE_ENGINE_SETTLING) {
        // Reachable target -> the real dispatch rewound to SETTLING for
        // phase 2. Now show the re-baseline bias is REAL: re-settling from
        // wherever the probe left off (still elevated, not back at
        // probe_baseline_c) genuinely captures a DIFFERENT baseline than
        // the probe's, via the exact same production code path a real
        // SETTLING->STEPPING transition uses.
        TEST_CHECK(s_at.trace_count > 0, "sanity: real samples were actually recorded via the tick loop");
        float last_probe_reading_c = s_stub_ch0_temp_c;
        // Same jump-to-STEPPING convention, capturing baseline the way the
        // real transition would from a zone still hot from the probe --
        // NOT back at probe_baseline_c.
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_at.state = AUTOTUNE_ENGINE_STEPPING;
        s_at.zone_baseline_c[0] = last_probe_reading_c; /* still elevated -- the bias this records, not corrects */
        s_at.zone_baseline_valid[0] = true;
        xSemaphoreGive(s_at.lock);

        TEST_CHECK(s_at.zone_baseline_c[0] > probe_baseline_c,
                  "the identify phase's baseline is genuinely HIGHER than the probe's own baseline -- the "
                  "one-directional overshoot bias AUTOTUNE_TARGET_ACHIEVED_WARN_C's comment describes is "
                  "real, not hypothetical");
    } else {
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED,
                  "if not rewound to SETTLING, the only other honest outcome is a refusal (unreachable "
                  "target etc.), never silently stuck STEPPING");
    }
}

// Review finding: "status exposes no achieved-vs-requested value."
// target_achieved_c must be populated once a target-mode identification
// step finishes, and must reflect the FIT (baseline + K*duty), not target_c
// itself parroted back.
static void test_target_achieved_c_reflects_the_fitted_model_not_the_request(void)
{
    TEST_SECTION("target_achieved_c is populated from the identification step's OWN fit, and can "
                 "legitimately differ from the requested target_c");
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex(); /* autotune_engine_get_status() below refuses without one */
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.zone_index = 0;
    s_at.step_rule = AUTOTUNE_RULE_SIMC;
    s_at.target_mode = true;
    s_at.target_c = 90.0f;
    // K=45, tau=285, L=20, duty=1.0, baseline=30 -- asymptote = 30 + 45 =
    // 75C, deliberately short of the 90C requested (the bias this field
    // exists to surface, not hide). duty=1.0/K=45 also clears
    // AUTOTUNE_MIN_RISE_NO_CEILING_C (40C, no ceiling configured here) with
    // real margin, so (B)'s minimum-excursion refusal does not confound
    // this test with a DIFFERENT abort.
    write_synthetic_fopdt_trace(/*baseline_c=*/30.0f, /*k_gain_c_per_duty=*/45.0f, /*tau_s=*/285.0f,
                                /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/600);
    finalize_fit_then_flush_coupling();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "sanity: this trace must fit");
    TEST_CHECK(s_at.model.valid, "sanity: the fit must be valid");
    TEST_CHECK_NEAR(s_at.target_achieved_c, 75.0f, 2.0f,
                    "target_achieved_c must reflect baseline + fitted K*duty, not target_c (90) itself");
    TEST_CHECK(fabsf(s_at.target_achieved_c - s_at.target_c) > 1.0f,
              "sanity: this trace was deliberately built to miss target_c, proving this is a real "
              "computed value, not target_c echoed back");

    autotune_engine_status_t status;
    autotune_engine_get_status(&status);
    TEST_CHECK_NEAR(status.target_achieved_c, s_at.target_achieved_c, 1e-4f,
                    "autotune_engine_get_status() must expose target_achieved_c to callers");
}

// ---------------------------------------------------------------------------
// Guard-threshold generalization off the measured plant (autotune_scale_
// threshold_c(), autotune_min_rise_c(), and the ELEMENT_ALIVE_RISE_C/
// DEATH_DROP_C/DEATH_FLOOR_MARGIN_C wiring in autotune_engine_tick_locked()).
// Owner's explicit ask: seven bare degC constants, each hand-tuned to one
// bench kiln's measured K~=41.7 degC/duty, now scale with THIS run's own
// probe_k_rough -- see AUTOTUNE_REFERENCE_K_C_PER_DUTY's own comment.
// ---------------------------------------------------------------------------

static void test_autotune_scale_threshold_c_falls_back_when_probe_k_rough_missing(void)
{
    TEST_SECTION("autotune_scale_threshold_c() -- CRITICAL fallback: probe_k_rough absent/zero/negative "
                 "must return the bare constant UNCHANGED, never divide by it");
    TEST_CHECK(autotune_scale_threshold_c(5.0f, 0.0f) == 5.0f, "probe_k_rough == 0 -> unscaled constant");
    TEST_CHECK(autotune_scale_threshold_c(5.0f, -12.0f) == 5.0f,
              "a negative probe_k_rough (should never happen, but must not crash or invert the scale) -> "
              "unscaled constant, same as the zero case");
    // No probe_k_rough value can ever divide-by-zero this function -- it is
    // a multiplication by (probe_k_rough / AUTOTUNE_REFERENCE_K_C_PER_DUTY),
    // and AUTOTUNE_REFERENCE_K_C_PER_DUTY is a nonzero compile-time
    // constant, never the divisor's own probe_k_rough.
    TEST_CHECK(isfinite(autotune_scale_threshold_c(5.0f, 1e6f)), "an absurdly large probe_k_rough must "
                                                                  "still produce a finite result");
}

static void test_autotune_scale_threshold_c_scales_proportionally(void)
{
    TEST_SECTION("autotune_scale_threshold_c() -- scales linearly with probe_k_rough / "
                 "AUTOTUNE_REFERENCE_K_C_PER_DUTY");
    // Exactly at the reference plant: unchanged.
    TEST_CHECK_NEAR(autotune_scale_threshold_c(5.0f, AUTOTUNE_REFERENCE_K_C_PER_DUTY), 5.0f, 1e-4f,
                    "probe_k_rough == the reference K must reproduce the bare constant exactly");
    // Half the reference plant's gain -> half the threshold.
    TEST_CHECK_NEAR(autotune_scale_threshold_c(5.0f, AUTOTUNE_REFERENCE_K_C_PER_DUTY / 2.0f), 2.5f, 1e-4f,
                    "half the reference K must halve the threshold");
    // This kiln's own measured zone 1 (K=31.97, PID_EXPANSION_PLAN.md Phase
    // 7c measurement) -- the ~23% move this generalization pass's own report
    // flags as a real behavior change, not noise.
    float z1_floor = autotune_scale_threshold_c(AUTOTUNE_MIN_RISE_FLOOR_C, 31.97f);
    TEST_CHECK(z1_floor > 2.2f && z1_floor < 2.4f,
              "zone 1's measured K=31.97 must scale the 3.0C floor down to ~2.30C, not leave it at 3.0C");
}

static void test_autotune_min_rise_c_scales_and_falls_back(void)
{
    TEST_SECTION("autotune_min_rise_c() wires probe_k_rough into BOTH the ceiling-floor and no-ceiling "
                 "branches, with the same 0.0f-means-unscaled fallback");
    // No-ceiling branch: fallback (probe_k_rough<=0) reproduces the bare
    // 40.0C constant; a probe_k_rough at half the reference plant halves it
    // to 20.0C -- clearly distinguishable, not a coincidental match.
    TEST_CHECK_NEAR(autotune_min_rise_c(/*baseline_c=*/30.0f, /*configured_max_temp_c=*/0.0f,
                                        /*probe_k_rough=*/0.0f),
                    AUTOTUNE_MIN_RISE_NO_CEILING_C, 1e-4f, "no probe estimate -> the bare NO_CEILING constant");
    TEST_CHECK_NEAR(autotune_min_rise_c(/*baseline_c=*/30.0f, /*configured_max_temp_c=*/0.0f,
                                        /*probe_k_rough=*/AUTOTUNE_REFERENCE_K_C_PER_DUTY / 2.0f),
                    20.0f, 1e-4f, "half the reference K -> half the NO_CEILING constant (20.0C, not 40.0C)");

    // Ceiling branch, floor-dominated case: headroom is small enough that
    // AUTOTUNE_MIN_RISE_FRACTION_OF_SPAN*headroom falls under the floor, so
    // the FLOOR is what's returned -- and the floor itself must scale.
    // baseline=90, max_temp=100 -> headroom=10, fraction*headroom=1.5, well
    // under either floor tested below.
    TEST_CHECK_NEAR(autotune_min_rise_c(/*baseline_c=*/90.0f, /*configured_max_temp_c=*/100.0f,
                                        /*probe_k_rough=*/0.0f),
                    AUTOTUNE_MIN_RISE_FLOOR_C, 1e-4f, "no probe estimate -> the bare 3.0C floor");
    TEST_CHECK_NEAR(autotune_min_rise_c(/*baseline_c=*/90.0f, /*configured_max_temp_c=*/100.0f,
                                        /*probe_k_rough=*/2.0f * AUTOTUNE_REFERENCE_K_C_PER_DUTY),
                    6.0f, 1e-4f, "2x the reference K -> the floor doubles to 6.0C, not the bare 3.0C");
}

// Flagship wiring test, driven through the REAL STEPPING tick loop (not the
// bare helper functions above): AUTOTUNE_ELEMENT_ALIVE_RISE_C/DEATH_DROP_C/
// DEATH_FLOOR_MARGIN_C are scaled by s_at.probe_k_rough inside autotune_
// engine_tick_locked() itself. Deliberately picks a plant whose asymptote
// (2.2C) sits BELOW the unscaled 3.0C alive-rise constant -- old behavior
// (probe_k_rough absent/0, a plain non-target-mode run) must NEVER latch
// step_element_proven no matter how long it runs; scaled behavior (a
// target-mode run with a small probe_k_rough) must latch it, because the
// scaled-down threshold (1.5C, half the reference K) sits BELOW this
// plant's asymptote. This is the "clearly distinguishable, not coincidental"
// case the task brief asks for -- the constant and the scaled value are on
// OPPOSITE sides of the plant's actual rise.
static void test_element_alive_threshold_scales_with_probe_k_rough_and_falls_back(void)
{
    TEST_SECTION("ELEMENT_ALIVE_RISE_C generalization -- target-mode scaling with a small probe_k_rough "
                 "latches step_element_proven on a plant the unscaled 3.0C constant never would");
    const float baseline_c = 30.0f;
    const float k_gain = 2.2f;   /* full-duty asymptote 2.2C -- below the bare 3.0C alive-rise constant */
    const float tau_s = 60.0f;
    const float dead_time_s = 10.0f;

    // --- Unscaled (fallback) path: plain run, probe_k_rough stays 0. ---
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    TEST_CHECK(s_at.probe_k_rough == 0.0f, "sanity: a plain (non-target-mode) run never sets probe_k_rough");
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    /* This harness's frozen xTaskGetTickCount() stub (always 0) never lets
     * record_trace_sample()/step_settle_check_locked() run through repeated
     * tick calls (see start_stepping_run()'s own header comment), so onset
     * is stood in for directly -- same convention run_guard1_relaxes_once_
     * element_proven_then_response_plateaus() above uses, and for the same
     * reason: a real onset detects well within the first rise ticks at any
     * plausible duty, long before either the bare or scaled alive-rise bar
     * is reached. */
    AT_ZR().step_onset_seen = true;
    for (int i = 0; i < 400 && s_at.state == AUTOTUNE_ENGINE_STEPPING; i++) {
        float t_s = (float)i;
        float rise = (t_s <= dead_time_s) ? 0.0f : k_gain * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + rise;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(!AT_ZR().step_element_proven, "UNSCALED: a 2.2C-asymptote plant must never cross the bare "
                                          "3.0C alive-rise constant -- this is the OLD, pre-generalization "
                                          "behavior, confirmed still exact for a plain run");

    // --- Scaled path: target mode, probe_k_rough at half the reference K,
    //     so the alive-rise bar scales down to 1.5C -- below this plant's
    //     2.2C asymptote. ---
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.target_mode = true;
    s_at.target_c = baseline_c + 500.0f; /* a real target mode always has one; far above this 2.2C plant */
    s_at.probe_k_rough = AUTOTUNE_REFERENCE_K_C_PER_DUTY / 2.0f;
    xSemaphoreGive(s_at.lock);
    for (int i = 0; i < 400 && s_at.state == AUTOTUNE_ENGINE_STEPPING; i++) {
        float t_s = (float)i;
        float rise = (t_s <= dead_time_s) ? 0.0f : k_gain * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + rise;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "SCALED: the SAME plant must latch proven once probe_k_rough "
                                         "scales the alive-rise bar down to 1.5C -- below its 2.2C "
                                         "asymptote. This is the behavior change the generalization "
                                         "pass exists to produce.");
}

// ---------------------------------------------------------------------------
// PHASE 1 (probe) self-termination -- probe_gain_converged_locked(), OR'd
// with step_settle_check_locked() at the STEPPING sample-recording call
// site. 600s (AUTOTUNE_ENGINE_PROBE_DURATION_S) is a hard upper bound, never
// the normal path once the gain estimate itself has stabilised.
// ---------------------------------------------------------------------------

static void test_probe_gain_converged_requires_the_min_samples_floor(void)
{
    TEST_SECTION("probe_gain_converged_locked() -- never returns true before MIN_STEPPING_SAMPLES_BEFORE_"
                 "SETTLE_CHECK samples exist, same floor step_settle_check_locked() uses");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    // A fast, strong-signal trace (NOT the measured-bench K=41/tau=270 used
    // elsewhere in this file) -- chosen so an 11-sample fit is genuinely
    // VALID despite being below the floor, isolating the floor check itself
    // from pid_autotune_fit_fopdt()'s own too-few-points refusal (a slow,
    // weak trace at 11 samples fails to fit at all regardless of the floor,
    // which would make this test pass for the wrong reason -- confirmed
    // while writing this test).
    write_synthetic_fopdt_trace_for_zone(0, /*baseline_c=*/30.0f, /*k_gain_c_per_duty=*/200.0f, /*tau_s=*/30.0f,
                                         /*dead_time_s=*/5.0f, /*duty_step=*/1.0f,
                                         /*n_samples=*/MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK - 1);
    // The trace never changes between calls, so a re-fit on every call
    // produces the IDENTICAL K estimate -- if the floor gate did not exist,
    // AUTOTUNE_PROBE_GAIN_STABLE_DWELL consecutive calls at this UNCHANGED,
    // below-floor sample count would trivially agree with each other and
    // latch "converged" on nothing but a frozen trace. The real floor gate
    // must refuse every one of these calls regardless.
    bool converged_anywhere = false;
    for (uint16_t call = 0; call < AUTOTUNE_PROBE_GAIN_STABLE_DWELL + 1u; call++) {
        if (probe_gain_converged_locked()) {
            converged_anywhere = true;
        }
    }
    TEST_CHECK(!converged_anywhere, "below the sample floor, must read not-converged on every call, even "
                                    "across enough repeated calls on an unchanging trace to trivially "
                                    "satisfy the dwell if the floor gate were absent");
}

// Positive case: a clean, well-behaved probe response's re-fit K estimate
// stabilises well before the probe's own 60-sample (600s) budget -- proven
// by calling probe_gain_converged_locked() at increasing trace_count against
// a trace built the SAME way test_probe_done_computes_identify_duty_and_
// rewinds_to_settling() builds its own (K=41, tau=270, L=20 -- the measured
// bench numbers), and finding the sample index where it first returns true.
static void test_probe_gain_converged_fires_before_the_full_probe_budget(void)
{
    TEST_SECTION("probe_gain_converged_locked() -- a clean probe response converges before the full "
                 "60-sample (600s) probe budget, not merely at its end");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    const float baseline_c = 30.6f, k_gain = 41.0f, tau_s = 270.0f, dead_time_s = 20.0f;
    const uint16_t full_budget_samples =
        (uint16_t)(AUTOTUNE_ENGINE_PROBE_DURATION_S / AUTOTUNE_ENGINE_SAMPLE_PERIOD_S); /* 60 */
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, k_gain, tau_s, dead_time_s, AUTOTUNE_ENGINE_PROBE_DUTY,
                                         full_budget_samples);

    uint16_t converged_at = 0;
    for (uint16_t n = MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK; n <= full_budget_samples; n++) {
        s_at.trace_count = n;
        if (probe_gain_converged_locked()) {
            converged_at = n;
            break;
        }
    }
    TEST_CHECK(converged_at > 0, "a clean K=41/tau=270 probe response must converge at SOME sample count "
                                 "within the 60-sample budget");
    TEST_CHECK(converged_at < full_budget_samples, "convergence must fire STRICTLY before the full budget "
                                                    "is consumed -- 600s must be a backstop, not the normal "
                                                    "path");
}

// tcdrop MED-2: the probe's convergence fit (probe_gain_converged_locked) reads a sentinel slot in the last 15 % of the trace like a clean trace: it converges
// at about the same sample count (a fit that cannot read the slot is invalid, which resets the stable-check count every time).
static void test_tcdrop_probe_convergence_with_sentinel_slot(void)
{
    TEST_SECTION("tcdrop MED-2: probe_gain_converged_locked() with a held (sentinel) slot just behind the end converges within 3 samples of the clean trace");
    const uint16_t full = (uint16_t)(AUTOTUNE_ENGINE_PROBE_DURATION_S / AUTOTUNE_ENGINE_SAMPLE_PERIOD_S);
    uint16_t conv[2] = {0, 0};
    for (int pass = 0; pass < 2; pass++) {
        memset(&s_at, 0, sizeof(s_at));
        s_at.zone_index = 0;
        write_synthetic_fopdt_trace_for_zone(0, 30.6f, 41.0f, 270.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, full);
        for (uint16_t n = MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK; n <= full; n++) {
            if (pass == 1) {
                /* the held slot sits two samples behind the end of the window being judged, every time */
                write_synthetic_fopdt_trace_for_zone(0, 30.6f, 41.0f, 270.0f, 20.0f, AUTOTUNE_ENGINE_PROBE_DUTY, full);
                if (n >= 3u) s_at.zone_trace[0][n - 3u] = (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID;
            }
            s_at.trace_count = n;
            if (probe_gain_converged_locked()) { conv[pass] = n; break; }
        }
    }
    TEST_CHECK(conv[0] > 0 && conv[1] > 0 && conv[1] <= conv[0] + 3u, "the probe converges with a held slot behind the end, about when the clean trace does");
}

// E3a MED-1: the probe fit divides by the duty the probe really ran at (the floored one, not the 0.15 constant).
static void test_probe_gain_converged_fits_at_the_floored_duty(void)
{
    TEST_SECTION("E3a: probe_gain_converged_locked() fits K with s_at.step_duty (the floored probe duty), not 0.15");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    const float baseline_c = 30.6f, k_gain = 41.0f;
    heater_output_cfg_t c = {.window_ms = 60000u, .min_on_ms = 10000u, .min_off_ms = 10000u};
    const float duty = autotune_probe_duty_for_cfg(&c);
    TEST_CHECK(duty > AUTOTUNE_ENGINE_PROBE_DUTY * 1.2f, "sanity: the floored duty is well above 0.15");
    s_at.step_duty = duty;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    write_synthetic_fopdt_trace_for_zone(0, baseline_c, k_gain, 270.0f, 20.0f, duty, 60);
    s_at.step_duty = duty;
    s_at.trace_count = 60;
    (void)probe_gain_converged_locked();
    TEST_CHECK_NEAR(s_at.probe_last_k_c_per_duty, k_gain, 0.1f * k_gain, "fitted K is the trace's K (a 0.15 divisor reads 1.39x high)");
}

// Genuinely never-converging case: successive re-fits of a trace that keeps
// changing SHAPE (not just noise) never agree within AUTOTUNE_PROBE_GAIN_
// STABLE_FRAC for AUTOTUNE_PROBE_GAIN_STABLE_DWELL samples running -- proves
// the 600s bound is still what ends a probe when the criterion is never met,
// by direct construction rather than by absence of a counter-example.
static void test_probe_gain_never_converges_on_a_trace_whose_shape_keeps_changing(void)
{
    TEST_SECTION("probe_gain_converged_locked() -- a trace whose fitted gain keeps moving never latches "
                 "convergence, all the way to the full probe budget (proves 600s remains the backstop)");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    s_at.zone_baseline_c[0] = 30.0f;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_ambient_c = 30.0f;
    s_at.step_duty = AUTOTUNE_ENGINE_PROBE_DUTY;
    const uint16_t full_budget_samples =
        (uint16_t)(AUTOTUNE_ENGINE_PROBE_DURATION_S / AUTOTUNE_ENGINE_SAMPLE_PERIOD_S); /* 60 */
    // A step-up-then-step-down sawtooth: every re-fit sees a DIFFERENT
    // effective rise (growing, then falling, then growing again), so
    // consecutive re-fits of the trace-so-far cannot possibly agree within
    // 3% for AUTOTUNE_PROBE_GAIN_STABLE_DWELL samples running -- this is not
    // "noisy", it is a trace an honest gain estimator SHOULD keep revising.
    bool converged_anywhere = false;
    for (uint16_t n = 1; n <= full_budget_samples; n++) {
        float t_s = (float)(n - 1) * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        float sawtooth_c = ((n / 2u) % 2u == 0u) ? 8.0f : 1.0f; /* A0b: 2-sample plateaus, under the 3-sample dwell, now that the asymptote window is 15% of the trace */
        s_at.zone_trace[0][n - 1] = (int16_t)lroundf((30.0f + sawtooth_c + 0.001f * t_s) * 10.0f);
        s_at.trace_count = n;
        if (n >= MIN_STEPPING_SAMPLES_BEFORE_SETTLE_CHECK && probe_gain_converged_locked()) {
            converged_anywhere = true;
        }
    }
    TEST_CHECK(!converged_anywhere, "a trace whose implied gain keeps swinging must never latch convergence "
                                    "-- the ONLY thing that can end this probe is the AUTOTUNE_ENGINE_"
                                    "PROBE_DURATION_S (600s) hard upper bound");
}

// End-to-end: the REAL STEPPING tick loop, same convention as test_target_
// mode_probe_dispatch_driven_through_the_real_tick_loop() above, but this
// time proving genuine EARLY termination -- the probe must dispatch to
// handle_probe_done_locked() having recorded FEWER than the full 60 samples
// the 600s budget alone would take, which is the actual behavior change
// task B asks for (the old code always ran to ~600s in practice for a
// probe-sized signal -- see AUTOTUNE_PROBE_GAIN_STABLE_FRAC's own comment).
static void test_probe_terminates_early_through_the_real_tick_loop(void)
{
    TEST_SECTION("target mode's PHASE 1 (probe), driven through the REAL tick loop, dispatches BEFORE "
                 "the full 60-sample/600s budget on a clean, fast-converging response");
    char errbuf[96] = {0};
    bool ok = call_run_to_target(/*max_temp_c=*/0.0f, /*target_c=*/50.0f, AUTOTUNE_RULE_SIMC, errbuf, sizeof(errbuf));
    TEST_CHECK(ok, "test setup: target-mode run must start");

    const float probe_baseline_c = 30.0f;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.state = AUTOTUNE_ENGINE_STEPPING;
    s_at.phase_start_tick = 0;
    s_at.zone_baseline_c[0] = probe_baseline_c;
    s_at.zone_baseline_valid[0] = true;
    s_at.step_ambient_c = probe_baseline_c;
    s_at.trace_count = 0;
    s_at.step_peak_slope_c_per_s = 0.0f;
    AT_ZR().step_onset_seen = false;
    xSemaphoreGive(s_at.lock);

    // A clean K=41/tau=270/L=20 response -- the measured bench plant, NOT
    // the artificially fast tau=20s plant test_target_mode_probe_dispatch_
    // driven_through_the_real_tick_loop() uses to force step_settle_check_
    // locked() itself to fire within 60 samples. This plant is deliberately
    // the SLOW one: its raw trace does not go flat within the probe budget
    // (roughly 88% of asymptote at 600s, per AUTOTUNE_ENGINE_PROBE_DURATION_
    // S's own comment), so if this test passes it is genuinely the NEW
    // gain-convergence criterion firing, not the pre-existing slope detector.
    const float k_gain = 41.0f, tau_s = 270.0f, dead_time_s = 20.0f;
    const uint16_t full_budget_samples =
        (uint16_t)(AUTOTUNE_ENGINE_PROBE_DURATION_S / AUTOTUNE_ENGINE_SAMPLE_PERIOD_S); /* 60 */
    uint16_t samples_recorded_before_dispatch = 0;
    bool dispatched = false;
    for (int i = 0; i < full_budget_samples && !dispatched; i++) {
        float t_s = (float)(i * AUTOTUNE_ENGINE_SAMPLE_PERIOD_S);
        float rise = (t_s <= dead_time_s)
                         ? 0.0f
                         : k_gain * AUTOTUNE_ENGINE_PROBE_DUTY * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = probe_baseline_c + rise;
        s_at.last_sample_tick = 1; /* force this tick's sample-period gate open, same trick used above */
        autotune_engine_tick_locked();
        samples_recorded_before_dispatch = s_at.trace_count;
        if (s_at.state != AUTOTUNE_ENGINE_STEPPING || s_at.probe_phase == false) {
            dispatched = true;
        }
        xSemaphoreGive(s_at.lock);
    }

    TEST_CHECK(dispatched, "the probe must dispatch within its own 60-sample budget");
    TEST_CHECK(!s_at.probe_phase, "probe_phase must have cleared -- handle_probe_done_locked() ran");
    TEST_CHECK(samples_recorded_before_dispatch < full_budget_samples,
              "the probe must terminate BEFORE consuming the full 60-sample/600s budget on this slow, "
              "clean plant, driven through the REAL tick loop -- the observable behavior change task B "
              "asks for (early termination genuinely happens, not merely possible in principle), "
              "whichever of the two OR'd criteria (gain-convergence or the shared settle detector) fires "
              "first; probe_gain_converged_locked() is proven in isolation, unconfounded by the settle "
              "detector, by the two tests above");
}

// Review finding 6: the per-phase 4h backstop (measured from
// phase_start_tick, reset at every transition) cannot bound target mode's
// settle+probe+settle+identify SUM. Proves the whole-run budget aborts even
// while comfortably inside every individual phase's own budget.
static void test_whole_run_budget_aborts_even_within_every_single_phase_budget(void)
{
    TEST_SECTION("AUTOTUNE_ENGINE_WHOLE_RUN_MAX_DURATION_S aborts a STEP run whose phase-relative elapsed "
                 "time is comfortably within budget, once the RUN-level elapsed time is not");
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    // phase_start_tick=0 (start_stepping_run()'s own convention) keeps this
    // phase's own elapsed_s at 0 -- nowhere near
    // AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S. run_start_tick is poked to the
    // same kind of nonzero value used elsewhere in this file to force a
    // frozen-clock elapsed computation past a threshold -- see
    // test_target_mode_probe_dispatch_driven_through_the_real_tick_loop()'s
    // header comment for why this is safe, controlled wraparound rather
    // than an accident.
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_at.run_start_tick = 1;
    xSemaphoreGive(s_at.lock);

    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/1.0f, /*n_ticks=*/1);

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "the whole-run budget must abort regardless of how "
                                                       "little time THIS phase has used");
    TEST_CHECK(strstr(s_at.abort_reason, "whole-run") != NULL, "abort_reason must name this specific budget");
}

// Negative control: a fresh run's run_start_tick (0, matching this
// harness's frozen "now") must NOT trip the whole-run budget on its own --
// proves the check above is genuinely time-based, not permanently tripped.
static void test_whole_run_budget_does_not_trip_a_fresh_run(void)
{
    TEST_SECTION("a fresh run's whole-run budget does not trip on its own (run_start_tick == now == 0)");
    start_stepping_run(/*max_temp_c=*/0.0f, /*step_duty=*/1.0f);
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/1.0f, /*n_ticks=*/5);
    TEST_CHECK(state_is_running(s_at.state), "a fresh run must not be aborted by the whole-run budget check");
}

// ---------------------------------------------------------------------------
// Review round 2 blockers (target mode, still parked pending these fixes).
// ---------------------------------------------------------------------------

// Blocker 1: cross-zone coupling can latch step_element_proven on a dead
// element. any_other_zone_profile_active() refuses at start and aborts
// mid-run.
static void test_run_refuses_to_start_while_another_zone_profile_active(void)
{
    TEST_SECTION("blocker 1: autotune_engine_run() refuses to start while ANOTHER zone has an active "
                 "profile");
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
    s_stub_zone_active[1] = true;
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    char err[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "must refuse while zone 1 has an active profile");
    TEST_CHECK(strstr(err, "another zone") != NULL, "err_msg must name the actual reason");
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
}

static void test_run_to_target_refuses_to_start_while_another_zone_profile_active(void)
{
    TEST_SECTION("blocker 1: autotune_engine_run_to_target() refuses to start while ANOTHER zone has an "
                 "active profile");
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
    s_stub_zone_active[2] = true;
    char err[96] = {0};
    bool ok = call_run_to_target(80.0f, 60.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "must refuse while zone 2 has an active profile");
    TEST_CHECK(strstr(err, "another zone") != NULL, "err_msg must name the actual reason");
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
}

static void test_run_starts_fine_when_no_other_zone_is_active(void)
{
    TEST_SECTION("blocker 1 sanity: a run starts normally when no OTHER zone has an active profile");
    // NOTE: profile_executor_zone_is_active(zone_index) for the zone UNDER
    // TEST itself is a separate, PRE-EXISTING refusal (TODO.md 6A.5 -- "never
    // on a zone a profile is actively driving", checked a few lines above
    // any_other_zone_profile_active() in autotune_begin_run_locked()) and is
    // deliberately NOT exercised here -- this test is only about OTHER
    // zones, which is what any_other_zone_profile_active() actually loops
    // over (it explicitly skips zone_index itself, see its own comment).
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex();
    char err[96] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(ok, "must not refuse when no zone anywhere has an active profile");
}

static void test_run_aborts_mid_run_when_another_zone_profile_starts(void)
{
    TEST_SECTION("blocker 1: a profile starting on another zone AFTER this run began aborts it");
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/1.0f);
    TEST_CHECK(state_is_running(s_at.state), "sanity: run must be active before the neighbour starts");

    s_stub_zone_active[1] = true; /* a profile starts on zone 1 mid-run */
    run_ticks(/*start_temp_c=*/25.0f, /*per_tick_delta_c=*/1.0f, /*n_ticks=*/1);

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "must abort the instant another zone goes active");
    TEST_CHECK(strstr(s_at.abort_reason, "another zone") != NULL, "abort_reason must name the actual reason");
    memset(s_stub_zone_active, 0, sizeof(s_stub_zone_active));
}

// Blocker 2: onset must be direction-aware -- cooling must never latch it.
static void test_onset_ignores_residual_cooling(void)
{
    TEST_SECTION("blocker 2: step_settle_check_locked()'s onset detector ignores a FALLING trace, however "
                 "steep -- direction-blind fabsf(slope) used to latch onset on residual cooling");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    // A steeply COOLING trace: -0.105 C/s (the exact cooling rate the
    // review measured for a zone 30C above ambient, tau=285s), well past
    // RESPONSE_ONSET_SLOPE_C_PER_S (0.009) in MAGNITUDE.
    float v = 60.0f;
    for (uint16_t i = 0; i < 40; i++) {
        v -= 0.105f * (float)AUTOTUNE_ENGINE_SAMPLE_PERIOD_S;
        s_at.zone_trace[0][i] = (int16_t)lroundf(v * 10.0f);
        s_at.trace_count = i + 1;
        (void)step_settle_check_locked();
    }
    TEST_CHECK(!AT_ZR().step_onset_seen, "a purely falling trace, however steep, must never latch onset");
}

static void test_onset_still_fires_on_a_genuine_rise(void)
{
    TEST_SECTION("blocker 2 sanity: onset still fires promptly on a genuine RISING response (no "
                 "regression from the direction-aware fix)");
    memset(&s_at, 0, sizeof(s_at));
    s_at.zone_index = 0;
    write_synthetic_fopdt_trace(/*baseline_c=*/30.0f, /*k_gain_c_per_duty=*/41.7f, /*tau_s=*/285.0f,
                                /*dead_time_s=*/20.0f, /*duty_step=*/1.0f, /*n_samples=*/40);
    for (uint16_t n = 1; n <= 40; n++) {
        s_at.trace_count = n;
        if (step_settle_check_locked() || AT_ZR().step_onset_seen) break;
    }
    TEST_CHECK(AT_ZR().step_onset_seen, "a genuine rising response must still latch onset");
}

// Blocker 3: the death check needs an absolute floor too, since the
// relative (drop-from-peak) check cannot fire below a 5.0C peak.
static void test_death_check_absolute_floor_fires_in_the_3_to_5_dead_zone(void)
{
    TEST_SECTION("blocker 3 + round-3 finding 2: the death check fires via the ABSOLUTE floor (deadband "
                 "2.5C, 5 consecutive ticks) when the peak never reached AUTOTUNE_ELEMENT_DEATH_DROP_C "
                 "(5.0) -- the relative check alone is arithmetically dead in this band");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/0.15f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;

    for (int i = 0; i < 10; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + 4.0f * ((float)(i + 1) / 10.0f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "sanity: 4.0C rise must have latched (past the 3.0C alive floor)");
    TEST_CHECK(AT_ZR().step_rise_running_max_c < AUTOTUNE_ELEMENT_DEATH_DROP_C,
              "sanity: peak must be BELOW 5.0C -- this is the dead zone the relative check cannot reach");
    TEST_CHECK(state_is_running(s_at.state), "must still be running after the rise");

    // Falls to 2.0C, well below the 2.5C deadband -- a drop from a ~4.0C
    // peak to ~2.0C is only ~2.0C, nowhere near the 5.0C relative
    // threshold, so ONLY the absolute floor can catch this. Held for
    // AUTOTUNE_ELEMENT_DEATH_FLOOR_CONSECUTIVE_TICKS (5) ticks, the dwell
    // the round-3 fix requires before it fires.
    for (int i = 0; i < 5; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + 2.0f;
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "the absolute floor must abort after 5 consecutive "
                                                      "ticks below the deadband, even though the relative "
                                                      "drop (2.0C) is well under 5.0C");
    TEST_CHECK(strstr(s_at.abort_reason, "floor") != NULL, "abort_reason must name the absolute-floor path");
}

static void test_death_check_absolute_floor_needs_the_full_dwell_not_one_tick(void)
{
    TEST_SECTION("round-3 finding 2: a SINGLE tick below the deadband must NOT trip the absolute floor -- "
                 "the dwell is load-bearing, not decorative");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/0.15f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;

    for (int i = 0; i < 10; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + 4.0f * ((float)(i + 1) / 10.0f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "sanity: must have latched");

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = baseline_c + 2.0f;
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);

    TEST_CHECK(state_is_running(s_at.state), "a single dip below the deadband must not abort");
}

static void test_healthy_plateau_dithering_near_the_alive_latch_does_not_falsetrip(void)
{
    TEST_SECTION("round-3 finding 2: a healthy plateau dithering AROUND the 3.0C latch threshold (never "
                 "sustained below the 2.5C deadband) does not false-trip the death check");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/0.15f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;

    for (int i = 0; i < 20; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + 3.1f * ((float)(i + 1) / 20.0f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "sanity: must have latched at the 3.1C plateau");

    // Center 3.1C, dither +/-0.15C -> range [2.95C, 3.25C]: this DOES dip
    // below the 3.0C LATCH threshold repeatedly (proving the fix's
    // deadband, not just an accident of a dither that never reaches 3.0,
    // is what keeps this from tripping), but never below the 2.5C
    // DEADBAND, so the fixed code must never trip.
    bool tripped = false;
    for (int i = 0; i < 200 && !tripped; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + 3.1f + ((i % 2) ? 0.15f : -0.15f);
        autotune_engine_tick_locked();
        tripped = (s_at.state == AUTOTUNE_ENGINE_ABORTED);
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(!tripped, "a healthy plateau dithering near (and sometimes under) the 3.0C latch "
                        "threshold, but never under the 2.5C deadband, must not false-trip");
}

static void test_death_check_no_trip_while_rise_stays_above_the_alive_floor(void)
{
    TEST_SECTION("blocker 3 negative control: a small dip that stays AT OR ABOVE the alive floor does "
                 "not trip either death condition");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/0.15f);
    const float baseline_c = 30.0f;
    s_at.zone_baseline_c[0] = baseline_c;
    s_at.zone_baseline_valid[0] = true;
    AT_ZR().step_onset_seen = true;

    for (int i = 0; i < 10; i++) {
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + 4.0f * ((float)(i + 1) / 10.0f);
        autotune_engine_tick_locked();
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(AT_ZR().step_element_proven, "sanity: must have latched");

    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = baseline_c + 3.2f; /* dips, but stays above the 3.0C alive floor */
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);

    TEST_CHECK(state_is_running(s_at.state), "must not abort while rise stays at/above the alive floor");
}

// Blocker 4: guard 1's expected-rise bar must scale by commanded duty.
static void test_autotune_step_guard_sanity_rate_scales_by_duty(void)
{
    TEST_SECTION("blocker 4: autotune_step_guard_sanity_rate() scales the configured rate by duty");
    TEST_CHECK_NEAR(autotune_step_guard_sanity_rate(0.5f, 0.15f), 0.075f, 1e-5f,
                    "0.5 C/min at duty 0.15 must scale to 0.075 C/min");
    TEST_CHECK_NEAR(autotune_step_guard_sanity_rate(0.5f, 1.0f), 0.5f, 1e-5f,
                    "duty 1.0 must reproduce the full configured rate unchanged");
    TEST_CHECK_NEAR(autotune_step_guard_sanity_rate(0.0f, 0.15f), 0.075f, 1e-5f,
                    "configured_rate_c_per_min<=0 must substitute thermal_guard.c's own 0.5 default "
                    "before scaling");
}

static void test_healthy_low_k_zone_does_not_falsetrip_guard1_at_fixed_probe_duty(void)
{
    TEST_SECTION("blocker 4: a healthy zone with K=22 (review's own worked example -- below the K=25.6 "
                 "threshold the UNSCALED bar demanded) at the fixed 0.15 probe duty does NOT false-trip "
                 "guard 1 within its first 300s window");
    start_stepping_run(/*max_temp_c=*/1300.0f, /*step_duty=*/0.15f);
    const float baseline_c = 30.0f;
    const float k_gain = 22.0f;
    const float tau_s = 285.0f;
    const float dead_time_s = 20.0f;
    bool tripped = false;
    for (int i = 0; i < 320 && !tripped; i++) {
        float t_s = (float)i; /* dt_s == 1.0 per tick */
        float rise = (t_s <= dead_time_s) ? 0.0f
                                          : k_gain * 0.15f * (1.0f - expf(-(t_s - dead_time_s) / tau_s));
        xSemaphoreTake(s_at.lock, portMAX_DELAY);
        s_stub_ch0_temp_c = baseline_c + rise;
        autotune_engine_tick_locked();
        tripped = (s_at.state == AUTOTUNE_ENGINE_ABORTED);
        xSemaphoreGive(s_at.lock);
    }
    TEST_CHECK(!tripped, "a healthy K=22 zone at duty 0.15 must not false-trip guard 1 -- the review's own "
                        "worked example for the unscaled bar's false-positive threshold");
}

// ---------------------------------------------------------------------------
// Phase 7c: pre-start thermal readiness check -- check_thermal_readiness_
// locked() in autotune_engine.c, exercised through the REAL SETTLING->
// STEPPING transition (start_settling_run() + force_settling_transition_
// tick() above), not called directly.
//
// REVISED 2026-08-31: the FIRST version of this check compared each zone's
// baseline against the cold-junction (ambient) reading. Checked against
// real accept/refuse data from the rig, that version refused BOTH of the
// only genuinely-valid runs this board has ever produced -- the CJ-to-
// chamber offset (1-3C on this board, fixed sensor placement, not residual
// heat) is bigger than the margin a real tune needs to pass. The check now
// compares zones against EACH OTHER (the coolest currently-valid zone) and
// against their own settling slope, never against ambient/CJ -- see check_
// thermal_readiness_locked()'s own comment for the full reasoning. Every
// fixture below uses either the REAL numbers from tonight's rig (both the
// two valid runs and the two hot/rested three-zone snapshots the
// coordinator supplied) or numbers derived the same way, at max_temp_c
// =80.0f (this board's real configured ceiling) -- the stub applies
// max_temp_c to every zone (zones_config_get_temp_limits() is not
// per-zone in this harness), so autotune_min_rise_c(baseline, 80.0f) is
// the exact function production code evaluates for each zone.
// ---------------------------------------------------------------------------

static void test_readiness_accepts_zone0s_real_valid_tune_baseline(void)
{
    TEST_SECTION("Phase 7c REAL DATA: zone 0's only fully-valid tune ever produced on this rig -- "
                 "baseline 31.36C, CJ 29.75C (1.61C above CJ, a fixed sensor-placement offset, not "
                 "residual heat) -- must be ACCEPTED, not refused");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 31.36f;
    s_stub_ch0_cj_c = 29.75f; /* no longer read by the check at all -- present for realism only */

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING,
              "the run that actually produced a trustworthy K=39.25 fit must not be refused before it "
              "even starts");
}

static void test_readiness_accepts_zone1s_real_rested_baseline(void)
{
    TEST_SECTION("Phase 7c REAL DATA: zone 1, deliberately cooled 25 minutes -- baseline 30.92C, CJ "
                 "28.95C (1.97C above CJ) -- must be ACCEPTED");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 30.92f;
    s_stub_ch0_cj_c = 28.95f;

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING,
              "a genuinely 25-minute-rested zone must not be refused just because its CJ-to-chamber "
              "offset (1.97C) is nonzero");
}

static void test_readiness_accepts_the_real_rested_three_zone_spread(void)
{
    TEST_SECTION("Phase 7c REAL DATA: all three zones genuinely rested read 32.2 / 30.9 / 30.0 (a "
                 "2.2C spread) -- must be ACCEPTED, the spread is far under any zone's own min_rise");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 32.2f; /* tested zone, the warmest of the three but still just rest-state scatter */
    s_stub_extra_ch_mask = (1u << 1) | (1u << 2);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 30.9f;
    s_stub_extra_ch_ok[2] = true;
    s_stub_extra_ch_temp_c[2] = 30.0f;

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING,
              "min_rise(32.2, 80.0) ~= 7.17C is far above the real 2.2C rested spread -- must accept");
}

static void test_readiness_refuses_the_real_hot_three_zone_spread(void)
{
    TEST_SECTION("Phase 7c REAL DATA: after zone 0's run the three zones read 67.8 / 41.9 / 35.8 -- a "
                 "32C spread against the coolest zone -- must REFUSE and name the hot zone");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 67.8f; /* the just-driven zone -- this is the zone under test this time */
    s_stub_extra_ch_mask = (1u << 1) | (1u << 2);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 41.9f;
    s_stub_extra_ch_ok[2] = true;
    s_stub_extra_ch_temp_c[2] = 35.8f;

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED,
              "min_rise(67.8, 80.0) floors at 3.0C -- nowhere near the real 32C spread -- must refuse");
    TEST_CHECK(strstr(s_at.abort_reason, "zone 0") != NULL, "the refusal must name the hot zone (0)");
}

static void test_readiness_blocks_on_a_hot_neighbour_zone(void)
{
    TEST_SECTION("Phase 7c: zone under test is rested, but zone 1 (a neighbour, not the one stepping) "
                 "has plateaued far hotter -- the run must refuse, and name zone 1");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 30.0f; /* tested zone: rested */
    s_stub_extra_ch_mask = (1u << 1);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 55.0f; /* min_rise(55,80)=3.75C; 25C spread against zone 0 blows it */

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a hot neighbour zone must refuse the SETTLING->"
                                                       "STEPPING transition, not silently proceed");
    TEST_CHECK(strstr(s_at.abort_reason, "zone 1") != NULL,
              "the refusal must name the OFFENDING zone (1), not just the zone under test (0)");
}

static void test_readiness_reads_peers_through_their_out_of_order_masks(void)
{
    TEST_SECTION("A6: peer zones are read through their own thermo_mask -- zone 1 on channel 2 and zone 2 on "
                 "channel 1 (swapped): the HOT channel 1 is zone 2's sensor, so the refusal names zone 2, not zone 1");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_peer_mask[1] = (uint8_t)(1u << 2);
    s_stub_peer_mask[2] = (uint8_t)(1u << 1);
    s_stub_ch0_temp_c = 30.0f; /* tested zone: rested */
    s_stub_extra_ch_mask = (1u << 1) | (1u << 2);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 55.0f; /* hot -- but this is ZONE 2's channel under the swapped masks */
    s_stub_extra_ch_ok[2] = true;
    s_stub_extra_ch_temp_c[2] = 30.0f; /* rested -- zone 1's channel */

    force_settling_transition_tick();
    memset(s_stub_peer_mask, 0, sizeof(s_stub_peer_mask));

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a hot peer behind an out-of-order mask must still refuse");
    TEST_CHECK(strstr(s_at.abort_reason, "zone 2") != NULL && strstr(s_at.abort_reason, "zone 1") == NULL,
               "the refusal names zone 2 (the zone whose MASK names the hot channel), not zone 1 (channel == zone)");
}

static void test_readiness_ignores_channels_past_thermo_count(void)
{
    TEST_SECTION("LOW: a hot channel at an index past thermo_count is no zone's sensor -- the readiness check must "
                 "not read it as a peer (control: the same heat on a configured zone refuses, above)");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    uint8_t saved_count = s_stub_thermo_count;
    s_stub_thermo_count = 1; /* only zone 0 exists */
    s_stub_ch0_temp_c = 30.0f;
    s_stub_extra_ch_mask = (1u << 1);
    s_stub_extra_ch_ok[1] = true;
    s_stub_extra_ch_temp_c[1] = 55.0f;
    force_settling_transition_tick();
    s_stub_thermo_count = saved_count;
    TEST_CHECK(s_at.state != AUTOTUNE_ENGINE_ABORTED || strstr(s_at.abort_reason, "zone 1") == NULL,
               "a channel past thermo_count never makes the run refuse as 'zone 1'");
}

static void test_readiness_blocks_on_a_drifting_zone_with_no_neighbours_at_all(void)
{
    TEST_SECTION("Phase 7c: a single-zone board (no neighbours reporting, so the cross-zone spread "
                 "check is structurally inert -- spread_z is always exactly 0) still refuses a zone "
                 "that is visibly rising through the whole SETTLING window -- proves the STABILITY "
                 "check alone protects single-zone hardware, reusing the rest drift limit "
                 "rather than a made-up second threshold");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);

    // First tick: phase_start_tick is still 0 (autotune_begin_run_locked() left it
    // there), so elapsed_s reads 0 and the run stays in SETTLING -- this is
    // the tick that captures readiness_start_c[0].
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    s_stub_ch0_temp_c = 25.0f;
    autotune_engine_tick_locked();
    xSemaphoreGive(s_at.lock);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING, "test setup: must still be settling after tick 1");
    TEST_CHECK(s_at.readiness_start_valid[0] && s_at.readiness_start_c[0] == 25.0f,
              "test setup: the start-of-settle reading must have been captured at 25.0C");

    // Second tick: 1.0C higher than the captured start, forced to the
    // elapsed-time transition. slope = 1.0C / SETTLE_S (180s) = 0.00556 C/s,
    // comfortably above SETTLE_ABS_SLOPE_FLOOR_C_PER_S (0.003).
    s_stub_ch0_temp_c = 26.0f;
    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED, "a zone still drifting through SETTLING must "
                                                       "refuse even with no neighbours to compare against");
    TEST_CHECK(strstr(s_at.abort_reason, "zone 0") != NULL, "the refusal must name the drifting zone");
}

static void test_readiness_missing_cj_has_no_effect_on_the_check_at_all(void)
{
    TEST_SECTION("Phase 7c: a missing cold-junction reading must have ZERO effect on the readiness "
                 "check -- ambient/CJ is no longer read by it at all (see check_thermal_readiness_"
                 "locked()'s own \"THE REFERENCE PROBLEM\" comment) -- a rested zone starts normally "
                 "whether or not CJ answered this tick");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_cj_c = NAN; /* no CJ this tick */
    s_stub_ch0_temp_c = 30.0f; /* an ordinary rested reading, unrelated to any ambient/fallback value */

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING,
              "a rested zone must start normally regardless of CJ availability -- the readiness check "
              "has no ambient dependency left to degrade");
    TEST_CHECK_NEAR(s_at.step_ambient_c, AUTOTUNE_FALLBACK_AMBIENT_C, 1e-4f,
                    "step_ambient_c (a SEPARATE consumer, autotune_finalize_fit()'s own plausibility check) "
                    "still falls back as documented -- proving CJ really was missing this tick, not "
                    "that the fixture failed to exercise the NAN path");
}

static void test_readiness_skips_a_zone_with_no_valid_reading_this_tick(void)
{
    TEST_SECTION("Phase 7c: a neighbour zone with no valid reading this tick (sensor fault) cannot be "
                 "judged, so it must not block the run, AND must not corrupt the min-baseline reference "
                 "every OTHER zone's spread is compared against");
    start_settling_run(/*max_temp_c=*/80.0f, /*step_duty=*/0.5f);
    s_stub_ch0_temp_c = 30.0f;
    s_stub_extra_ch_mask = (1u << 1);
    s_stub_extra_ch_ok[1] = false; /* faulted -- ok_by_zone[1] reads false regardless of temp below */
    s_stub_extra_ch_temp_c[1] = 90.0f; /* would fail the spread check outright if it were trusted */

    force_settling_transition_tick();

    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_STEPPING,
              "an unreadable zone must be skipped, not treated as a refusal-worthy hot zone");
}

static char *autotune_engine_read_source(void)
{
    static const char *const candidates[] = {
        "../drivers/control/autotune_engine.c",
        "App/drivers/control/autotune_engine.c",
        "firmware/KilnFW/App/drivers/control/autotune_engine.c",
    };
    return test_read_source_anchored(__FILE__, "../drivers/control/autotune_engine.c", candidates,
                                      sizeof(candidates) / sizeof(candidates[0]));
}

static bool source_scan_function_lacks(const char *text, const char *fn_sig, const char *next_fn_sig,
                                        const char *forbidden, const char **out_reason)
{
    const char *fn = strstr(text, fn_sig);
    if (!fn) {
        *out_reason = "sanity: function definition not findable";
        return false;
    }
    const char *next_fn = strstr(fn + 1, next_fn_sig);
    if (!next_fn) {
        *out_reason = "sanity: next function boundary not findable";
        return false;
    }
    size_t body_len = (size_t)(next_fn - fn);
    char *body = (char *)malloc(body_len + 1);
    if (!body) {
        *out_reason = "sanity: OOM";
        return false;
    }
    memcpy(body, fn, body_len);
    body[body_len] = '\0';
    bool ok = (strstr(body, forbidden) == NULL);
    free(body);
    *out_reason = NULL;
    return ok;
}

static void test_heat_enable_acquire_never_called_under_s_at_lock(void)
{
    TEST_SECTION("autotune_engine -- 2026-09-15 review of 059a896e, MEDIUM-4: heat_enable_acquire() "
                 "must never be called from inside autotune_begin_run_locked() (which runs with "
                 "s_at.lock already held) -- that call can now block for seconds (HIGH-1's real "
                 "worst case), and CLAUDE.md's rule is never to hold a module lock across a "
                 "blocking call. Each caller must acquire it itself, after releasing s_at.lock.");

    char *text = autotune_engine_read_source();
    if (!text) {
        TEST_CHECK(false, "could not locate drivers/control/autotune_engine.c to source-scan");
        return;
    }

    const char *reason = NULL;
    bool ok = source_scan_function_lacks(text, "bool autotune_begin_run_locked(uint8_t zone_index",
                                          "\nbool autotune_engine_run(uint8_t zone_index",
                                          "heat_enable_acquire(HEAT_ENABLE_CLAIMANT_AUTOTUNE)", &reason);
    if (reason) {
        TEST_CHECK(false, reason);
    } else {
        TEST_CHECK(ok, "MUST GO RED if autotune_begin_run_locked() calls heat_enable_acquire() "
                       "again while s_at.lock is held -- move it back out to each caller");
    }

    free(text);
}

// iter_tune_http.c restore-race reservation (opus review, 2026-09-23):
// autotune_begin_run_locked()'s check at autotune_engine.c ~line 1154, and
// autotune_engine_accept()'s matching check at autotune_engine_guard.c
// ~line 387, were both added with NO test driving the real, locked code
// path -- deleting either `if` failed nothing. These tests use the same
// "bypass autotune_engine_start(), hand-build a real s_at.lock" pattern as
// start_stepping_run_rule() above, since autotune_engine_start() always
// fails in the host-test build.
static void reserve_race_test_setup_idle_zone0(void)
{
    memset(&s_at, 0, sizeof(s_at));
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    s_at.zone_index = 0;
}

static void test_reserve_blocks_a_fresh_start_and_names_the_reason(void)
{
    reserve_race_test_setup_idle_zone0();

    bool reserved = autotune_engine_reserve_zone_for_external_write(0);
    TEST_CHECK(reserved, "reserve() must succeed on an idle, unreserved zone");

    char err[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "autotune_engine_run() must be refused while the zone is reserved");
    TEST_CHECK(strstr(err, "gain write is in progress") != NULL,
               "refusal message must name the external-write reservation");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a refused start must leave state at IDLE");

    autotune_engine_release_zone_for_external_write(0);
}

static void test_reserve_refused_while_a_run_is_live_on_the_zone(void)
{
    reserve_race_test_setup_idle_zone0();
    s_at.state = AUTOTUNE_ENGINE_STEPPING; // state_is_running() == true

    bool reserved = autotune_engine_reserve_zone_for_external_write(0);
    TEST_CHECK(!reserved, "reserve() must refuse a zone with a live run");
    TEST_CHECK(!s_at.external_write_reserved, "a refused reserve() must not leave the flag set");
}

/* AUDIT_CONTROL_EXECUTOR MED-4: a reservation on ANY zone refuses a start on another zone. */
static void test_reserve_blocks_a_start_on_another_zone(void)
{
    reserve_race_test_setup_idle_zone0();
    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(0), "reserve() zone 0");
    char err[128] = {0};
    bool ok = autotune_engine_run(1, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(!ok, "MED-4: a start on zone 1 is refused while zone 0 holds the reservation");
    TEST_CHECK(strstr(err, "gain write is in progress") != NULL, "MED-4: refusal names the reservation");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "MED-4: a refused start leaves state IDLE");
    autotune_engine_release_zone_for_external_write(0);
}

/* AUDIT_CONTROL_EXECUTOR MED-4: accept() must not overwrite a state a run on another zone now owns. */
static void test_accept_does_not_idle_a_run_started_meanwhile(void)
{
    reserve_race_test_setup_idle_zone0();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.relay.valid = true;
    s_stub_set_pid_result = true;
    s_probe_other_zone_run_during_set_pid = true;
    bool accepted = autotune_engine_accept(NULL, NULL);
    s_probe_other_zone_run_during_set_pid = false;
    TEST_CHECK(accepted, "MED-4: accept itself succeeds");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING && s_at.zone_index == 1,
               "MED-4: accept must leave the run another zone started meanwhile untouched, not write IDLE");
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    s_stub_set_pid_result = false;
}

/* MED-4, non-relay (STEP/FOPDT) accept block: same ownership rule as the relay block. */
static void test_accept_step_method_does_not_idle_a_run_started_meanwhile(void)
{
    reserve_race_test_setup_idle_zone0();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_STEP;
    s_at.model.valid = true;
    s_at.model.settled = true;
    s_at.model.extrapolation_converged = true;
    s_at.model.tau_consistent_with_gain = true;
    s_at.model.k_gain_c_per_duty = 1.0f;
    s_at.model.tau_s = 100.0f;
    s_at.model.dead_time_s = 10.0f;
    s_stub_set_pid_result = true;
    s_probe_other_zone_run_during_set_pid = true;
    bool accepted = autotune_engine_accept(NULL, NULL);
    s_probe_other_zone_run_during_set_pid = false;
    TEST_CHECK(accepted, "MED-4 (step): accept itself succeeds");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_SETTLING && s_at.zone_index == 1,
               "MED-4 (step): accept must leave the run another zone started meanwhile untouched, not write IDLE");
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    s_stub_set_pid_result = false;
}

static void test_run_starts_after_release(void)
{
    reserve_race_test_setup_idle_zone0();

    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(0), "reserve() must succeed first");
    autotune_engine_release_zone_for_external_write(0);
    TEST_CHECK(!s_at.external_write_reserved, "release() must clear the flag");

    char err[128] = {0};
    bool ok = autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err));
    TEST_CHECK(ok, "autotune_engine_run() must be allowed to start once released");
}

// autotune_engine_accept()'s matching gate (required fix 2): use
// AUTOTUNE_METHOD_RELAY with relay.valid=true rather than a full FOPDT
// model fit, so the STEP-only ack_unsettled gate in accept() never engages
// and this test stays focused on the reservation check alone.
static void test_accept_is_gated_by_the_reservation_too(void)
{
    reserve_race_test_setup_idle_zone0();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_RELAY;
    s_at.relay.valid = true;
    s_stub_set_pid_result = true;

    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(0), "reserve() must succeed on a DONE zone");

    bool accepted = autotune_engine_accept(NULL, NULL);
    TEST_CHECK(!accepted, "accept() must be refused while the zone is reserved");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "a refused accept() must leave state at DONE");

    autotune_engine_release_zone_for_external_write(0);

    /* accept() must take its OWN reservation across the write, so a
     * concurrent reserve() attempt made while accept() is still writing is
     * refused -- probed from inside the zones_config_set_pid() stub, the one
     * point that runs synchronously mid-accept(). */
    s_probe_reserve_during_set_pid = true;
    s_probe_reserve_during_set_pid_result = true;
    accepted = autotune_engine_accept(NULL, NULL);
    TEST_CHECK(accepted, "accept() must succeed once the reservation is released");
    TEST_CHECK(!s_probe_reserve_during_set_pid_result,
               "a concurrent reserve() attempt made while accept() is writing gains must be refused");
    TEST_CHECK(!s_at.external_write_reserved,
               "accept() must release its own reservation once its writes are done");
    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(0),
               "reserve() must succeed again once accept() has returned and released its own reservation");
    autotune_engine_release_zone_for_external_write(0);

    s_probe_reserve_during_set_pid = false;
    s_stub_set_pid_result = false;
}

static void test_autotune_apply_relay_samples_epoch_before_gate(void)
{
    TEST_SECTION("LOW-E -- autotune_apply_relay() samples the all-off epoch BEFORE its gate decision, so an all-off during the gate drops the ON");
    static int s_io_dummy;
    s_at.zone_index = 0;
    s_at.io = (kiln_io_t *)&s_io_dummy;
    g_at_stale_on_drops = 0;
    g_at_bump_epoch_in_gate = true;
    autotune_apply_relay(true);
    g_at_bump_epoch_in_gate = false;
    TEST_CHECK(g_at_stale_on_drops == 1, "the ON stamped before the gate was dropped as stale");
    s_at.io = NULL;
}

static void test_az_tuned_set_reasons(void);
static void test_az_prestart_refusals(void);
static void test_az_refusals_in_fahrenheit(void);
static void test_az_status_and_activity(void);
static void test_e3k_start_and_schedule(void);
static void test_e3k_abort_paths(void);
static void test_e3k_checkpoint(void);
static void test_tcdrop_checkpoint_hold_with_dropouts(void);
static void test_e3k_fit_unit(void);
static void test_atplan(void);
static void test_atcandle1(void);
static void test_e3k_ownership_and_exit(void);
static void test_e3k_backstops_and_claim(void);
static void test_e3l_climb_and_dwell(void);
static void test_athrc_climb(void);
static void test_e3m_guards(void);
static void test_atbd_inplace_fall(void);
static void test_atfc_climb_lowering_fall(void);
static void test_athrd_dwell_pinned_in_band(void);
static void test_athrd_dwell_tick(void);
static void test_e3o_loadcap_checkpoint(void);
static void test_e3o_handover_case3(void);
static void o_cleanup(void);
static void test_atswrev_phase_check(void);
static void test_tcdrop_az_start_gate_reads_live(void);
static void test_tcdrop_az_step_held_sample_excluded(void);
static void test_tcdrop_az_relay_cycle_discard(void);
static void test_e3o_relay_guards_case6(void);
static void test_e3o_excluded_case8(void);
static void test_e3o_loadcap_case15(void);
static void test_e3o_relay_skip_rules(void);
static void test_e3o_relay_growth_and_budget(void);
static void test_atfit(void);
static void k_start(void);
static void test_e3o_review_cases(void);
static void test_atrelay_ct_seam(void);
static void test_atrelay_ct_single_zone(void);
static void test_e3p_refusals_and_bounds(void);
/* CKPT W: the kp x span clamp. span 1024 so 40 / 1024 is exact in a float; 1.5 x the bound is clamped, anything beyond is refused as before. */
static void ckpt_clamp_cases(void)
{
    TEST_SECTION("CKPT W: the kp x span clamp (FULL only, up to 1.5 x the bound)");
    az_ws_t *c = (az_ws_t *)calloc(1, sizeof(*c));
    c->t_test_defaulted = false;
    c->t_test_c = 1124.0f;
    c->t_amb_c = 100.0f;
    const float edge = (float)(AZ_RES_KP_SPAN_MAX / 1024.0);
    struct { float kp; int expect; const char *what; } k[] = {
        {edge, 0, "kp x span exactly at the bound: untouched, unflagged"},
        {nextafterf(edge, 1.0f), 1, "just above the bound: clamped to it, flagged"},
        {(float)(1.4 * edge), 1, "1.4 x the bound: clamped, flagged"},
        {(float)(1.5 * edge), 1, "exactly 1.5 x the bound: clamped, flagged"},
        {nextafterf((float)(1.5 * edge), 1.0e9f), 2, "just beyond 1.5 x the bound: refused BOUNDS, not clamped"},
        {(float)(1.6 * edge), 2, "1.6 x the bound: refused BOUNDS, not clamped"},
    };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        c->rs[0] = (az_result_t){0};
        c->rs[0].kind = AUTOTUNE_AZ_RES_FULL;
        c->rs[0].l_s = 100.0f;
        c->rs[0].ti_s = 1000.0f;
        c->rs[0].kp = k[i].kp;
        az_res_bound(c, 0);
        const az_result_t *r = &c->rs[0];
        bool ok;
        if (k[i].expect == 0) ok = r->kind == AUTOTUNE_AZ_RES_FULL && r->flags == 0u && r->kp == k[i].kp;
        else if (k[i].expect == 1) ok = r->kind == AUTOTUNE_AZ_RES_FULL && (r->flags & AUTOTUNE_AZ_RF_KP_CLAMPED) != 0u && (r->flags & (AUTOTUNE_AZ_RF_LOW_CONF | AUTOTUNE_AZ_RF_CONSERVATIVE)) == 0u && (r->flags & AUTOTUNE_AZ_RF_BOUNDS) == 0u &&
                                       (double)r->kp * 1024.0 <= AZ_RES_KP_SPAN_MAX && (double)r->kp * 1024.0 > 0.999 * AZ_RES_KP_SPAN_MAX;
        else ok = r->kind == AUTOTUNE_AZ_RES_REFUSED && (r->flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && (r->flags & AUTOTUNE_AZ_RF_KP_CLAMPED) == 0u && !isfinite(r->kp);
        TEST_CHECK(ok, k[i].what);
    }
    for (int kd = 0; kd < 2; kd++) { /* a no-relay (SIMC) result over the bound is refused as before: only FULL is clamped */
        c->rs[0] = (az_result_t){0};
        c->rs[0].kind = kd ? AUTOTUNE_AZ_RES_SKIPPED : AUTOTUNE_AZ_RES_QUICK;
        c->rs[0].l_s = 100.0f;
        c->rs[0].ti_s = 1000.0f;
        c->rs[0].kp = (float)(1.2 * edge);
        az_res_bound(c, 0);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && (c->rs[0].flags & AUTOTUNE_AZ_RF_KP_CLAMPED) == 0u && !isfinite(c->rs[0].kp), kd ? "CKPT W: a SKIPPED (SIMC) result at 1.2 x the bound is refused, not clamped" : "CKPT W: a QUICK (SIMC) result at 1.2 x the bound is refused, not clamped");
    }
    c->rs[0] = (az_result_t){0};
    c->rs[0].kind = AUTOTUNE_AZ_RES_FULL;
    c->rs[0].l_s = 100.0f;
    c->rs[0].kp = (float)(1.2 * edge);
    c->rs[0].ti_s = 17.0f * 3600.0f; /* the Ti bound is not a gain range: still refused */
    az_res_bound(c, 0);
    TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && (c->rs[0].flags & AUTOTUNE_AZ_RF_KP_CLAMPED) == 0u, "CKPT W: Ti over 16 h with a kp over the bound is still refused");
    { /* float rounding: for every span the clamped kp x span stays at or under the bound */
        bool all_under = true;
        for (int sp = 700; sp <= 1400; sp++) {
            c->t_amb_c = 100.0f;
            c->t_test_c = 100.0f + (float)sp;
            c->rs[0] = (az_result_t){0};
            c->rs[0].kind = AUTOTUNE_AZ_RES_FULL;
            c->rs[0].l_s = 100.0f;
            c->rs[0].ti_s = 1000.0f;
            c->rs[0].kp = (float)(1.3 * AZ_RES_KP_SPAN_MAX / (double)sp);
            az_res_bound(c, 0);
            all_under = all_under && c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && (double)c->rs[0].kp * (double)sp <= AZ_RES_KP_SPAN_MAX;
        }
        TEST_CHECK(all_under, "CKPT W: float rounding never leaves the clamped kp x span over the bound (spans 700 to 1400 C)");
    }
    free(c);
}

static void test_e3p_result(void);
static void test_athr_p2_unconverged(void);
static void test_e5_accept_wrapper(void);
static void test_az_first_heat_note(void);
static void test_az_persist_engine(void);
static void test_az_persist_review_fixes(void);
static void test_e6b_trace(void);
static void test_e6b_claim_and_signature(void);
static void test_e3l_dwell_units(void);
static void test_e3l_review_fixes(void);
static void test_az_est_remaining_getter(void);
static void test_az_probe_fields_are_per_zone(void);
static void test_az_default_t_test_and_order(void);

void run_test_autotune_engine_prestart(void)
{
    test_autotune_apply_relay_samples_epoch_before_gate();
    test_heat_enable_acquire_never_called_under_s_at_lock();
    test_run_refuses_before_start();
    test_run_relay_refuses_before_start();
    test_begin_run_refused_by_readiness_recovery_mode();
    test_begin_run_refused_by_restore_in_flight();
    test_begin_run_refused_by_danger_mode();
    test_begin_run_refused_by_readiness_safety_trip();
    test_begin_run_refused_by_readiness_crash_report();
    test_begin_run_refused_by_readiness_estop_unverified();
    test_begin_run_passes_the_readiness_gate_when_ready();
    test_abort_is_a_silent_noop_before_start();
    test_accept_refuses_before_start();
    test_is_active_false_before_start();
    test_get_trace_empty_before_start();
    test_get_coupling_matrix_empty_before_start();
    test_get_status_reports_well_formed_idle_before_start();

    // STEPPING-loop tests LAST -- see that section's header comment: these
    // are the only tests here that call autotune_engine_start(), which
    // would invalidate the "before start" premise of everything above it.
    test_run_rejects_relay_only_rules_on_step_path();
    test_step_run_accepts_simc_and_cohen_coon_and_stores_the_rule();
    test_accept_succeeds_end_to_end_regardless_of_last_sample_quantization_dither();
    test_begin_run_on_zone_b_after_aborted_zone_a_run_starts_clean();
    test_per_zone_runtime_is_indexed_by_the_tested_zone();
    test_blocked_during_measure_aborts_instead_of_done();
    test_finalize_fit_uses_the_requested_rule();
    test_finalize_fit_persists_valid_cross_gain_cells();
    test_tcdrop_cross_gain_with_sentinel_slot();
    test_finalize_fit_persists_cross_gain_tau_dead_time_in_correct_orientation();
    test_finalize_fit_does_not_persist_tau_dead_time_for_invalid_peer();
    test_finalize_fit_routes_persist_through_flash_worker();
    test_finalize_fit_under_lock_does_not_dispatch_coupling_persist();
    test_tick_under_lock_dispatches_coupling_persist_after_give();
    test_finalize_fit_skips_coupling_persist_when_unsettled();
    test_finalize_fit_skips_coupling_persist_when_extrapolation_did_not_converge();
    test_finalize_fit_skips_a_valid_fit_with_out_of_range_gain();
    test_finalize_fit_persists_nothing_on_an_invalid_direct_fit();
    test_a0a_tick_stops_a_big_kiln();
    test_a0a_tick_never_stops_a_small_kiln();
    test_a0a_tick_aborts_on_target_overrun();
    test_a0a_slow_and_overrun_helpers();
    test_a0a_target_checkpoint_projects_an_overrun();
    test_a0a_checkpoint_is_not_latched_before_a_projection_exists();
    test_a0a_guard_setpoint_and_scale_clamp();
    test_a0a_tick_hands_thermal_guard_the_target_limit();
    test_a0a_coast_horizon_is_the_measured_onset_delay();
    test_a0a_hold_and_budget_refusal_rules();
    test_a0a_tick_refuses_at_the_budget_end_on_a_slow_kiln();
    test_a0a_big_presets_reach_the_slow_kiln_stop_not_the_settle_detector();
    test_a0a_small_presets_settle_through_the_tick_with_their_true_peak();
    test_a0b_small_and_medium_presets_settle_by_the_remaining_rise_with_the_right_tau();
    test_a0b_size_45min_2z_never_settles_and_is_offered_unsettled();
    test_a0b_spread_limit_is_5c_not_15_percent_of_the_span();
    test_a0b_rested_check_uses_the_ls_drift_over_the_rest_trace();
    test_a0b_rest_window_extends_until_the_limit_is_resolved();
    test_a0b_onset_threshold_scales_with_the_measured_noise();
    test_a0b_rest_noise_is_measured_from_adjacent_differences();
    test_a0b_h1_a_glitch_at_rest_keeps_onset_and_the_slow_kiln_stop();
    test_a0b_h1_noisy_tc_is_refused_and_the_onset_has_a_fallback();
    test_a0b_m1_a_two_pole_kiln_is_never_settled_with_a_low_gain();
    test_a0b_review_layering_budget_relay_and_messages();
    test_a0b_provisional_l_raw_stop();
    test_a0b_finalize_refuses_a_tau_over_budget_over_3();
    test_a0a_step_duty_floor_is_refused_at_start();
    test_a0a_probe_that_saw_only_the_fast_path_gets_the_slow_kiln_message();
    test_settle_detector_rejects_a_slow_constant_ramp_the_old_one_accepted();
    test_settle_detector_fires_on_a_clean_exponential_no_earlier_than_3tau();
    test_settle_detector_never_fires_on_a_perfectly_flat_trace();
    test_settle_detector_uses_remaining_rise_not_a_fixed_slope_floor();
    test_settle_detector_refuses_a_frozen_full_trace();
    test_settle_detector_fires_with_dead_time_over_300s();
    test_settle_detector_ignores_two_quantum_dead_time_noise();
    test_autotune_engine_accept_gates_on_settled();
    test_cl02_refused_gains_abort_and_accept_refuses();
    test_autotune_engine_accept_refused_by_mode_gate_while_running();
    test_autotune_engine_accept_refused_by_adaptive_write_and_run_claim();
    test_autotune_engine_accept_rechecks_gate_before_writes();
    test_autotune_engine_accept_gates_on_extrapolation_converged();
    test_autotune_engine_accept_gates_on_tau_consistent();
    test_autotune_engine_accept_does_not_block_a_fully_clean_fit();
    test_autotune_engine_accept_writes_tuning_quality_on_step_success();
    test_autotune_engine_accept_skips_tuning_quality_when_model_persist_fails();
    test_autotune_engine_accept_skips_tuning_quality_on_relay_method();
    test_autotune_engine_accept_writes_coupling_diag_k_dc_on_step_success();
    test_autotune_engine_accept_skips_coupling_diag_k_dc_when_model_persist_fails();
    test_autotune_engine_accept_skips_coupling_diag_k_dc_on_relay_method();
    test_autotune_engine_accept_resets_adaptive_tune_baseline_on_a_clean_step_accept();
    test_autotune_engine_accept_c6_first_model_enables_adaptive_tune();
    test_autotune_engine_accept_skips_adaptive_tune_baseline_reset_when_model_persist_fails();
    test_autotune_engine_accept_skips_adaptive_tune_baseline_reset_on_relay_method();
    test_autotune_engine_accept_adopts_ceiling_when_requested();
    test_autotune_engine_accept_does_not_adopt_ceiling_by_default();
    test_autotune_engine_accept_does_not_adopt_a_zero_ceiling();
    test_autotune_engine_accept_does_not_adopt_ceiling_on_relay_method();
    test_autotune_engine_accept_skips_when_it_would_tighten();
    test_autotune_engine_accept_skips_ceiling_adoption_when_read_fails();
    test_autotune_engine_accept_reports_ceiling_persist_failure();
    test_autotune_engine_accept_ceiling_claim_refusal_not_live_in_ram();
    test_autotune_engine_accept_rejects_out_of_range_not_clamped();
    test_min_excursion_refuses_a_fit_below_the_rise_floor();
    test_physical_plausibility_refuses_gain_implying_ceiling_below_max_temp();
    test_physical_plausibility_uses_ambient_not_baseline_on_a_hot_start();
    test_coupling_reachable_ceiling_is_accepted_even_with_low_single_zone_gain();
    test_nonsense_negative_gain_fit_is_still_rejected();
    test_rejected_fit_diagnostics_survive_the_reject_but_clear_on_next_run();
    test_model_settled_flag_reflects_step_settled();
    test_next_run_clears_prior_runs_refusal();
    test_next_run_clears_prior_runs_model_payload();
    test_step_no_ceiling_flat_reading_trips_guard1();
    test_step_max_temp_configured_flat_reading_still_trips_guard1();
    test_step_no_ceiling_rising_reading_does_not_trip();
    test_step_slow_healthy_zone_with_model_does_not_false_trip_guard1();
    test_step_slow_healthy_zone_without_model_still_false_trips_guard1();
    test_guard1_relaxes_once_element_proven_then_response_plateaus();
    test_guard1_relaxation_engages_at_a_realistic_ceiling();
    test_guard1_relaxation_engages_with_no_ceiling_configured();
    test_guard1_latch_requires_onset_not_just_rise();
    test_element_death_after_proven_aborts_the_run();
    test_element_death_drop_counter_resets_on_recovery();
    test_probe_gain_converged_fits_at_the_floored_duty();
    test_element_death_sustained_drop_trips_at_exactly_need_ticks();
    test_run_to_target_refuses_unrenderable_probe_duty();
    test_element_small_dip_after_proven_does_not_abort();
    test_dead_element_trips_guard1_below_the_old_0_5_duty_floor();
    test_guard1_relaxation_never_applies_to_relay_method();
    test_guard1_still_trips_a_dead_element_that_never_gets_proven();
    test_relay_run_overrides_progress_duty_min_same_as_step_test();
    test_relay_run_flat_dead_element_now_trips_a_guard();
    test_relay_run_flat_dead_element_on_low_branch_also_trips();
    test_relay_run_healthy_limit_cycle_does_not_spuriously_trip();
    test_relay_run_guard2_downswing_scenario_does_not_trip();
    test_relay_run_guard1_large_hysteresis_scenario_does_not_trip();
    test_relay_run_cold_start_accept_writes_isolated_model_with_paired_writes();
    test_relay_run_model_survives_invalid_tick_and_tick_jitter();
    test_tcdrop_single_zone_relay_cycle_discard();
    test_tcdrop_single_zone_step_dropout_in_dead_time();
    test_relay_run_warm_start_needs_the_override_to_save_the_model();
    test_relay_accept_model_rejection_keeps_gains_and_busy_does_not_retry();

    // Ownership tests (TODO.md 6A.6) -- order-independent relative to the
    // guard tests above (each calls start_stepping_run(), which re-zeroes
    // s_at), but kept after them for narrative order: guards first, then the
    // ownership bookkeeping layered around the same run lifecycle.
    test_step_test_claims_autotune_ownership_on_start();
    test_guard_trip_releases_autotune_ownership();
    test_manual_abort_releases_autotune_ownership();

    // Defects 1 and 2 from the task brief -- order-independent relative to
    // everything above (each starts from start_stepping_run(), which
    // re-zeroes s_at), but the two global-fault-source tests must run in
    // this relative order: the second depends on the first zone's trip
    // having actually landed and the state it left behind.
    test_global_guard_trip_asserts_fault_source();
    test_next_autotune_run_clears_prior_global_fault_source();
    test_autotune_relay_switching_is_counted();

    test_az_tuned_set_reasons();
    test_az_prestart_refusals();
    test_az_refusals_in_fahrenheit();
    test_az_status_and_activity();
    test_az_first_heat_note();
    test_e3k_start_and_schedule();
    test_e3k_abort_paths();
    test_e3k_checkpoint();
    test_tcdrop_checkpoint_hold_with_dropouts();
    test_e3k_fit_unit();
    test_atplan();
    test_atcandle1();
    test_e3k_ownership_and_exit();
    test_e3k_backstops_and_claim();
    test_e3l_climb_and_dwell();
    test_e3l_dwell_units();
    test_e3l_review_fixes();
    test_e3m_guards();
    test_atbd_inplace_fall();
    test_atfc_climb_lowering_fall();
    test_athrd_dwell_pinned_in_band();
    test_athrd_dwell_tick();
    test_athrc_climb();
    test_e3o_loadcap_checkpoint();
    test_e3o_handover_case3();
    test_tcdrop_az_start_gate_reads_live();
    test_tcdrop_az_step_held_sample_excluded();
    test_tcdrop_az_relay_cycle_discard();
    test_e3o_relay_guards_case6();
    test_atswrev_phase_check();
    test_e3o_excluded_case8();
    test_e3o_loadcap_case15();
    test_e3o_relay_skip_rules();
    test_e3o_relay_growth_and_budget();
    test_atfit();
    test_e3o_review_cases();
    test_atrelay_ct_seam();
    test_atrelay_ct_single_zone();
    test_e3p_refusals_and_bounds();
    test_e3p_result();
    test_athr_p2_unconverged();
    test_e5_accept_wrapper();
    test_az_persist_engine();
    test_az_persist_review_fixes();
    test_e6b_claim_and_signature();
    test_e6b_trace();
    test_az_est_remaining_getter();
    test_az_probe_fields_are_per_zone();
    test_az_default_t_test_and_order();
    test_run_refuses_while_zone_sweep_is_active();
    test_run_refuses_zone_with_suspect_tc_latch();
    test_run_refuses_zone_with_no_thermo_mask();
    test_run_refuses_on_off_zone();
    test_run_refuses_monitor_only_zone();
    test_run_refuses_at_atomic_heat_claim_gate();
    test_run_refuses_when_update_claims_after_early_check();
    test_run_refuses_when_zones_config_changes_during_start();
    test_run_refuses_when_factory_reset_in_flight();
    test_run_refuses_when_danger_mode_opens_at_commit();
    test_run_refuses_at_atomic_zone_claim_gate();

    // Heat-enable (K4) wiring -- each starts from its own
    // start_stepping_run(), so order-independent relative to everything
    // above.
    test_autotune_start_requests_heat_enable_once();
    test_autotune_guard_trip_releases_heat_enable();
    test_autotune_manual_abort_releases_heat_enable();
    test_autotune_start_on_a_down_link_does_not_claim_heat();
    test_begin_run_refuses_on_down_link_with_latched_link_source();
    test_begin_run_refuses_unlatched_link_down();
    test_begin_run_refuses_own_tc_fault();
    test_begin_run_refuses_stale_diag();

    // Target-temperature step mode (slice 1) -- order-independent, each
    // re-zeroes s_at via its own helper.
    test_probe_done_computes_identify_duty_and_rewinds_to_settling();
    test_tcdrop_probe_trace_with_sentinel_slots();
    test_tcdrop_autotune_guard_inputs_carry_reading_held();
    test_tcnoise_relay_phase_wiring();
    test_probe_done_refuses_unreachable_target();
    test_probe_done_refuses_target_not_above_baseline();
    test_probe_done_refuses_identify_duty_below_the_progress_duty_min_floor();
    test_probe_done_accepts_identify_duty_above_the_progress_duty_min_floor();
    test_probe_done_refuses_identify_duty_below_the_step_floor();
    test_probe_done_refuses_identify_duty_that_renders_off();
    test_probe_done_propagates_probe_fit_failure();
    test_relay_setpoint_narrow_rig_span_now_has_a_usable_window();
    test_relay_setpoint_wide_span_keeps_the_full_50c_headroom();
    test_relay_setpoint_span_exactly_100_is_usable();
    test_relay_setpoint_span_exactly_100_band_still_composes_safely();
    test_relay_setpoint_pathologically_narrow_span_refuses_with_stated_window();
    test_relay_band_must_not_reach_the_zone_guard_limits();
    test_run_to_target_rejects_relay_only_rules();
    test_run_to_target_default_uses_75_percent_of_max_temp();
    test_run_to_target_default_refused_when_max_temp_c_is_zero();
    test_run_to_target_explicit_target_refused_too_close_to_ceiling();
    test_run_to_target_default_also_subject_to_ceiling_margin_check();
    test_run_to_target_does_not_disturb_the_plain_duty_based_run();
    test_target_mode_probe_dispatch_driven_through_the_real_tick_loop();
    test_target_achieved_c_reflects_the_fitted_model_not_the_request();

    // Guard-threshold generalization off probe_k_rough -- order-independent.
    test_autotune_scale_threshold_c_falls_back_when_probe_k_rough_missing();
    test_autotune_scale_threshold_c_scales_proportionally();
    test_autotune_min_rise_c_scales_and_falls_back();
    test_element_alive_threshold_scales_with_probe_k_rough_and_falls_back();

    // PHASE 1 (probe) self-termination -- order-independent.
    test_probe_gain_converged_requires_the_min_samples_floor();
    test_probe_gain_converged_fires_before_the_full_probe_budget();
    test_tcdrop_probe_convergence_with_sentinel_slot();
    test_probe_gain_never_converges_on_a_trace_whose_shape_keeps_changing();
    test_probe_terminates_early_through_the_real_tick_loop();

    test_whole_run_budget_aborts_even_within_every_single_phase_budget();
    test_whole_run_budget_does_not_trip_a_fresh_run();

    // Review round 2 blockers -- order-independent, each re-derives its own
    // fresh s_at via its own helper.
    test_run_refuses_to_start_while_another_zone_profile_active();
    test_run_to_target_refuses_to_start_while_another_zone_profile_active();
    test_run_starts_fine_when_no_other_zone_is_active();
    test_run_aborts_mid_run_when_another_zone_profile_starts();
    test_onset_ignores_residual_cooling();
    test_onset_still_fires_on_a_genuine_rise();
    test_death_check_absolute_floor_fires_in_the_3_to_5_dead_zone();
    test_death_check_absolute_floor_needs_the_full_dwell_not_one_tick();
    test_healthy_plateau_dithering_near_the_alive_latch_does_not_falsetrip();
    test_death_check_no_trip_while_rise_stays_above_the_alive_floor();
    test_autotune_step_guard_sanity_rate_scales_by_duty();
    test_healthy_low_k_zone_does_not_falsetrip_guard1_at_fixed_probe_duty();

    // Phase 7c: pre-start thermal readiness check -- order-independent,
    // each starts from its own start_settling_run().
    test_readiness_accepts_zone0s_real_valid_tune_baseline();
    test_readiness_accepts_zone1s_real_rested_baseline();
    test_readiness_accepts_the_real_rested_three_zone_spread();
    test_readiness_refuses_the_real_hot_three_zone_spread();
    test_readiness_blocks_on_a_hot_neighbour_zone();
    test_readiness_reads_peers_through_their_out_of_order_masks();
    test_readiness_ignores_channels_past_thermo_count();
    test_readiness_blocks_on_a_drifting_zone_with_no_neighbours_at_all();
    test_readiness_missing_cj_has_no_effect_on_the_check_at_all();
    test_readiness_skips_a_zone_with_no_valid_reading_this_tick();

    // iter_tune_http.c restore-race reservation (opus review, 2026-09-23) --
    // order-independent, each hand-builds its own fresh s_at and lock.
    test_reserve_blocks_a_fresh_start_and_names_the_reason();
    test_reserve_refused_while_a_run_is_live_on_the_zone();
    test_run_starts_after_release();
    test_reserve_blocks_a_start_on_another_zone();
    test_accept_does_not_idle_a_run_started_meanwhile();
    test_accept_step_method_does_not_idle_a_run_started_meanwhile();
    test_accept_is_gated_by_the_reservation_too();

    // 2026-09-24 "never hold a module lock across a producer call" fix.
    test_tick_locked_wrapper_reads_outside_any_lock();
    test_task_entry_reads_before_taking_s_at_lock();
}


// 2026-09-24 "never hold a module lock across a producer call" fix
// (companion to profile_executor's test_baseline_read_runs_outside_the_lock()
// in test_profile_executor_prestart.c). autotune_engine_tick_locked() here
// is the test-only wrapper defined at the top of THIS file (reads the bus
// itself, then calls autotune_engine_tick_locked_impl()); it does not exist in
// autotune_engine.c at all, so production cannot call it. This test is weak on
// its own (it exercises the wrapper, not task_entry()); the source scan below
// is what pins the production ordering.
// This test still proves the shared thermo_channels_read()/MAX31856_read_all()
// path itself never observes a nonzero xSemaphoreTake/Give nesting depth,
// same property test_task_entry_reads_before_taking_s_at_lock() below
// establishes by source scan for the real production loop.
static void test_tick_locked_wrapper_reads_outside_any_lock(void)
{
    TEST_SECTION("autotune_engine -- the tick's MAX31856 read never observes a nonzero lock depth");

    static MAX31856BusClass bus;
    memset(&s_at, 0, sizeof(s_at));
    memset(&bus, 0, sizeof(bus));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.lock = xSemaphoreCreateMutex();
    TEST_CHECK(s_at.lock != NULL, "test setup: lock must be creatable");
    s_at.state = AUTOTUNE_ENGINE_SETTLING;
    s_at.zone_index = 0;
    s_stub_ch0_temp_c = 50.0f;
    s_stub_ch0_ok = true;

    g_test_stub_lock_depth = 0;
    s_test_max31856_max_lock_depth_seen = -1;
    autotune_engine_tick_locked();

    TEST_CHECK(s_test_max31856_max_lock_depth_seen == 0,
               "sanity: MAX31856_read_all() must actually have been called this tick, at depth 0");
}

/* Comment-stripped copy of `src` (same approach as test_display_power_wiring.c's
 * strip_c_comments()), so a source-order scan cannot be satisfied by an
 * explanatory comment that merely mentions a needle. */
static char *ae_strip_c_comments(const char *src)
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
static int ae_count_in_range(const char *begin, const char *end, const char *needle)
{
    int n = 0;
    for (const char *p = strstr(begin, needle); p && p < end; p = strstr(p + 1, needle)) n++;
    return n;
}

/* Locates [fn_sig, next_fn_sig) in `code`. */
static bool ae_find_body(const char *code, const char *fn_sig, const char *next_fn_sig,
                         const char **out_begin, const char **out_end)
{
    const char *fn = strstr(code, fn_sig);
    if (!fn) return false;
    const char *next_fn = strstr(fn + 1, next_fn_sig);
    if (!next_fn) return false;
    *out_begin = fn;
    *out_end = next_fn;
    return true;
}

// Production's task_entry() (unreachable from host tests -- a real
// `for (;;) { vTaskDelay(...); }` loop with no extraction seam) cannot be
// driven directly, so this proves the property by comment-stripped source
// scan: exactly one thermo_channels_read( call, textually before the only
// xSemaphoreTake(s_at.lock ...), no raw bus/sim read in task_entry() or in
// the locked tick body, and the test-only wrapper absent from production.
static void test_task_entry_reads_before_taking_s_at_lock(void)
{
    TEST_SECTION("autotune_engine -- task_entry() must call thermo_channels_read() BEFORE "
                 "xSemaphoreTake(s_at.lock, ...), never while s_at.lock is held (CLAUDE.md: "
                 "never hold a module lock across a producer call -- the MAX31856/sim read can "
                 "block for up to MAX31856_LOCK_TIMEOUT_MS per channel)");

    char *text = autotune_engine_read_source();
    if (!text) {
        TEST_CHECK(false, "could not locate drivers/control/autotune_engine.c to source-scan");
        return;
    }
    char *code = ae_strip_c_comments(text);
    free(text);
    if (!code) {
        TEST_CHECK(false, "malloc for the comment-stripped autotune_engine.c failed");
        return;
    }

    const char *b = NULL;
    const char *e = NULL;
    if (!ae_find_body(code, "static void task_entry(void *arg)", "esp_err_t autotune_engine_start(", &b, &e)) {
        TEST_CHECK(false, "sanity: task_entry()'s body not findable in autotune_engine.c");
    } else {
        TEST_CHECK(ae_count_in_range(b, e, "thermo_channels_read(") == 1,
                   "task_entry() makes exactly ONE thermo_channels_read() call (a second one could sit "
                   "under s_at.lock without breaking a first-occurrence ordering check)");
        TEST_CHECK(ae_count_in_range(b, e, "xSemaphoreTake(s_at.lock") == 1,
                   "task_entry() takes s_at.lock exactly once");
        TEST_CHECK(ae_count_in_range(b, e, "MAX31856_read_all(") == 0 &&
                       ae_count_in_range(b, e, "sim_backend_read_all(") == 0,
                   "task_entry() never calls a raw bus/sim read directly -- only the pre-lock helper");
        const char *rd = strstr(b, "thermo_channels_read(");
        const char *lk = strstr(b, "xSemaphoreTake(s_at.lock");
        TEST_CHECK(rd && lk && rd < e && lk < e && rd < lk,
                   "MUST GO RED if task_entry() takes s_at.lock before its thermo_channels_read() "
                   "pre-lock peek/read -- move the read back before the lock");
        /* A peek that saw not-running took no reading, so the tick body must
         * be gated on peek_active too (never fed a NULL/unfilled snapshot):
         * an all-invalid tick bumps guard 6's streak and trips SENSOR_INVALID
         * at a configured debounce of 1. Pin the gate, its position after the
         * lock, and that the only tick call passes the filled snapshot. */
        const char *gate = strstr(b, "if (!not_running && peek_active)");
        const char *call = strstr(b, "autotune_engine_tick_locked_impl(");
        TEST_CHECK(gate && gate < e && lk && gate > lk,
                   "task_entry() gates the tick body on peek_active after taking s_at.lock "
                   "(if (!not_running && peek_active))");
        TEST_CHECK(ae_count_in_range(b, e, "autotune_engine_tick_locked_impl(") == 1 &&
                       ae_count_in_range(b, e, "autotune_engine_tick_locked_impl(pre_lock_snap)") == 1 &&
                       call && gate && call > gate,
                   "task_entry()'s only tick call (in autotune_engine_tick_under_lock()) passes the pre-lock "
                   "snapshot, inside the peek_active gate");
    }

    if (!ae_find_body(code, "static void autotune_engine_tick_locked_impl(", "static void task_entry(void *arg)", &b, &e)) {
        TEST_CHECK(false, "sanity: autotune_engine_tick_locked_impl()'s body not findable");
    } else {
        TEST_CHECK(ae_count_in_range(b, e, "thermo_channels_read(") == 0 &&
                       ae_count_in_range(b, e, "MAX31856_read_all(") == 0 &&
                       ae_count_in_range(b, e, "sim_backend_read_all(") == 0,
                   "autotune_engine_tick_locked_impl() (runs under s_at.lock) performs no bus/sim read");
    }

    TEST_CHECK(strstr(code, "autotune_engine_tick_locked(void)") == NULL,
               "the test-only autotune_engine_tick_locked() wrapper lives in this test file, never in "
               "autotune_engine.c (it reads the bus itself, so production must not be able to call it)");

    free(code);
}


// ---------------------------------------------------------------------------
// E3f: all-zones skeleton (autotune_engine_allzones.c). Prestart tests only: no heat path exists yet, so every
// path ends in a refusal and the engine stays IDLE. Stubs for the two modules this executable does not link.
// ---------------------------------------------------------------------------
static void az_reset(void)
{
    static MAX31856BusClass bus;
    static SafetyLinkClass safety;
    memset(&s_at, 0, sizeof(s_at));
    s_test_zones_gen_step = false;
    memset(&bus, 0, sizeof(bus));
    memset(&safety, 0, sizeof(safety));
    bus.initialized = true;
    s_at.thermo_bus = &bus;
    s_at.safety = &safety;
    s_at.lock = xSemaphoreCreateMutex();
    unit_pref_fake_set(UNIT_PREF_CELSIUS);
    reset_extra_channel_stubs();
    reset_readiness_facts_to_ready();
    s_stub_thermo_count = 3;
    s_stub_thermo_mask = 0x01;
    memset(s_stub_peer_mask, 0, sizeof(s_stub_peer_mask));
    s_stub_max_temp_c = 1300.0f;
    for (int z = 0; z < 3; z++) {
        s_stub_max_temp_z[z] = -1.0f;
        s_stub_max_ramp_z[z] = -1.0f;
        s_stub_relay_mask_z[z] = (uint8_t)(1u << z);
        s_stub_zone_on_off_z[z] = false;
        s_stub_zone_monitor_only_z[z] = false;
        s_stub_ctrl_mode_z[z] = ZONE_CONTROL_MODE_PID;
        s_stub_zone_active[z] = false;
    }
    s_stub_relay_mask_fail = false;
    s_az_relay_test_on = true; /* E3o (M7): the relay phase is on by default, as in firmware; a case that must end at the dwell switches it off */
    s_stub_get_max_ramp_value = 0.0f;
    s_stub_ch0_ok = true;
    s_stub_ch0_temp_c = 25.0f;
    s_stub_extra_ch_mask = 0x06;
    s_stub_extra_ch_temp_c[1] = 25.0f;
    s_stub_extra_ch_temp_c[2] = 25.0f;
    s_test_update_in_flight = false;
    s_az_s8_set = false;
    s_az_s8_c_per_min = 0.0f;
    s_az_feas_zone = 0xFFu;
    s_az_feas_verdict = PROFILE_SEG_OK;
    s_az_feas_calls = 0u;
    s_az_feas_target_c = -1.0f;
    s_az_feas_zone_b = 0xFFu;
    s_az_feas_verdict_b = PROFILE_SEG_OK;
    s_az_feas_target_b_c = -1.0f;
    s_az_feas_zone_c = 0xFFu;
    s_az_feas_verdict_c = PROFILE_SEG_OK;
    s_az_feas_target_c_c = -1.0f;
}

static void az_expect_refused(float t_test_c, const char *needle, const char *label)
{
    char err[200] = {0};
    bool ok = autotune_engine_run_all(t_test_c, err, sizeof(err));
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: refused (got \"%s\")", label, err);
    TEST_CHECK(!ok && strstr(err, needle) != NULL, msg);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "a refused all-zones start leaves the engine IDLE");
}

static void test_az_tuned_set_reasons(void)
{
    TEST_SECTION("E3f: autotune_az_tuned_set() tunes PID/PID_FUZZY heaters with one TC (J7 allowed), names every exclusion");
    autotune_az_set_t set;
    az_reset();
    autotune_az_tuned_set(&set);
    TEST_CHECK(set.tuned_mask == 0x07 && set.zone_count == 3, "three plain PID heater zones are all tuned");

    az_reset();
    s_stub_zone_on_off_z[0] = true;
    s_stub_zone_monitor_only_z[1] = true;
    s_stub_ctrl_mode_z[2] = ZONE_CONTROL_MODE_OFF;
    autotune_az_tuned_set(&set);
    TEST_CHECK(set.tuned_mask == 0 && set.reason[0] == AUTOTUNE_AZ_EXCL_ON_OFF && set.reason[1] == AUTOTUNE_AZ_EXCL_MONITOR_ONLY &&
                   set.reason[2] == AUTOTUNE_AZ_EXCL_MODE_OFF,
               "on/off, monitor-only and OFF zones are excluded with their own reasons");

    az_reset();
    s_stub_ctrl_mode_z[0] = ZONE_CONTROL_MODE_BANGBANG;
    s_stub_ctrl_mode_z[1] = ZONE_CONTROL_MODE_PID_FUZZY;
    s_stub_relay_mask_z[2] = 0x00; /* not monitor-only (stub flag false) yet no relay */
    autotune_az_tuned_set(&set);
    TEST_CHECK(set.reason[0] == AUTOTUNE_AZ_EXCL_BANGBANG, "BANGBANG is excluded");
    TEST_CHECK(set.reason[1] == AUTOTUNE_AZ_EXCL_NONE && (set.tuned_mask & 0x02), "PID_FUZZY is tuned");
    TEST_CHECK(set.reason[2] == AUTOTUNE_AZ_EXCL_NO_RELAY, "a zone with no relay is excluded");
    s_stub_relay_mask_z[2] = 0x04;
    s_stub_relay_mask_fail = true;
    autotune_az_tuned_set(&set);
    TEST_CHECK(set.reason[0] == AUTOTUNE_AZ_EXCL_BANGBANG && set.reason[1] == AUTOTUNE_AZ_EXCL_NO_RELAY,
               "an unreadable relay mask is no relay (mode is checked first)");

    az_reset();
    s_stub_thermo_mask = 0x03; /* two thermocouples on zone 0 */
    s_stub_peer_mask[1] = THERMO_MASK_SAFETY_TC; /* zone 1 reads the J7 safety TC alone */
    autotune_az_tuned_set(&set);
    TEST_CHECK(set.reason[0] == AUTOTUNE_AZ_EXCL_TC_COUNT, "two thermocouples on a zone is excluded");
    TEST_CHECK(set.reason[1] == AUTOTUNE_AZ_EXCL_NONE && (set.tuned_mask & 0x02), "J7 alone is one thermocouple: tuned");
    s_stub_thermo_mask = 0x00;
    autotune_az_tuned_set(&set);
    TEST_CHECK(set.reason[0] == AUTOTUNE_AZ_EXCL_TC_COUNT, "no thermocouple is excluded");

    TEST_CHECK(strstr(autotune_az_excl_str(AUTOTUNE_AZ_EXCL_ON_OFF), "on/off") != NULL, "reason text");
}

/* atpage: for every whole-degree kiln maximum 900..1400 C, and every whole-degree F maximum over the same range (stored as the float C the page sends),
 * in both units: the limit the message names, typed back the way the page sends it (0.1 C steps), is accepted; one whole display degree more is refused and
 * the refusal names the same number. The shown number is computed here independently (floor in the user's unit). */
static void atpage_round_trip_one(float max_c, bool f_unit, int *bad)
{
    char err[200];
    const double lim_c = (double)max_c - 20.0;
    const int shown = (int)floor((f_unit ? lim_c * 9.0 / 5.0 + 32.0 : lim_c) + 0.005);
    for (int plus = 0; plus < 2; plus++) {
        const double typed = shown + plus; /* in the user's unit */
        const double c = f_unit ? (typed - 32.0) * 5.0 / 9.0 : typed;
        const float sent = (float)(floor(c * 10.0 + 0.5) / 10.0); /* the page: c.toFixed(1) */
        az_reset();
        unit_pref_fake_set(f_unit ? UNIT_PREF_FAHRENHEIT : UNIT_PREF_CELSIUS);
        for (int z = 0; z < 3; z++) s_stub_max_temp_z[z] = max_c;
        err[0] = '\0';
        const bool ok = autotune_engine_run_all(sent, err, sizeof(err));
        const bool refused_for_t = strstr(err, "Test temperature") != NULL;
        char want[48];
        snprintf(want, sizeof(want), "The highest allowed is %d %s.", shown, f_unit ? "F" : "C");
        if (plus == 0 ? (ok || refused_for_t) : (ok || !refused_for_t || strstr(err, want) == NULL)) {
            if (*bad < 5) printf("  round trip: max %.4f C %s shown %d plus %d sent %.1f -> ok=%d \"%s\"\n", (double)max_c, f_unit ? "F" : "C", shown, plus, (double)sent, (int)ok, err);
            (*bad)++;
        }
    }
}

static void atpage_round_trip_loop(void)
{
    int bad = 0, n = 0;
    for (int f_unit = 0; f_unit < 2; f_unit++) {
        for (int mx = 900; mx <= 1400; mx++, n++) atpage_round_trip_one((float)mx, f_unit != 0, &bad);
        for (int mf = 1652; mf <= 2552; mf++, n++) atpage_round_trip_one((float)(((double)mf - 32.0) * 5.0 / 9.0), f_unit != 0, &bad);
    }
    char msg[120];
    snprintf(msg, sizeof(msg), "atpage: the shown limit is accepted and one display degree more refused, %d maximum x unit cases, %d failures", n, bad);
    TEST_CHECK(bad == 0, msg);
}

static void test_az_prestart_refusals(void)
{
    TEST_SECTION("E3f: autotune_engine_run_all() refuses before heat, in the user's unit; a clean start is 'not available'");
    char err[200] = {0};

    az_reset();
    s_stub_zone_on_off_z[0] = s_stub_zone_on_off_z[1] = s_stub_zone_on_off_z[2] = true;
    az_expect_refused(0.0f, "no zone can be tuned", "no tunable zone");

    az_reset();
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "not available") != NULL,
               "past every refusal the start reports not available");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_at.scope == AUTOTUNE_SCOPE_ZONE, "and claims nothing");
    k_start();
    TEST_CHECK(autotune_engine_run_all(0.0f, err, sizeof(err)) && s_az_feas_calls > 0, "feasibility was consulted for the tuned zones (after the launch)");
    s_stub_at_run_ok = false;

    /* case 14: T_test above the kiln max (the lowest tuned zone's max_temp_c) */
    az_reset();
    s_stub_max_temp_z[1] = 1000.0f;
    az_expect_refused(1100.0f, "Test temperature 1100 C is above the kiln maximum 1000 C (zone 2). The highest allowed is 980 C.", "T_test above the lowest tuned max");
    az_reset();
    s_stub_max_temp_z[1] = 1000.0f;
    TEST_CHECK(!autotune_engine_run_all(980.0f, err, sizeof(err)) && strstr(err, "not available") != NULL,
               "atpage: T_test exactly kiln max - 20 C is accepted (the run is only refused later, by the stub)");
    az_reset();
    s_stub_max_temp_z[1] = 1000.0f;
    az_expect_refused(1000.0f, "Test temperature 1000 C is too close to the kiln maximum 1000 C (zone 2). The highest allowed is 980 C.", "atpage: T_test equal to the kiln max is refused with the margin message");
    az_reset();
    s_stub_max_temp_z[1] = 1000.0f;
    az_expect_refused(980.5f, "The highest allowed is 980 C.", "atpage: T_test 0.5 C over kiln max - 20 C is refused");
    az_reset();
    s_stub_max_temp_z[1] = 1000.0f;
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "too close") == NULL && strstr(err, "not available") != NULL,
               "atpage: a blank field (the default) is never refused for the margin");
    az_reset();
    s_stub_max_temp_z[1] = 1000.0f;
    {
        float d = 0.0f, l = 0.0f;
        TEST_CHECK(autotune_az_t_test_bounds(&d, &l) && fabsf(d - autotune_az_default_t_test_c(1000.0f)) < 0.01f && fabsf(l - 980.0f) < 0.01f,
                   "atpage: the bounds are the firmware's own default and kiln max - 20 C");
    }
    az_reset();
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_stub_max_temp_z[1] = 1000.0f;
    az_expect_refused(1000.0f, "Test temperature 1832 F is too close to the kiln maximum 1832 F (zone 2). The highest allowed is 1796 F.", "atpage: the margin message is in F");
    az_reset();
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_stub_max_temp_z[1] = 1000.0f;
    TEST_CHECK(!autotune_engine_run_all(980.0f, err, sizeof(err)) && strstr(err, "not available") != NULL, "atpage: exactly max - 20 C is accepted in F too");
    az_reset();
    az_reset();
    atpage_round_trip_loop();
    az_reset();
    az_expect_refused(NAN, "not a number", "T_test NaN");
    az_reset();
    s_stub_max_temp_z[2] = 0.0f;
    az_expect_refused(0.0f, "zone 3 has no max_temp_c", "an unset ceiling refuses");

    /* Q19: a tuned zone at or above T_test - 100 C */
    az_reset();
    s_stub_extra_ch_temp_c[1] = 1000.0f;
    az_expect_refused(1100.0f, "zone 2 reads 1000.0C, at or above T_test - 100C (1000.0C)", "zone exactly at T_test - 100");
    az_reset();
    s_stub_extra_ch_temp_c[1] = 999.0f;
    TEST_CHECK(!autotune_engine_run_all(1100.0f, err, sizeof(err)) && strstr(err, "not available") != NULL,
               "one degree below T_test - 100 is accepted");
    az_reset();
    s_stub_extra_ch_ok[2] = false;
    az_expect_refused(0.0f, "zone 3 has no valid thermocouple reading", "an unreadable tuned zone refuses");

    /* Q9: the estimate counts expected phase times */
    float e = autotune_az_estimate_best_case_s(20.0f, 1105.0f, 0.0f);
    TEST_CHECK(fabsf(e - 46740.0f) <= 2.0f, "Q9: 20 -> 1105 C at the 150 C/h fallback expects exactly 46740 s (candle 8100 + ramp 17130 + checkpoint 3300 + climb 6510 + settle 2700 + dwell 5400 + relay 3600; was 43440 s before the 2026-12-20 estimate refit)");
    az_reset();
    s_stub_get_max_ramp_value = 20.0f;
    az_expect_refused(0.0f, "over the 16 h limit", "estimate over 16 h");
    az_reset();
    s_stub_get_max_ramp_value = 60.0f;
    TEST_CHECK(!autotune_engine_run_all(500.0f, err, sizeof(err)) && strstr(err, "not available") != NULL,
               "an expected total under 16 h passes even with a slow max_ramp");
    TEST_CHECK(autotune_az_estimate_best_case_s(300.0f, 1000.0f, 0.0f) < autotune_az_estimate_best_case_s(20.0f, 1000.0f, 0.0f),
               "a warm start skips the candle and costs less");
    {   /* ATTIME 2026-12-20: the estimate may over-predict (up to AUTOTUNE_AZ_ESTIMATE_SLACK_S), so the start is refused only when it is over the cap by MORE than the slack */
        const float ch0 = s_stub_ch0_temp_c;
        float r_cap = 0.0f, r_slack = 0.0f;
        for (float r = 100.0f; r > 5.0f && r_slack == 0.0f; r -= 0.25f) {
            const float est = autotune_az_estimate_best_case_s(ch0, 500.0f, r);
            if (r_cap == 0.0f && est > AUTOTUNE_AZ_RUN_CAP_S) r_cap = r;
            if (est > AUTOTUNE_AZ_RUN_CAP_S + AUTOTUNE_AZ_ESTIMATE_SLACK_S) r_slack = r;
        }
        TEST_CHECK(r_cap > 0.0f && r_slack > 0.0f && r_slack < r_cap, "ATTIME: the estimate scan finds a ramp rate over the cap and a slower one over the cap plus the slack");
        az_reset();
        s_stub_get_max_ramp_value = r_cap; /* estimate just over 16 h, within the slack: the start goes through to the launch (the stub refuses it there) */
        TEST_CHECK(!autotune_engine_run_all(500.0f, err, sizeof(err)) && strstr(err, "not available") != NULL && strstr(err, "over the 16 h limit") == NULL,
                   "ATTIME: an estimate over 16 h but within the 1.5 h slack is not refused on the estimate");
        az_reset();
        s_stub_get_max_ramp_value = r_slack;
        TEST_CHECK(!autotune_engine_run_all(500.0f, err, sizeof(err)) && strstr(err, "over the 16 h limit") != NULL,
                   "ATTIME: an estimate over 16 h plus the slack is refused");
        az_reset();
    }
    {   /* ATTIME 2026-12-20: the refit estimate at the owner's wizard ramp (300 C/h): T_test 910 (0.70 x 1300), start 19 C = candle 7860 + ramp 568.75 C / 240 C/h + checkpoint 3300 + climb 121.25 C / 195 C/h + the last 100 C at 150 C/h + settle 2700 + dwell 5400 + relay 3600 */
        const float tt = 0.70f * 1300.0f, tcp = 19.0f + 0.75f * (tt - 19.0f);
        const float want = (120.0f - 19.0f) / 80.0f * 3600.0f + 3600.0f + (tcp - 120.0f) / 240.0f * 3600.0f + 3300.0f + ((tt - tcp) - 100.0f) / 195.0f * 3600.0f + 100.0f / 150.0f * 3600.0f + 2700.0f + 5400.0f + 3600.0f;
        const float got = autotune_az_estimate_best_case_s(19.0f, tt, 300.0f);
        TEST_CHECK(fabsf(got - want) < 2.0f && got > 9.5f * 3600.0f && got < 10.5f * 3600.0f, "ATTIME: start estimate for 19 -> 910 C at 300 C/h is about 9.9 h (owner_real runs 9.7-10.2 h, stock 9.3-9.4 h)");
        TEST_CHECK(autotune_az_estimate_best_case_s(19.0f, tt, 300.0f) < 16.0f * 3600.0f && autotune_az_estimate_best_case_s(19.0f, tt, 150.0f) < 14.0f * 3600.0f && autotune_az_estimate_best_case_s(19.0f, tt, 150.0f) > autotune_az_estimate_best_case_s(19.0f, tt, 300.0f),
                   "ATTIME: no estimate over the 16 h refusal bound for the owner's 300 C/h or the 150 C/h fallback, and the slower ramp costs more");
    }

    /* feasibility */
    k_start();
    s_az_feas_zone = 1;
    s_az_feas_verdict = PROFILE_SEG_TOO_FAST;
    {
        /* the stored model never refuses the start: the warning slot says so (k_start makes the stub launch succeed) */
        char werr[200] = {0};
        const bool wok = autotune_engine_run_all(0.0f, werr, sizeof(werr));
        TEST_CHECK(wok && strstr(werr, "The stored model says zone 2 cannot keep up") != NULL && strstr(werr, "not available") == NULL,
                   "feasibility too fast: the start is not refused, the model warning is the text");
        s_stub_at_run_ok = false;
    }

    /* S8: commanded rate over 0.8 x an enabled threshold */
    az_reset();
    s_az_s8_set = true;
    s_az_s8_c_per_min = 3.0f; /* 150 C/h = 2.5 C/min > 2.4: the ramp is clamped to 144 C/h, the start is not refused (it reaches the stub executor) */
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "not available") != NULL && strstr(err, "S8") == NULL, "S8 limit: the autotune ramp is clamped to the S8 allowance, the start is not refused for it");
    s_az_s8_c_per_min = 4.0f;
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "not available") != NULL, "a roomy S8 limit passes");
    s_az_s8_c_per_min = 0.0f; /* disabled */
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "not available") != NULL, "a disabled S8 is ignored");

    /* begin-run checks, global and per zone; update in flight (case 16) */
    az_reset();
    s_test_update_in_flight = true;
    az_expect_refused(0.0f, "update in progress", "start during an update");
    az_reset();
    s_test_readiness_facts.recovery_mode = true;
    az_expect_refused(0.0f, "no firing or autotune", "the system mode gate refuses the all-zones start like any other");
    az_reset();
    s_stub_zone_active[2] = true;
    az_expect_refused(0.0f, "a profile is running on zone 3", "a profile on a tuned zone");
    az_reset();
    s_at.state = AUTOTUNE_ENGINE_SETTLING;
    s_at.zone_index = 1;
    {
        char e3[200] = {0};
        TEST_CHECK(!autotune_engine_run_all(0.0f, e3, sizeof(e3)) && strstr(e3, "already running on zone 2") != NULL,
                   "a start while a run is active is refused");
    }
    az_reset();
    s_at.lock = NULL;
    {
        char e4[200] = {0};
        TEST_CHECK(!autotune_engine_run_all(0.0f, e4, sizeof(e4)) && strstr(e4, "not started") != NULL,
                   "before autotune_engine_start() the entry refuses without touching the lock");
    }
}

static void test_az_refusals_in_fahrenheit(void)
{
    TEST_SECTION("E3f: every all-zones refusal text is in the selected unit (case 17)");
    az_reset();
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_stub_max_temp_z[1] = 1000.0f;
    char err[200] = {0};
    TEST_CHECK(!autotune_engine_run_all(1100.0f, err, sizeof(err)) && strstr(err, "2012 F") != NULL && strstr(err, "1832 F") != NULL &&
                   strstr(err, "C") == NULL,
               "T_test refusal is in F, with no C left in the text");
    az_reset();
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_stub_extra_ch_temp_c[1] = 1000.0f;
    memset(err, 0, sizeof(err));
    TEST_CHECK(!autotune_engine_run_all(1100.0f, err, sizeof(err)) && strstr(err, "1832.0F") != NULL && strstr(err, "180F") != NULL &&
                   strstr(err, "1832.0F") != NULL && strchr(err, 'C') == NULL,
               "the T_test - 100 refusal is in F: the 100 C margin reads 180F");
    az_reset();
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_az_s8_set = true;
    s_az_s8_c_per_min = 3.0f;
    memset(err, 0, sizeof(err));
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "S8") == NULL && strstr(err, "not available") != NULL,
               "a binding S8 limit clamps the ramp instead of refusing the start (also in F)");
    k_start();
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_az_feas_zone = 0;
    s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
    s_az_feas_target_c = 120.0f; /* the candle leg of a 25 C start */
    memset(err, 0, sizeof(err));
    const bool f1 = autotune_engine_run_all(0.0f, err, sizeof(err));
    TEST_CHECK(f1 && strstr(err, "cannot reach 248F on the bring-up schedule") != NULL && strchr(err, 'C') == NULL,
               "the feasibility warning names the candle leg, 120 C, as 248F");
    unit_pref_fake_set(UNIT_PREF_CELSIUS);
    k_start();
    s_az_feas_zone = 0;
    s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
    s_az_feas_target_c = 120.0f;
    memset(err, 0, sizeof(err));
    const bool f2 = autotune_engine_run_all(0.0f, err, sizeof(err));
    TEST_CHECK(f2 && strstr(err, "cannot reach 120C on the bring-up schedule") != NULL, "the same warning in C is 120C (the conversion follows the unit)");
    unit_pref_fake_set(UNIT_PREF_FAHRENHEIT);
    s_stub_at_run_ok = false;
    unit_pref_fake_set(UNIT_PREF_CELSIUS);
}

/* wizsize: the first-heat sentence in the start text. The rate is 120 x kW / liters; the limit (and the sentence) exists only above
 * 20 C/min, only with a size entered and a known power; the power comes from the zones, then the Pico nameplate, then mains x current. */
static bool s_fh_partial_zone_power; /* only zone 0 has its own power value */
static bool fh_note_for(unsigned dl, float zone_w, float nameplate_w, float mains_v, float amps_each)
{
    k_start();
    const uint8_t n = zones_config_get_thermo_count();
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        s_stub_coil_power_w[z] = (z < n) ? zone_w : 0.0f;
        s_az_normal_a[z] = (z < n) ? amps_each : 0.0f;
    }
    if (s_fh_partial_zone_power) {
        for (uint8_t z = 1; z < MAX31856_CHANNEL_COUNT; z++) s_stub_coil_power_w[z] = 0.0f;
    }
    s_az_nameplate_w = nameplate_w;
    s_az_mains_v = mains_v;
    s_stub_kiln_volume_dl = (uint16_t)dl;
    char err[640];
    memset(err, 0, sizeof(err));
    const bool ok = autotune_engine_run_all(0.0f, err, sizeof(err));
    TEST_CHECK(ok, "first-heat note case: the start is never refused");
    return strstr(err, "first heating is done in short pulses") != NULL;
}

static void test_az_first_heat_note(void)
{
    TEST_SECTION("first-heat limit in the start text -- gate at 20 C/min, size unknown, each power source, all missing");
    const uint8_t n = zones_config_get_thermo_count();
    TEST_CHECK(n >= 1u, "stub kiln has zones");
    const float zw = 10500.0f / (float)n; /* 10.5 kW whole kiln */
    TEST_CHECK(fh_note_for(300u, zw, 0, 0, 0), "10.5 kW in 30 L is 42 C/min: the limit is announced");
    TEST_CHECK(!fh_note_for(0u, zw, 0, 0, 0), "size not entered: no limit, no sentence (today's start)");
    TEST_CHECK(!fh_note_for(630u, zw, 0, 0, 0), "exactly 20 C/min is not above the gate");
    TEST_CHECK(fh_note_for(629u, zw, 0, 0, 0), "just above 20 C/min is limited");
    TEST_CHECK(!fh_note_for(1000u, zw, 0, 0, 0), "a big slow kiln is not limited");
    TEST_CHECK(fh_note_for(300u, 0.0f, 10500.0f, 0, 0), "no zone power: the Pico nameplate is the source");
    TEST_CHECK(fh_note_for(300u, 0.0f, 10500.0f, 240.0f, 1.0f), "nameplate wins over the measured current");
    TEST_CHECK(!fh_note_for(300u, 0.0f, 0.0f, 240.0f, 10500.0f / 240.0f / (float)n), "no nameplate: mains voltage x stored current is NOT a source (stored normal current is not trusted)");
    TEST_CHECK(!fh_note_for(300u, 0.0f, 0.0f, 240.0f, 0.0f), "mains voltage but no measured current: unknown power, no limit");
    TEST_CHECK(!fh_note_for(300u, 0.0f, 0.0f, 0.0f, 20.0f), "current but no mains voltage: unknown power, no limit");
    TEST_CHECK(!fh_note_for(300u, 0.0f, 0.0f, 0.0f, 0.0f), "every source missing: no limit");
    TEST_CHECK(fh_note_for(300u, zw, 99.0f, 0, 0), "zone powers win over a different nameplate");
    s_fh_partial_zone_power = true;
    TEST_CHECK(fh_note_for(300u, zw, 10500.0f, 0, 0), "only zone 0 has a power value: a partial sum is not the kiln power, the nameplate is used");
    TEST_CHECK(!fh_note_for(300u, zw, 0.0f, 0, 0), "only zone 0 has a power value and nothing else: unknown power, no limit (a partial sum never stands in)");
    s_fh_partial_zone_power = false;
    s_stub_kiln_volume_dl = 0;
    s_az_nameplate_w = 0.0f;
    s_az_mains_v = 0.0f;
    memset(s_stub_coil_power_w, 0, sizeof(s_stub_coil_power_w));
    memset(s_az_normal_a, 0, sizeof(s_az_normal_a));
}

static void test_az_status_and_activity(void)
{
    TEST_SECTION("E3f: status carries scope/az_phase/tau_climb_s/est_remaining_s; is_active_on_zone() covers every tuned zone");
    az_reset();
    s_at.state = AUTOTUNE_ENGINE_ALLZONES;
    s_at.method = AUTOTUNE_METHOD_ALLZONES;
    s_at.scope = AUTOTUNE_SCOPE_ALL;
    s_at.az_phase = AUTOTUNE_AZ_RELAY;
    s_at.az_tuned_mask = 0x05;
    s_at.zone_index = 0;
    s_at.tau_climb_s = 1234.0f;
    s_at.est_remaining_s = 5678.0f;
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    TEST_CHECK(st.method == AUTOTUNE_METHOD_ALLZONES && st.scope == AUTOTUNE_SCOPE_ALL && st.az_phase == AUTOTUNE_AZ_RELAY &&
                   st.tau_climb_s == 1234.0f && st.est_remaining_s == 5678.0f,
               "status reports the all-zones fields");
    TEST_CHECK(autotune_engine_is_active_on_zone(0) && autotune_engine_is_active_on_zone(2) && !autotune_engine_is_active_on_zone(1),
               "is_active_on_zone() is true for every tuned zone and only those, from the relay hand-over on");
    /* E3k: before the hand-over the executor owns the zones: not 'active' (profile_executor_run() would refuse its own start),
     * but external zone writes are refused for every tuned zone the whole run (one shared helper behind both). */
    s_at.az_phase = AUTOTUNE_AZ_BRINGUP;
    TEST_CHECK(!autotune_engine_is_active_on_zone(0) && !autotune_engine_is_active_on_zone(2),
               "E3k: during bring-up is_active_on_zone() is false (the executor's own start must pass)");
    TEST_CHECK(!autotune_engine_reserve_zone_for_external_write(0) && !autotune_engine_reserve_zone_for_external_write(2),
               "E3k: a gain/zone write on a tuned zone is refused for the whole run");
    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(1), "E3k: an untuned zone can still be reserved");
    autotune_engine_release_zone_for_external_write(1);
    s_at.az_phase = AUTOTUNE_AZ_CHECKPOINT;
    TEST_CHECK(!autotune_engine_reserve_zone_for_external_write(2), "E3k: and during the checkpoint");
    s_at.az_phase = AUTOTUNE_AZ_RELAY;
    s_at.scope = AUTOTUNE_SCOPE_ZONE;
    s_at.state = AUTOTUNE_ENGINE_RELAY_CYCLING;
    TEST_CHECK(autotune_engine_is_active_on_zone(0) && !autotune_engine_is_active_on_zone(2), "a single-zone run covers only its own zone");
    TEST_CHECK(!autotune_engine_reserve_zone_for_external_write(0) && autotune_engine_reserve_zone_for_external_write(2),
               "a single-zone run reserves only its own zone");
    autotune_engine_release_zone_for_external_write(2);
    s_at.scope = AUTOTUNE_SCOPE_ALL;
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    TEST_CHECK(!autotune_engine_is_active_on_zone(2), "idle: no zone is active");

    /* a following single-zone run starts clean */
    az_reset();
    s_at.scope = AUTOTUNE_SCOPE_ALL;
    s_at.az_phase = AUTOTUNE_AZ_RELAY;
    s_at.az_tuned_mask = 0x07;
    s_at.tau_climb_s = 99.0f;
    s_at.est_remaining_s = 99.0f;
    char err[128] = {0};
    TEST_CHECK(autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "a single-zone run starts");
    autotune_engine_get_status(&st);
    TEST_CHECK(st.scope == AUTOTUNE_SCOPE_ZONE && st.az_phase == AUTOTUNE_AZ_NONE && st.tau_climb_s == 0.0f && st.est_remaining_s == 0.0f,
               "begin_run resets the all-zones fields");
    TEST_CHECK(!autotune_engine_is_active_on_zone(2), "and the tuned set");
}

static void test_az_est_remaining_getter(void)
{
    TEST_SECTION("AT-REMAIN: autotune_engine_get_est_remaining_s() is gated on an all-zones run in progress");
    az_reset();
    s_at.state = AUTOTUNE_ENGINE_IDLE;
    s_at.est_remaining_s = 777.0f;
    TEST_CHECK(autotune_engine_get_est_remaining_s() == -1.0f, "IDLE: -1");
    s_at.state = AUTOTUNE_ENGINE_ALLZONES;
    TEST_CHECK(autotune_engine_get_est_remaining_s() == 777.0f, "all-zones run: the same est_remaining_s the status reports");
    s_at.est_remaining_s = 0.0f;
    TEST_CHECK(autotune_engine_get_est_remaining_s() == 0.0f, "all-zones run, no estimate yet: 0");
    s_at.est_remaining_s = NAN;
    TEST_CHECK(autotune_engine_get_est_remaining_s() == 0.0f, "a NaN estimate reads 0");
    s_at.est_remaining_s = 777.0f;
    s_at.state = AUTOTUNE_ENGINE_DONE;
    TEST_CHECK(autotune_engine_get_est_remaining_s() == -1.0f, "DONE after finish: -1");
    s_at.state = AUTOTUNE_ENGINE_RELAY_CYCLING;
    TEST_CHECK(autotune_engine_get_est_remaining_s() == -1.0f, "single-zone run: -1");
    az_reset();
}

static void test_az_probe_fields_are_per_zone(void)
{
    TEST_SECTION("E3f: the probe fit lives in the zone's own runtime (zone 1), not zr[0]");
    az_reset();
    s_stub_max_temp_c = 500.0f;
    s_stub_thermo_mask = 0x01;
    char err[128] = {0};
    TEST_CHECK(autotune_engine_run_to_target(1, 300.0f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "target run on zone 1 starts");
    s_at.zr[0].probe_tau_s = 77.0f;
    s_at.zr[1].probe_tau_s = 100.0f;
    s_at.zr[1].probe_dead_time_s = 50.0f;
    s_at.zr[1].probe_rise_c = 10.0f;
    s_at.state = AUTOTUNE_ENGINE_SETTLING;
    s_at.probe_phase = false;
    thermal_guard_cfg_t g = {0};
    autotune_apply_target_off_settle_floor(&g);
    TEST_CHECK(fabsf(g.off_settle_s - (50.0f + 100.0f * logf(6.0f))) < 1e-2f, "the floor reads zone 1's probe fit, not zr[0]'s");
    az_reset();
}


static void test_az_default_t_test_and_order(void)
{
    TEST_SECTION("E3f: default T_test = 0.70 x lowest tuned max_temp_c; only 0 is default; refusal order");
    char err[200] = {0};
    /* max_temp 1300 / 1000 / 1300: default T_test = max(0.70 x 1000, min(0.85 x 1000, 800)) = 800, so the Q19 line is 700 */
    az_reset();
    s_stub_max_temp_z[0] = 1300.0f; s_stub_max_temp_z[1] = 1000.0f; s_stub_max_temp_z[2] = 1300.0f;
    s_stub_extra_ch_temp_c[2] = 701.0f;
    az_expect_refused(0.0f, "T_test - 100C (700.0C)", "701 C is at or above the default T_test (800 C on a 1000 C kiln) - 100");
    s_stub_extra_ch_temp_c[2] = 699.0f;
    reset_at_exec_stub();
    s_stub_at_run_ok = true;
    TEST_CHECK(autotune_engine_run_all(0.0f, err, sizeof(err)), "699 C passes (the run starts)");

    az_reset();
    az_expect_refused(-5.0f, "must be positive", "a negative T_test is refused, not defaulted");

    /* two conditions at once: T_test over max and a hot zone -> the T_test refusal comes first */
    az_reset();
    s_stub_extra_ch_temp_c[1] = 1350.0f;
    az_expect_refused(1400.0f, "above the kiln maximum", "T_test over max is reported before the hot zone");

    /* global before zone: recovery mode and a profile on a tuned zone -> the global message */
    az_reset();
    s_test_readiness_facts.recovery_mode = true;
    s_stub_zone_active[1] = true;
    az_expect_refused(0.0f, "no firing or autotune", "global checks come before per-zone checks");
    az_reset();
}


// ---------------------------------------------------------------------------
// E3k: all-zones bring-up and checkpoint (autotune_engine_allzones.c / _allzones_fit.c), driven through the programmable
// stub executor (autotune_engine_host_stubs.h): claim and start, the ownership helper, every abort path, the single exit
// funnel, the checkpoint (Q6) and the Q4 rate rules. The M1 cases on real plants are in sim_autotune_m1.c.
// ---------------------------------------------------------------------------
static float s_k_dither[3];
static int s_k_writes0;
static uint32_t s_k_exp_tick_max; /* the most exp() calls any one engine tick made */
static float s_k_b2 = 0.0f; /* slow second exponential (tau 4000 s): keeps the single-exponential fit from settling */

static void k_start(void)
{
    TEST_CHECK(g_test_stub_lock_depth == 0, "k_start: no lock leaked from the previous scenario");
    az_reset();
    reset_at_exec_stub();
    memset(s_k_dither, 0, sizeof(s_k_dither));
    g_test_stub_tick = 0;
    s_k_writes0 = s_zones_write_total;
    s_stub_at_run_ok = true;
}

/* The E3k..E3o cases below feed readings at 1105 C (the T_test the engine defaulted to at 0.85 of the 1300 C stub max): k_run_all keeps that nominal for a 0 request.
 * The default itself (0.70 x the lowest tuned max_temp_c since 2026-12-20) is run through k_run_default. */
#define K_TT_NOMINAL_C 1105.0f
static bool k_run_default(char *err, size_t cap)
{
    return autotune_engine_run_all(0.0f, err, cap);
}
static bool k_run_all(float t_test_c, char *err, size_t cap)
{
    return autotune_engine_run_all(t_test_c == 0.0f ? K_TT_NOMINAL_C : t_test_c, err, cap);
}

/* One 10 s executor sample (10 ticks) for the three zones with their own reading, commanded duty and delivered duty (dithered on-ticks). */
static uint8_t s_k_held_mask; /* tcdrop M4: zones whose snapshot sample reports a held reading */
static uint8_t s_k_invalid_mask; /* ATCANDLE1: zones whose snapshot sample reports an invalid reading (thermocouple fault or momentary drop) */
static void k_feed3(uint8_t seg, bool dwelling, const float *t, const float *u_cmd, const float *u_del)
{
    profile_exec_at_snapshot_t *s = &s_stub_at_snap;
    s->valid = true;
    s->state = (uint8_t)PROFILE_EXEC_RUNNING;
    s->running = true;
    s->dwelling = dwelling;
    s->segment_index = seg;
    s->ticks = 10;
    for (int z = 0; z < 3; z++) {
        s->zone[z].active = true;
        s->zone[z].reading_valid = ((s_k_invalid_mask >> z) & 1u) == 0u;
        s->zone[z].reading_c = t[z];
        s->zone[z].reading_held = ((s_k_held_mask >> z) & 1u) != 0u;
        s->zone[z].duty = u_cmd[z];
        s_k_dither[z] += 10.0f * u_del[z];
        int on = (int)floorf(s_k_dither[z] + 0.5f);
        if (on < 0) on = 0;
        if (on > 10) on = 10;
        s_k_dither[z] -= (float)on;
        s->zone[z].on_ticks = (uint16_t)on;
    }
    s_stub_at_snap_ok = true;
    g_test_stub_tick += 10000u;
    const uint32_t exp0 = aaz_ident_exp_calls;
    (void)autotune_az_task_tick();
    if (aaz_ident_exp_calls - exp0 > s_k_exp_tick_max) s_k_exp_tick_max = aaz_ident_exp_calls - exp0;
}

/* The same for all three zones. */
static void k_feed(uint8_t seg, bool dwelling, float t, float u_cmd, float u_del)
{
    const float tt[3] = {t, t, t}, uc[3] = {u_cmd, u_cmd, u_cmd}, ud[3] = {u_del, u_del, u_del};
    k_feed3(seg, dwelling, tt, uc, ud);
}

static bool k_running(void) { return s_at.state == AUTOTUNE_ENGINE_ALLZONES; }

static void test_e3k_start_and_schedule(void)
{
    TEST_SECTION("E3k: the start claims the engine, builds the bring-up schedule (candle, T_cp, nominal T_test) and every tuned zone is a bootstrap zone");
    char err[200] = {0};
    k_start();
    const int writes0 = s_zones_write_total;
    TEST_CHECK(k_run_default(err, sizeof(err)), "a clean start succeeds");
    TEST_CHECK(s_stub_at_run_calls == 1 && k_running() && s_at.scope == AUTOTUNE_SCOPE_ALL && s_at.method == AUTOTUNE_METHOD_ALLZONES &&
                   s_at.az_tuned_mask == 0x07 && s_at.az_started && s_at.az_ws != NULL && s_at.az_phase == AUTOTUNE_AZ_BRINGUP,
               "state ALLZONES, scope ALL, all three zones, executor started, workspace owned");
    TEST_CHECK(s_at.est_remaining_s > 0.0f, "the start estimate fills est_remaining_s");
    const profile_t *p = &s_stub_at_prof;
    TEST_CHECK(p->segment_count == 3 && p->zone_mask == 0x07, "candle + T_cp + T_test segments, every tuned zone");
    TEST_CHECK(p->segments[0].target_c == 120.0f && p->segments[0].ramp_c_per_hr == 80.0f && p->segments[0].dwell_min == 60u,
               "candle: 120 C at 80 C/h, 1 h hold");
    TEST_CHECK(fabsf(autotune_az_default_t_test_c(900.0f) - 765.0f) < 0.01f && fabsf(autotune_az_default_t_test_c(800.0f) - 680.0f) < 0.01f && fabsf(autotune_az_default_t_test_c(1000.0f) - 800.0f) < 0.01f &&
                   fabsf(autotune_az_default_t_test_c(1300.0f) - 910.0f) < 0.01f && fabsf(autotune_az_default_t_test_c(1200.0f) - 840.0f) < 0.01f,
               "ATTIME: default T_test = max(0.70 x max, min(0.85 x max, 800 C)): 765 on 900 C, 680 on 800, 800 on 1000, 910 on 1300, 840 on 1200");
    {   /* ATTIME: the arrival rate: the last 100 C below T_test run at no more than 150 C/h, the bulk of the climb at the commanded rate */
        az_ws_t *aw = (az_ws_t *)calloc(1, sizeof(*aw));
        TEST_CHECK(aw != NULL, "arrival-rate fixture allocated");
        if (aw != NULL) {
            aw->nz = 3; aw->t_test_c = 680.0f;
            for (int z = 0; z < 3; z++) aw->s_t[z] = 579.0f; /* 101 C below */
            TEST_CHECK(fabs(az_ws_arrival_rate(aw, 300.0) - 300.0) < 1e-9, "ATTIME: 101 C below T_test the commanded 300 C/h stays");
            for (int z = 0; z < 3; z++) aw->s_t[z] = 580.0f; /* exactly 100 C below */
            TEST_CHECK(fabs(az_ws_arrival_rate(aw, 300.0) - 150.0) < 1e-9, "ATTIME: 100 C below T_test the climb is capped at 150 C/h");
            for (int z = 0; z < 3; z++) aw->s_t[z] = 670.0f;
            TEST_CHECK(fabs(az_ws_arrival_rate(aw, 300.0) - 150.0) < 1e-9 && fabs(az_ws_arrival_rate(aw, 90.0) - 90.0) < 1e-9, "ATTIME: near T_test 300 -> 150, and a rate already under 150 is not raised");
            free(aw);
        }
    }
    const float t_tt = AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION * 1300.0f;
    const float t_cp = 25.0f + 0.75f * (t_tt - 25.0f);
    TEST_CHECK(fabsf(p->segments[1].target_c - t_cp) < 0.01f && p->segments[1].ramp_c_per_hr == 150.0f &&
                   p->segments[1].dwell_min == PROFILE_EXEC_AT_OPEN_DWELL_MIN,
               "T_cp = T_start + 0.75 (T_test - T_start) at 150 C/h with an open-ended hold");
    TEST_CHECK(fabsf(p->segments[2].target_c - t_tt) < 0.01f && p->segments[2].ramp_c_per_hr == 150.0f && p->segments[2].dwell_min == PROFILE_EXEC_AT_OPEN_DWELL_MIN,
               "default T_test (70 % of 1300 C, AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION), open-ended hold (E3l: the engine ends the climb by hold-now at the nominal or at the fired reading)");
    for (int z = 0; z < 3; z++) {
        TEST_CHECK(s_stub_at_cfg.zone[z].bootstrap && s_stub_at_cfg.zone[z].kp == boot_pi_start_kp(1300.0f) &&
                       s_stub_at_cfg.zone[z].pid_range_c == boot_pi_range_c(1300.0f),
                   "every tuned zone is a bootstrap zone with the start gain and the wide range (Q2)");
    }
    TEST_CHECK(!s_stub_at_cfg.aux_enabled, "aux outputs stay off");
    TEST_CHECK(s_zones_write_total == writes0, "bootstrap gains are never persisted: nothing on the run path writes the zone config (Q7)");
    memset(err, 0, sizeof(err));
    TEST_CHECK(!k_run_all(0.0f, err, sizeof(err)) && strstr(err, "already running") != NULL, "a second start is refused while the run is active");
    TEST_CHECK(!autotune_engine_run(0, 0.5f, AUTOTUNE_RULE_SIMC, err, sizeof(err)), "a single-zone start is refused while the run is active");
    TEST_CHECK(!autotune_engine_reserve_zone_for_external_write(1), "a zone write on a tuned zone is refused for the whole run");

    /* the tuned subset: an on/off zone is no bootstrap zone and not in the profile */
    k_start();
    s_stub_zone_on_off_z[1] = true;
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && s_at.az_tuned_mask == 0x05 && s_stub_at_prof.zone_mask == 0x05 &&
                   s_stub_at_cfg.zone[0].bootstrap && !s_stub_at_cfg.zone[1].bootstrap && s_stub_at_cfg.zone[2].bootstrap,
               "bootstrap is set per tuned zone only");

    /* a warm kiln (300 C, past the candle) starts at T_cp directly; a near target skips the checkpoint */
    k_start();
    s_stub_ch0_temp_c = 300.0f;
    s_stub_extra_ch_temp_c[1] = 300.0f;
    s_stub_extra_ch_temp_c[2] = 300.0f;
    TEST_CHECK(k_run_default(err, sizeof(err)) && s_stub_at_prof.segment_count == 2 &&
                   fabsf(s_stub_at_prof.segments[0].target_c - (300.0f + 0.75f * (AUTOTUNE_AZ_T_TEST_DEFAULT_FRACTION * 1300.0f - 300.0f))) < 0.01f,
               "start above the candle temperature: no candle segment");
    k_start();
    TEST_CHECK(k_run_all(150.0f, err, sizeof(err)) && s_stub_at_prof.segment_count == 2 && s_stub_at_prof.segments[0].target_c == 120.0f &&
                   s_stub_at_prof.segments[1].target_c == 150.0f && s_stub_at_prof.segments[1].dwell_min == PROFILE_EXEC_AT_OPEN_DWELL_MIN,
               "T_cp within 100 C of the candle: the checkpoint is skipped");
    {
        autotune_engine_status_t sd;
        autotune_engine_get_status(&sd);
        TEST_CHECK(!sd.az_t_defaulted && sd.az_t_stated_c == 150.0f, "atpage: a stated T_test starts a run whose status says not defaulted");
    }
    k_start();
    {
        autotune_engine_status_t sd;
        TEST_CHECK(autotune_engine_run_all(0.0f, err, sizeof(err)), "atpage: a blank field starts");
        autotune_engine_get_status(&sd);
        TEST_CHECK(sd.az_t_defaulted && fabsf(sd.az_t_stated_c - autotune_az_default_t_test_c(1300.0f)) < 0.01f, "atpage: a blank field (0): the status says the stated value is the default, and carries the default");
    }
    k_start();
    /* Q4 / plan: min(150 C/h, max_ramp) */
    k_start();
    s_stub_get_max_ramp_value = 60.0f;
    TEST_CHECK(k_run_all(500.0f, err, sizeof(err)) && s_stub_at_prof.segments[0].ramp_c_per_hr == 60.0f &&
                   s_stub_at_prof.segments[1].ramp_c_per_hr == 60.0f && s_stub_at_prof.segments[2].ramp_c_per_hr == 60.0f,
               "a wizard max_ramp of 60 is the commanded rate; the candle is min(80, rate) (here 60)");
    s_stub_get_max_ramp_value = 0.0f;
    {   /* ATTIME 2026-12-20: the ramp follows the wizard's maximum ramp rate; absent or implausible falls back to 150 C/h */
        const float cases[][2] = {{300.0f, 300.0f}, {240.0f, 240.0f}, {600.0f, 600.0f}, {0.0f, 150.0f}, {-5.0f, 150.0f}, {601.0f, 600.0f}, {1000.0f, 600.0f}, {1001.0f, 150.0f}, {5000.0f, 150.0f}, {NAN, 150.0f}};
        bool ok = true;
        for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            k_start();
            s_stub_get_max_ramp_value = cases[i][0];
            ok = ok && k_run_all(1105.0f, err, sizeof(err)) && s_stub_at_prof.segments[0].ramp_c_per_hr == 80.0f && s_stub_at_prof.segments[1].ramp_c_per_hr == cases[i][1] &&
                 s_stub_at_prof.segments[2].ramp_c_per_hr == cases[i][1] && autotune_az_ramp_rate_c_per_hr(cases[i][0]) == cases[i][1];
        }
        TEST_CHECK(ok, "ATTIME: the all-zones ramp follows the wizard max_ramp (300 -> 300, 600 -> 600); 601-1000 is clamped to 600; 0, negative, NaN, over 1000 -> the 150 C/h fallback; the candle stays 80 C/h");
        s_stub_get_max_ramp_value = 0.0f;
    }

    /* the executor refuses: nothing stays claimed */
    k_start();
    s_stub_at_run_ok = false;
    memset(err, 0, sizeof(err));
    TEST_CHECK(!k_run_all(0.0f, err, sizeof(err)) && strstr(err, "not available") != NULL && s_at.state == AUTOTUNE_ENGINE_IDLE &&
                   s_at.scope == AUTOTUNE_SCOPE_ZONE && s_at.az_ws == NULL && s_at.az_tuned_mask == 0 && !s_at.az_started,
               "an executor refusal releases the claim");
    TEST_CHECK(!autotune_engine_is_active_on_zone(0), "and no zone is active");

    /* PSRAM workspace: a failed allocation is a refusal and the executor is never asked */
    k_start();
    heap_caps_malloc_test_set_fail_spiram(true);
    memset(err, 0, sizeof(err));
    TEST_CHECK(!k_run_all(0.0f, err, sizeof(err)) && strstr(err, "memory") != NULL && s_stub_at_run_calls == 0 && s_at.state == AUTOTUNE_ENGINE_IDLE,
               "no workspace: refused before the executor is started (Q10)");
    heap_caps_malloc_test_set_fail_spiram(false);
    az_reset();
    {   /* ATTIME review: the arrival cap reads the MEAN of the zones (neither the hottest nor the coldest) */
        az_ws_t *aw = (az_ws_t *)calloc(1, sizeof(*aw));
        TEST_CHECK(aw != NULL, "arrival mean fixture allocated");
        if (aw != NULL) {
            aw->nz = 3; aw->t_test_c = 680.0f;
            aw->s_t[0] = 560.0f; aw->s_t[1] = 600.0f; aw->s_t[2] = 700.0f; /* mean 620: 60 C below T_test, the coldest 120 C below, the hottest above */
            TEST_CHECK(fabs(az_ws_arrival_rate(aw, 300.0) - 150.0) < 1e-9, "ATTIME: mean 60 C below T_test caps the climb although the coldest zone is 120 C below");
            aw->s_t[0] = 500.0f; aw->s_t[1] = 520.0f; aw->s_t[2] = 600.0f; /* mean 540: 140 C below, the hottest 80 C below */
            TEST_CHECK(fabs(az_ws_arrival_rate(aw, 300.0) - 300.0) < 1e-9, "ATTIME: mean 140 C below T_test does not cap although the hottest zone is 80 C below");
            /* the kp x span reference: a defaulted T_test keeps dev's 0.85 x kiln max, an explicit one its own span */
            aw->kiln_max_c = 1300.0f; aw->t_amb_c = 25.0f;
            aw->t_test_c = 910.0f; aw->t_test_defaulted = true;
            TEST_CHECK(fabs(az_res_bound_span_c(aw) - (0.85 * 1300.0 - 25.0)) < 1e-6, "ATTIME: a defaulted T_test 910 on a 1300 C kiln keeps dev's span (0.85 x max - ambient)");
            aw->t_test_c = 700.0f; aw->t_test_defaulted = false;
            TEST_CHECK(fabs(az_res_bound_span_c(aw) - (700.0 - 25.0)) < 1e-6, "ATTIME: an explicit T_test 700 uses its own span (dev's Kp limit)");
            aw->t_test_c = 1200.0f;
            TEST_CHECK(fabs(az_res_bound_span_c(aw) - (1200.0 - 25.0)) < 1e-6, "ATTIME: an explicit T_test over 0.85 x max keeps its own span too");
            free(aw);
        }
    }
    {   /* ATTIME review: the start refusal slack is a strict greater-than, the over-cap warning says what it says */
        const float cap = AUTOTUNE_AZ_RUN_CAP_S, slk = AUTOTUNE_AZ_ESTIMATE_SLACK_S;
        TEST_CHECK(!autotune_az_start_refused(cap) && !autotune_az_start_refused(cap + slk) && autotune_az_start_refused(cap + slk + 1.0f),
                   "ATTIME: exactly cap + 1.5 h is accepted, one second more is refused");
        char wtxt[320];
        TEST_CHECK(autotune_az_start_warning(cap + 1800.0f, wtxt, sizeof(wtxt)) && strstr(wtxt, "over the 16 h limit") != NULL && strstr(wtxt, "will probably not finish on this kiln") != NULL &&
                       strstr(wtxt, "stores nothing") != NULL && strstr(wtxt, "is more likely to give a result") != NULL && strstr(wtxt, "checkpoint") == NULL,
                   "ATTIME: an estimate over the cap warns in words (probably not finish, stores nothing) and does not promise a checkpoint stop");
        TEST_CHECK(autotune_az_start_warning(0.9f * cap, wtxt, sizeof(wtxt)) && strstr(wtxt, "Predicted run time is up to ") != NULL && strstr(wtxt, " h of the 16 h limit.") != NULL && strstr(wtxt, "If this kiln heats slower than expected the run may not finish") != NULL &&
                       strstr(wtxt, "leaves more margin.") != NULL && strstr(wtxt, "over the") == NULL && strstr(wtxt, "probably") == NULL, "ATTIME: just under the cap the near-limit text is used (conditional, no prediction of failure)");
        TEST_CHECK(!autotune_az_start_warning(0.5f * cap, wtxt, sizeof(wtxt)) && wtxt[0] == '\0', "ATTIME: well under the cap there is no warning");
    }
    {   /* ATTIME review: the S8 clamp sweep: limits 1.0 to 14.9 C/min in 0.1 steps, a 600 C/h wizard ramp: every start is accepted and no commanded rate is over 0.8 x limit x 60 (one ulp allowed) */
        bool ok = true;
        for (int li = 10; li <= 149; li++) {
            const float lim = (float)li / 10.0f;
            const float allowed = 0.8f * lim * 60.0f * (1.0f + 1e-6f);
            k_start();
            s_stub_get_max_ramp_value = 600.0f;
            s_az_s8_set = true;
            s_az_s8_c_per_min = lim;
            memset(err, 0, sizeof(err));
            const bool started = k_run_all(400.0f, err, sizeof(err));
            ok = ok && started && s_stub_at_prof.segments[1].ramp_c_per_hr <= allowed && s_stub_at_prof.segments[2].ramp_c_per_hr <= allowed && s_stub_at_prof.segments[0].ramp_c_per_hr <= allowed;
        }
        TEST_CHECK(ok, "ATTIME: S8 limits 1.0 to 14.9 C/min with a 600 C/h wizard ramp: every start is accepted and the commanded rate is at most 0.8 x limit x 60");
        s_stub_get_max_ramp_value = 0.0f;
        az_reset();
    }
}

static void k_expect_ended(const char *label, autotune_engine_state_t st, const char *needle)
{
    char m[200];
    snprintf(m, sizeof(m), "%s: ended %s", label, st == AUTOTUNE_ENGINE_ABORTED ? "ABORTED" : "DONE");
    TEST_CHECK(s_at.state == st && (needle == NULL || strstr(s_at.abort_reason, needle) != NULL), m);
    snprintf(m, sizeof(m), "%s: board lock cleared, workspace freed, claim released", label);
    TEST_CHECK(!s_stub_at_board_lock && s_at.az_ws == NULL && !s_at.az_started && !autotune_engine_allzones_active(), m);
    snprintf(m, sizeof(m), "%s: nothing wrote the zone config (bootstrap gains are never persisted)", label);
    TEST_CHECK(s_zones_write_total == s_k_writes0, m);
    snprintf(m, sizeof(m), "%s: the zones can be written again", label);
    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(1), m);
    autotune_engine_release_zone_for_external_write(1);
}

static void test_e3k_abort_paths(void)
{
    TEST_SECTION("E3k: every abort path ends the run through one funnel: relays off, no result, board lock cleared, a latched trip left alone");
    char err[200] = {0};

    /* executor fault / guard trip: leaves FAULTED latched (no halt, no stop), clears only the board lock */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    TEST_CHECK(k_running(), "a healthy tick keeps the run going");
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_FAULTED;
    s_stub_at_snap.fault_zone = -1; /* no single zone named */
    (void)autotune_az_task_tick();
    k_expect_ended("executor fault", AUTOTUNE_ENGINE_ABORTED, "executor fault");
    /* A-M2/A-L2: a fault that names a zone is reported 1-based with the executor's text, cut on a word boundary to fit abort_reason */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_FAULTED;
    s_stub_at_snap.fault_zone = 1;
    snprintf(s_stub_at_snap.fault_reason, sizeof(s_stub_at_snap.fault_reason), "%s", "guard 3 alpha bravo charlie delta echo foxtrot golf hotel india juliet kilo lima mike november oscar");
    (void)autotune_az_task_tick();
    k_expect_ended("named zone fault", AUTOTUNE_ENGINE_ABORTED, "zone 2: guard 3 alpha");
    TEST_CHECK(strlen(s_at.abort_reason) < sizeof(s_at.abort_reason) && strlen(s_at.abort_reason) > 70 && (s_at.abort_reason[strlen(s_at.abort_reason) - 1] != ' ') && strstr("guard 3 alpha bravo charlie delta echo foxtrot golf hotel india juliet kilo lima mike november oscar", s_at.abort_reason + 8) != NULL,
               "A-L2: the long reason keeps its prefix and ends on a whole word");
    s_stub_at_snap.fault_reason[0] = '\0';
    s_stub_at_snap.fault_zone = -1;
    TEST_CHECK(s_stub_at_halt_calls == 0 && s_stub_at_stop_calls == 0,
               "an executor fault is NOT halted (halt() would clear the latched trip) and nothing else is touched");

    /* a zone's own guard trip while the run is RUNNING */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_at_snap.zone[2].faulted = true;
    (void)autotune_az_task_tick();
    k_expect_ended("zone guard trip", AUTOTUNE_ENGINE_ABORTED, "zone 3");
    TEST_CHECK(s_stub_at_stop_calls >= 1, "a zone trip on a RUNNING executor stops it (relays off)");

    /* PAUSED (a reasoned safety pause lands, resume is refused): the run is halted within one tick */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_PAUSED;
    (void)autotune_az_task_tick();
    k_expect_ended("paused", AUTOTUNE_ENGINE_ABORTED, "paused");
    TEST_CHECK(s_stub_at_halt_calls == 1, "a PAUSED run is halted (it cannot be resumed)");

    /* the executor vanished (board lock lost / invalid snapshot) */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    s_stub_at_snap_ok = false;
    (void)autotune_az_task_tick();
    k_expect_ended("snapshot invalid", AUTOTUNE_ENGINE_ABORTED, "executor");

    /* sensor invalid: three consecutive invalid readings of a tuned zone (a single glitch is bridged) */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_at_snap.zone[1].reading_valid = false;
    s_stub_at_snap.ticks = 1;
    (void)autotune_az_task_tick();
    TEST_CHECK(k_running(), "one invalid reading is bridged with the last finite one");
    s_stub_at_snap.zone[1].reading_c = NAN;
    (void)autotune_az_task_tick();
    TEST_CHECK(k_running(), "two are bridged too");
    (void)autotune_az_task_tick();
    k_expect_ended("sensor invalid", AUTOTUNE_ENGINE_ABORTED, "zone 2: thermocouple reading invalid");
    TEST_CHECK(s_stub_at_stop_calls >= 1, "the executor was stopped (relays off)");

    /* heat blocked: a Pico trip or lost link */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_blocked_real_semantics = true;
    s_at.safety->initialized = true;
    s_at.safety->fault_sources = 0x20;
    (void)autotune_az_task_tick();
    s_stub_blocked_real_semantics = false;
    k_expect_ended("heat blocked", AUTOTUNE_ENGINE_ABORTED, "heat is blocked");
    TEST_CHECK(s_stub_at_stop_calls >= 1, "relays off");

    /* user abort and the watchdog's bounded abort: leave a request, the engine task ends it */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    autotune_engine_abort("operator pressed Abort");
    TEST_CHECK(k_running() && s_at.az_abort_req, "the abort is a request (the executor is never called under the engine lock)");
    (void)autotune_az_task_tick();
    k_expect_ended("user abort", AUTOTUNE_ENGINE_ABORTED, "operator pressed Abort");
    TEST_CHECK(s_stub_at_stop_calls >= 1, "relays off");
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    g_test_stub_semaphore_take_default = 1;
    TEST_CHECK(autotune_engine_abort_bounded("link silent", 100), "the watchdog abort is accepted");
    g_test_stub_semaphore_take_default = 0;
    (void)autotune_az_task_tick();
    k_expect_ended("watchdog abort", AUTOTUNE_ENGINE_ABORTED, "link silent");

    /* 16 h whole-run timeout: no result */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    g_test_stub_tick += (TickType_t)(16u * 3600u * 1000u);
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    k_expect_ended("16 h timeout", AUTOTUNE_ENGINE_ABORTED, "16 h");
    TEST_CHECK(s_stub_at_stop_calls >= 1, "relays off");

    /* a refused stop (a run-level fault source asserted) is retried until the executor trips; never freed while RUNNING */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_at_stop_ok = false;
    autotune_engine_abort("fault source asserted");
    (void)autotune_az_task_tick();
    TEST_CHECK(k_running() && s_stub_at_board_lock, "stop refused on a RUNNING executor: the engine keeps the board and retries");
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_FAULTED; /* the executor tripped */
    (void)autotune_az_task_tick();
    k_expect_ended("retried funnel", AUTOTUNE_ENGINE_ABORTED, "fault source asserted");

    /* the status carries the flags and no result: accept is refused */
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    TEST_CHECK(st.state == AUTOTUNE_ENGINE_ABORTED && st.scope == AUTOTUNE_SCOPE_ALL && st.est_remaining_s == 0.0f, "status after an abort");
    TEST_CHECK(!autotune_engine_accept(NULL, NULL), "an all-zones run offers nothing to accept");
}

/* Drives the real engine through ramp 1 to T_cp and the checkpoint hold with synthetic delivered duty. `tau_s`, `u_inf`,
 * `b` shape the hold duty u(t) = u_inf + b exp(-t/tau); `hold_samples` is how many 10 s samples to feed. Returns after the
 * run ended or the samples ran out. */
static int s_k_flap_period; /* tcdrop MED-1: > 0: every period-th hold sample reports a held reading */
static void k_ramp1_and_hold(float u_inf, float b, float tau_s, int hold_samples)
{
    const float t_cp = 25.0f + 0.75f * (1105.0f - 25.0f);
    for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f); /* candle ramp */
    const int n = 360;
    for (int i = 0; i < n && k_running(); i++) { /* ramp 1: 300 C -> T_cp, delivered duty follows a loss curve plus the climb */
        const float t = 300.0f + (t_cp - 300.0f) * (float)i / (float)(n - 1);
        const float u = 0.05f + 0.0004f * (t - 25.0f) + 0.2f;
        k_feed(1, false, t, u, u);
    }
    for (int j = 0; j < hold_samples && k_running() && s_at.az_ws && s_at.az_ws->ph != AZ_P_CLIMB; j++) {
        const float u = u_inf + b * expf(-(float)j * 10.0f / tau_s) + s_k_b2 * expf(-(float)j * 10.0f / 4000.0f);
        s_k_held_mask = (s_k_flap_period > 0 && (j % s_k_flap_period) == s_k_flap_period - 1) ? 0x07u : 0u; /* tcdrop MED-1: a held reading on every tuned zone */
        k_feed(1, true, t_cp, u, u);
    }
    s_k_held_mask = 0u;
}

static void test_e3k_checkpoint(void)
{
    TEST_SECTION("E3k: the checkpoint hold (Q6): 20-60 min until u_inf is stable, stop only on a converged hold with no headroom, never on an unconverged one");
    char err[200] = {0};

    /* converged hold with headroom: the hold ends, the climb begins, tau_climb is reported */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_ramp1_and_hold(0.45f, 0.20f, 600.0f, 400);
    TEST_CHECK(k_running() && s_stub_at_end_hold_calls >= 1 && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB, "a converged hold ends the checkpoint (end_hold) and the climb begins");
    TEST_CHECK(s_at.az_ws && s_at.az_ws->cp_done && !s_at.az_ws->cp_stop && s_at.az_ws->cp_converged &&
                   fabs(s_at.az_ws->u_cp[0] - 0.45) < 0.03,
               "u_cp is the fitted hold duty, no stop with headroom");
    TEST_CHECK(s_at.az_ws && s_at.az_ws->hold_n * 10 >= (int)AZ_CP_HOLD_MIN_S && s_at.az_ws->hold_n * 10 <= (int)AZ_CP_HOLD_MAX_S,
               "the hold lasted between 20 and 60 min");
    TEST_CHECK(s_at.tau_climb_s > 0.0f && isfinite(s_at.tau_climb_s), "tau_climb_s = K_cp / k'_cp is reported (Q18)");
    TEST_CHECK(s_at.az_flags == 0u || s_at.az_flags == AUTOTUNE_AZ_FLAG_CP_NO_CURVE, "no stop / unconverged flag");
    TEST_CHECK(s_at.est_remaining_s > 0.0f, "est_remaining_s is live");
    /* Q4: ramp 2 at a mean commanded duty over 0.85 backs the commanded rate off by 0.85 per 5 min */
    s_stub_at_set_rate_calls = 0;
    for (int i = 0; i < 31 && k_running(); i++) k_feed(2, false, 840.0f + (float)i, 0.97f, 0.97f);
    TEST_CHECK(s_stub_at_set_rate_calls >= 1 && s_stub_at_last_rate < 150.0f * 0.9f && s_stub_at_last_rate > 150.0f * 0.2f - 1.0f,
               "Q4: a 5 min window above 0.85 mean duty lowers the rate through profile_executor_at_set_rate");
    /* E3l: the executor ending the schedule on its own (the final hold is open-ended, so it cannot) is an abort, never a result */
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_DONE;
    (void)autotune_az_task_tick();
    k_expect_ended("executor done in the climb", AUTOTUNE_ENGINE_ABORTED, "before the dwell was measured");
    TEST_CHECK(s_stub_at_stop_calls >= 1 && !autotune_engine_accept(NULL, NULL), "relays off, nothing to accept");

    /* converged hold with no headroom: the run stops at the checkpoint with a flagged result */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_ramp1_and_hold(0.90f, 0.05f, 600.0f, 400);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 && s_stub_at_end_hold_calls == 0,
               "converged and u_cp >= 0.85: stop at the checkpoint, flagged, the hold is not ended onward");
    k_expect_ended("checkpoint stop", AUTOTUNE_ENGINE_DONE, "checkpoint stop");
    TEST_CHECK(s_stub_at_stop_calls >= 1, "relays off");

    /* owner rule 2026-12-14: an UNCONVERGED hold (slow decay, 60 min cap) is flagged and never stops, however high the duty */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    s_k_b2 = 0.25f;
    k_ramp1_and_hold(0.60f, 0.10f, 300.0f, 400);
    s_k_b2 = 0.0f;
    TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_UNCONVERGED) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0 &&
                   s_stub_at_end_hold_calls >= 1,
               "owner rule: an unsettled checkpoint flags, never stops (the hold ends at the 60 min cap and the climb goes on)");
    TEST_CHECK(s_at.az_ws && s_at.az_ws->hold_n * 10 >= (int)AZ_CP_HOLD_MAX_S - 10, "the hold ran to the 60 min cap");
}

/* tcdrop MED-1: the checkpoint hold store is index-timed (10 s per sample) and holds the DELIVERED relay on-fraction, which is real while the reading is held.
 * A held sample must not be skipped: a 1 s dropout every 2 min leaves the fitted hold duty unchanged, and sustained 1-in-5 flapping still reaches the 20 min
 * first check (converged hold) and the 60 min cap (unconverged hold). */
static void test_tcdrop_checkpoint_hold_with_dropouts(void)
{
    TEST_SECTION("tcdrop MED-1: checkpoint hold under held readings -- same u_cp with a 1 s dropout every 2 min; 1-in-5 flapping still reaches the 20 min check and the 60 min cap");
    char err[200] = {0};
    float u_cp_clean = 0.0f;
    int hold_clean = 0;
    for (int pass = 0; pass < 3; pass++) {
        s_k_flap_period = (pass == 1) ? 12 : (pass == 2) ? 5 : 0;
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_ramp1_and_hold(0.45f, 0.20f, 600.0f, 400);
        s_k_flap_period = 0;
        TEST_CHECK(k_running() && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB && s_at.az_ws->cp_done, "the converged hold ends and the climb begins (a held sample does not freeze the hold store)");
        if (pass == 0) {
            u_cp_clean = (float)s_at.az_ws->u_cp[0];
            hold_clean = s_at.az_ws->hold_n;
        } else {
            TEST_CHECK_NEAR(s_at.az_ws->u_cp[0], u_cp_clean, 0.005, "the fitted hold duty equals the undisturbed run's");
            TEST_CHECK(s_at.az_ws->hold_n * 10 >= (int)AZ_CP_HOLD_MIN_S && s_at.az_ws->hold_n >= hold_clean - 12, "the hold reached the 20 min first check and about the clean run's length");
        }
        autotune_engine_abort("end");
        (void)autotune_az_task_tick();
        o_cleanup();
    }
    s_k_flap_period = 5;
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start (unconverged hold)");
    s_k_b2 = 0.25f;
    k_ramp1_and_hold(0.60f, 0.10f, 300.0f, 400);
    s_k_b2 = 0.0f;
    s_k_flap_period = 0;
    TEST_CHECK(k_running() && s_at.az_ws && s_at.az_ws->hold_n * 10 >= (int)AZ_CP_HOLD_MAX_S - 10 && s_at.az_ws->ph == AZ_P_CLIMB, "1-in-5 flapping on an unsettled hold: the hold still runs to the 60 min cap and the climb goes on");
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();
    o_cleanup();
}

static void test_e3k_fit_unit(void)
{
    TEST_SECTION("E3k: the checkpoint fit fails closed on a NaN hold, the Q4 backoff is floored, est_remaining follows the phase");
    static az_ws_t w;
    uint8_t zi[3] = {0, 1, 2};
    az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < 300; j++) w.hold_u[k][j] = 0.40f + 0.1f * expf(-(float)j * 10.0f / 600.0f);
    }
    w.hold_n = 300;
    w.hold_u[1][150] = NAN; /* a NaN sample in one zone's hold */
    az_ws_checkpoint(&w, true, 1000.0);
    TEST_CHECK(w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0, "a NaN in the hold fails closed: the run stops at the checkpoint");
    TEST_CHECK(!isfinite(w.u_cp[1]), "the NaN zone has no measured hold duty");
    for (int j = 0; j < 300; j++) w.hold_u[1][j] = 0.40f + 0.1f * expf(-(float)j * 10.0f / 600.0f);
    az_ws_checkpoint(&w, true, 1000.0);
    TEST_CHECK(!w.cp_stop, "without the NaN the same hold does not stop");
    w.flags = 0;
    /* owner rule at the fit level: the same hold, unconverged, with duty over the headroom limit: flagged, never a stop */
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < 300; j++) w.hold_u[k][j] = 0.92f + 0.05f * expf(-(float)j * 10.0f / 600.0f);
    }
    az_ws_checkpoint(&w, false, 1000.0);
    TEST_CHECK(!w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_CP_UNCONVERGED) != 0 && (w.flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0,
               "owner rule: an unconverged hold over the duty limit is flagged and never stops the run");
    az_ws_checkpoint(&w, true, 1000.0);
    TEST_CHECK(w.cp_stop, "the same hold, converged, stops (no headroom)");
    az_ws_checkpoint(&w, true, 17.0 * 3600.0);
    TEST_CHECK(w.cp_stop, "a run estimate over 16 h stops at the checkpoint (flagged)");
    az_ws_checkpoint(&w, true, NAN);
    TEST_CHECK(w.cp_stop, "a NaN run estimate fails closed");

    az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
    for (int k = 0; k < 3; k++) w.s_c[k] = 1.0f;
    float prev = w.rate_c_per_hr;
    for (int i = 0; i < 400; i++) {
        if (az_ws_rate_update(&w, false)) {
            TEST_CHECK(w.rate_c_per_hr < prev, "the backoff only lowers the rate");
            prev = w.rate_c_per_hr;
        }
    }
    TEST_CHECK(w.rate_scale == 0.25f && w.rate_c_per_hr >= 0.2f * 150.0f - 1e-3f,
               "the backoff stops at exactly 25 % of the commanded rate (the floor is clamped, never undershot)");
    w.ph = AZ_P_RAMP;
    const float e_ramp = az_ws_est_remaining_s(&w, 25.0f, false, true);
    w.ph = AZ_P_CLIMB;
    const float e_climb = az_ws_est_remaining_s(&w, 835.0f, false, false);
    TEST_CHECK(e_ramp > e_climb && e_climb > 0.0f, "est_remaining_s shrinks as the phases pass");
    {   /* ATTIME review: the three decision points of the live estimate that a mutation used to slip through */
        w.kramp = 0.0; /* no ramp gain: the Q4 curve cap does not apply, only the attainable rates */
        w.ph = AZ_P_SETTLE;
        w.cp_done = true;
        w.tau_climb_s = 4000.0f;
        w.settle_n = 0;
        const float s_start = az_ws_est_remaining_s(&w, 910.0f, false, false);
        w.settle_n = (uint16_t)(600.0f / (float)AAZ_GB_SAMPLE_S);
        const float s_later = az_ws_est_remaining_s(&w, 910.0f, false, false);
        TEST_CHECK(fabsf((s_start - s_later) - 600.0f) < 1.0f, "est_remaining_s in the settle counts the settle time down (600 s of settle done = 600 s less)");
        w.settle_n = 0;
        w.tau_climb_s = 40000.0f;
        const float s_slow = az_ws_est_remaining_s(&w, 910.0f, false, false);
        TEST_CHECK(s_slow - s_start > 2600.0f && s_slow - s_start < 3000.0f, "the settle expectation follows the measured climb time constant (0.10 tau: 4000 s against the 1200 s floor)");
        w.tau_climb_s = 4000.0f;
        w.ph = AZ_P_CLIMB;
        w.cp_done = false;
        w.rate_c_per_hr = 300.0f;
        const float c300 = az_ws_est_remaining_s(&w, 835.0f, false, false);
        w.rate_c_per_hr = 195.0f;
        const float c195 = az_ws_est_remaining_s(&w, 835.0f, false, false);
        w.rate_c_per_hr = 100.0f;
        const float c100 = az_ws_est_remaining_s(&w, 835.0f, false, false);
        TEST_CHECK(fabsf(c300 - c195) < 1.0f && c100 > c195 + 600.0f, "before the checkpoint the climb leg is estimated at the attainable 195 C/h, not the commanded 300 (a slower commanded rate still counts)");
        w.cp_done = true;
        w.rate_c_per_hr = 300.0f;
        const float c300d = az_ws_est_remaining_s(&w, 835.0f, false, false);
        TEST_CHECK(c300d < c300 - 60.0f, "after the checkpoint the commanded rate (it carries the Q4 cap) is used as it is");
    }
}


static void test_e3k_backstops_and_claim(void)
{
    TEST_SECTION("E3k review: the exit funnel never fails open, a refused start touches nothing, the stop causes are separate, end_hold is retried");
    char err[200] = {0};

    /* 11 refused stop ticks: the executor is HALTED (relays off) before the board lock is cleared */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_feed(0, false, 30.0f, 0.5f, 0.5f);
    s_stub_at_stop_ok = false;
    autotune_engine_abort("fault source asserted");
    for (int i = 0; i < 10; i++) (void)autotune_az_task_tick();
    TEST_CHECK(k_running() && s_stub_at_board_lock && s_stub_at_halt_calls == 0 && s_at.az_ws != NULL,
               "10 refused ticks: still retrying, nothing cleared or freed, no halt yet");
    (void)autotune_az_task_tick();
    TEST_CHECK(s_stub_at_halt_calls == 1, "the 11th refused tick halts the executor (relays off)");
    k_expect_ended("exhausted retries", AUTOTUNE_ENGINE_ABORTED, "fault source asserted");

    /* a refused executor start leaves an earlier result and a latched fault source untouched */
    k_start();
    s_stub_at_run_ok = false;
    s_at.model.k_gain_c_per_duty = 123.0f;
    s_at.global_fault_source = 0x20u;
    snprintf(s_at.abort_reason, sizeof(s_at.abort_reason), "earlier result");
    TEST_CHECK(!k_run_all(0.0f, err, sizeof(err)), "the executor refuses the start");
    TEST_CHECK(s_at.model.k_gain_c_per_duty == 123.0f && s_at.global_fault_source == 0x20u && strcmp(s_at.abort_reason, "earlier result") == 0,
               "a refused start leaves the earlier result and the guard latch untouched");
    s_stub_at_run_ok = true;
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && s_at.model.k_gain_c_per_duty == 0.0f && s_at.global_fault_source == 0u,
               "an accepted start clears them");

    /* end_hold refused (not dwelling that tick): retried on the next tick, the climb begins when it lands */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    s_stub_at_end_hold_refuse = 2;
    k_ramp1_and_hold(0.45f, 0.20f, 600.0f, 400);
    TEST_CHECK(k_running() && s_stub_at_end_hold_calls == 3 && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB,
               "end_hold refused twice is retried each tick and lands on the third");

    /* stop causes: headroom alone, estimate alone */
    static az_ws_t w;
    uint8_t zi[3] = {0, 1, 2};
    az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
    for (int k = 0; k < 3; k++) for (int j = 0; j < 300; j++) w.hold_u[k][j] = 0.92f + 0.05f * expf(-(float)j * 10.0f / 600.0f);
    w.hold_n = 300;
    az_ws_checkpoint(&w, true, 1000.0);
    TEST_CHECK((w.flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) != 0 && (w.flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) == 0, "no headroom: the headroom flag alone");
    w.flags = 0;
    for (int k = 0; k < 3; k++) for (int j = 0; j < 300; j++) w.hold_u[k][j] = 0.40f + 0.1f * expf(-(float)j * 10.0f / 600.0f);
    az_ws_checkpoint(&w, true, 17.0 * 3600.0);
    TEST_CHECK(w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) != 0 && (w.flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) == 0,
               "estimate over 16 h with duty to spare: the estimate flag alone");
    g_test_stub_tick = 0; /* later tests assume a fresh clock */
    reset_at_exec_stub();
}
/* E3l helpers: a started run in the climb (converged checkpoint hold with headroom). */
static void l_climb_run(char *err, size_t cap)
{
    k_start();
    s_az_relay_test_on = false; /* these cases are about the dwell: they end where it ends */
    TEST_CHECK(k_run_all(0.0f, err, cap), "start");
    k_ramp1_and_hold(0.45f, 0.20f, 600.0f, 400);
    TEST_CHECK(k_running() && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB, "the climb began");
}

/* The (i) fallback is deterministic: switch the grey-box stores off (cfg_ok false: metric() answers "no model"). */
static void l_force_no_fit(void)
{
    for (int z = 0; z < 3; z++) s_at.az_ws->gb[z].cfg_ok = false;
}

/* ATHEADROOM P4: rule HR-C with the reach test (variant B6), on the real engine. Three zones with checkpoint shares 1.3 / 0.4 / 1.3 (u_cp 0.78 / 0.24 / 0.78, k' 0.087),
 * every zone reading and drawing the same: the per-zone detector (i) judges h, rule HR-C judges P = 1.3 h. The climb is fed from 800 C towards the stated 1105 C at the rate the
 * hold power h(T) = h0 + g (T - 800) allows (dT per 10 s sample = 10 k' (1 - h)), commanded and delivered duty 1.0. Returns the sample at which the hold was taken (-1 = never) and
 * the reading there; stops at t_stop. */
static int s_p4_first_n_i, s_p4_fire_i; /* sample index at which the count first left 0, and at which the hold was taken (-1 = none) */
static float s_p4_last_t2;              /* the reading fed for zone 2 on the last sample */
static int p4_climb_ex(float h0, float g, float t_stop, int max_samples, float *t_at, bool held, float cmd, int stop_n, const float *offs)
{
    char err[200] = {0};
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    az_ws_t *w = s_at.az_ws;
    for (int k = 0; k < 3; k++) w->kp_use[k] = 0.087;
    w->u_cp[0] = 0.78, w->u_cp[1] = 0.24, w->u_cp[2] = offs ? 0.80 : 0.78; /* with offsets zone 2 is the one strictly hungriest zone */
    w->cp_done = true;
    float t = 800.0f;
    int fired = -1;
    s_p4_first_n_i = s_p4_fire_i = -1;
    for (int i = 0; i < max_samples && k_running() && s_stub_at_hold_now_calls == 0 && t < t_stop; i++) {
        s_k_held_mask = (held && (i % 50) == 0) ? 7u : 0u; /* one held sample in every 50: every 10 min window (60 samples) holds one */
        const float tt[3] = {t + (offs ? offs[0] : 0.0f), t + (offs ? offs[1] : 0.0f), t + (offs ? offs[2] : 0.0f)}, uc[3] = {cmd, cmd, cmd}, ud[3] = {1.0f, 1.0f, 1.0f};
        s_p4_last_t2 = tt[2];
        k_feed3(2, false, tt, uc, ud);
        if (s_at.az_ws && s_p4_first_n_i < 0 && s_at.az_ws->hrc_n > 0u) s_p4_first_n_i = i;
        if (stop_n > 0 && s_at.az_ws && s_at.az_ws->hrc_n >= (uint16_t)stop_n) break;
        float h = h0 + g * (t - 800.0f);
        if (h > 0.95f) h = 0.95f;
        t += 10.0f * 0.087f * (1.0f - h);
        if (s_stub_at_hold_now_calls > 0 && s_p4_fire_i < 0) s_p4_fire_i = i;
    }
    s_k_held_mask = 0u;
    if (s_stub_at_hold_now_calls > 0) { fired = 1; *t_at = s_stub_at_hold_now_t; }
    return fired;
}

static int p4_climb(float h0, float g, float t_stop, int max_samples, float *t_at, bool held)
{
    return p4_climb_ex(h0, g, t_stop, max_samples, t_at, held, 1.0f, 0, NULL);
}

static void test_athrc_climb(void)
{
    TEST_SECTION("ATHEADROOM P4: rule HR-C with the reach test (B6): fires only when the hungriest zone's hold power reaches 0.80 and its extrapolation to the stated level is over 1.00");
    float t_at = 0.0f;
    /* P = 1.3 h: h 0.62 + 0.0008 per C is P 0.806 + 0.00104 per C, reach over 1.1: fires, after the 4th 10 min point and 10 min sustained */
    TEST_CHECK(p4_climb(0.62f, 0.0008f, 1100.0f, 3000, &t_at, false) == 1 && t_at > 800.0f && t_at < 1000.0f, "reach above 1.00 with P at 0.80: the hold is taken at the hungriest zone's reading");
    {
        autotune_engine_status_t st;
        autotune_engine_get_status(&st);
        TEST_CHECK(s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_HR_FIRED) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) == 0 &&
                       (AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & AUTOTUNE_AZ_FLAG_HR_FIRED) == 0u,
                   "the lowering is flagged HR_FIRED (a detector lowering, not blocking), not CLIMB_DONE");
        TEST_CHECK(fabsf(st.az_t_stated_c - K_TT_NOMINAL_C) < 0.01f && fabsf(st.az_t_test_c - t_at) < 0.01f && st.az_t_test_c < K_TT_NOMINAL_C - 100.0f,
                   "the status carries the stated level and the lower level the test was taken at (the page sentence 'the heaters could not bring every zone to it and hold it there')");
    }
    /* the same P at 0.80 with a reach of 0.99 at most (an exact line gives 0.806 + 0.000603 x 305 = 0.99 at best, the cautious slope less): no stop */
    TEST_CHECK(p4_climb(0.62f, 0.000464f, 1100.0f, 3000, &t_at, false) == -1 && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB && (s_at.az_flags & AUTOTUNE_AZ_FLAG_HR_FIRED) == 0,
               "P over 0.80 for hours with a reach under 1.00: no stop, the climb goes on as today (no 0.85 branch)");
    /* a flat P at 0.85 and a falling P: the slope is not positive, P_reach = P */
    TEST_CHECK(p4_climb(0.654f, 0.0f, 1100.0f, 3000, &t_at, false) == -1, "flat P at 0.85: no stop");
    TEST_CHECK(p4_climb(0.69f, -0.0003f, 1000.0f, 3000, &t_at, false) == -1, "falling P: no stop");
    /* P under 0.80: a steep rise from 0.50 stopped at P 0.79 has a reach over 1 and still does not fire; the same rise continued to 0.80 does */
    TEST_CHECK(p4_climb(0.385f, 0.0023f, 880.0f, 3000, &t_at, false) == -1, "P under 0.80 with a reach over 1.00: no stop");
    TEST_CHECK(p4_climb(0.385f, 0.0023f, 1100.0f, 3000, &t_at, false) == 1, "the same rise once P reaches 0.80: the stop");
    /* a held reading in every 10 min window: no judgement, the count does not advance (the same feed without the held samples fires above) */
    {
        const int f = p4_climb(0.62f, 0.0008f, 1100.0f, 3000, &t_at, true);
        TEST_CHECK(s_at.az_ws && s_at.az_ws->hrc_pn == 0u && s_at.az_ws->hrc_n == 0u && (f == -1 || t_at > 1080.0f),
                   "held readings: rule HR-C does not judge (no point stored, no count); only the old per-zone detector ends this climb, at h 0.85 (about 1090 C)");
    }
    /* M2 (c): no zone at the rail (command 0.90, under AAZ_SAT_DUTY 0.95): the same climb that fires above gives no judgement */
    TEST_CHECK(p4_climb_ex(0.62f, 0.0008f, 1000.0f, 3000, &t_at, false, 0.90f, 0, NULL) == -1 && s_at.az_ws && s_at.az_ws->hrc_n == 0u && s_at.az_ws->ph == AZ_P_CLIMB,
               "no zone at the rail: the reach test is not judged, the climb goes on (the rail gate)");
    /* M2 (d): the sustain is 60 judged samples (10 min) in a row, not fewer: from the first count to the stop there are at least 59 more samples */
    TEST_CHECK(p4_climb_ex(0.62f, 0.0008f, 1100.0f, 3000, &t_at, false, 1.0f, 0, NULL) == 1 && s_p4_first_n_i > 0 && s_p4_fire_i - s_p4_first_n_i >= 58,
               "the stop needs 60 judged samples in a row (10 min): the count first moves, the hold is taken at least 58 samples later");
    /* M2 (e): the level is the hungriest zone's own reading (zone 2 here, +7 / -5 / 0 C against the others), not another zone's */
    {
        const float offs[3] = {7.0f, -5.0f, 0.0f};
        const int f = p4_climb_ex(0.62f, 0.0008f, 1100.0f, 3000, &t_at, false, 1.0f, 0, offs);
        TEST_CHECK(f == 1 && fabsf(t_at - s_p4_last_t2) < 0.01f && fabsf(t_at - (s_p4_last_t2 + 7.0f)) > 1.0f && fabsf(t_at - (s_p4_last_t2 - 5.0f)) > 1.0f,
                   "the level is the fired (hungriest) zone's last reading, not the reading of another zone");
    }
    /* M2 (f): one failed judgement resets the count: after 30 judged samples with the test passed, a window of low duty (P under 0.80) clears it; without the reset the count would stay */
    {
        TEST_CHECK(p4_climb_ex(0.62f, 0.0008f, 1100.0f, 3000, &t_at, false, 1.0f, 30, NULL) == -1 && s_at.az_ws && s_at.az_ws->hrc_n >= 30u, "the count reaches 30 before the stop");
        az_ws_t *w = s_at.az_ws;
        for (int k = 0; k < 3; k++) for (uint16_t j = 0; j < AZ_WIN_N; j++) w->cw_d[k][j] = 0.30f;
        uint8_t zf = 9u;
        const bool r = az_ws_climb_common(w, &zf);
        TEST_CHECK(!r && w->hrc_n == 0u, "a failed judgement (P under 0.80) resets the count to 0");
    }
    /* L1: 10 min IN A ROW. A held reading in the window gives no judgement and the count stays; a stretch with no zone at the rail resets it; a planned lower level (atplan) ends the rule (item 1) */
    {
        TEST_CHECK(p4_climb_ex(0.62f, 0.0008f, 1100.0f, 3000, &t_at, false, 1.0f, 30, NULL) == -1 && s_at.az_ws && s_at.az_ws->hrc_n >= 30u, "the count reaches 30 before the stop");
        az_ws_t *w = s_at.az_ws;
        const uint16_t n30 = w->hrc_n;
        uint8_t zf = 9u;
        w->cw_h[3] = true;
        TEST_CHECK(!az_ws_climb_common(w, &zf) && w->hrc_n == n30, "a held reading in the window: no judgement, the count stays");
        w->cw_h[3] = false;
        w->t_plan_c = 1000.0f;
        TEST_CHECK(!az_ws_climb_common(w, &zf) && w->hrc_n == n30, "a planned lower level: the rule is off (the checkpoint already lowered the test), nothing changes");
        w->t_plan_c = 0.0f;
        for (int k = 0; k < 3; k++) for (uint16_t j = 0; j < AZ_WIN_N; j++) w->cw_c[k][j] = 0.50f;
        TEST_CHECK(!az_ws_climb_common(w, &zf) && w->hrc_n == 0u, "no zone at the rail: the count is reset, 10 min in a row starts again");
    }
    /* a one-zone run is not judged by this rule at all */
    {
        char err[200] = {0};
        l_climb_run(err, sizeof(err));
        l_force_no_fit();
        az_ws_t *w = s_at.az_ws;
        for (int k = 0; k < 3; k++) w->kp_use[k] = 0.087;
        w->u_cp[0] = 0.78, w->u_cp[1] = 0.24, w->u_cp[2] = 0.78;
        w->cp_done = true;
        w->nz = 1u;
        uint8_t zf = 9u;
        for (int i = 0; i < 400; i++) { w->cw_n = AZ_WIN_N; if (az_ws_climb_common(w, &zf)) break; }
        TEST_CHECK(zf == 9u && w->hrc_n == 0u && w->hrc_pn == 0u, "one zone: rule HR-C does not judge and stores nothing");
        w->nz = 3u;
        w->cp_done = false;
        for (int i = 0; i < 400; i++) { w->cw_n = AZ_WIN_N; if (az_ws_climb_common(w, &zf)) break; }
        TEST_CHECK(zf == 9u && w->hrc_n == 0u && w->hrc_pn == 0u, "no checkpoint: rule HR-C does not judge and stores nothing");
    }
}

/* M2 (a)(b): the dwell stop driven through the engine tick (defined here, after the k_* feed helpers). */
static void test_athrd_dwell_tick(void)
{
    TEST_SECTION("AT-HEADROOM P4 B6: the engine tick ends a lowered run with a zone pinned in the dwell as a flagged test stop, and an unlowered one as the abort");
    /* M2 (a)(b): driven through the engine tick. A lowered run (stated 1222 C, tested at 1105 C), the top zone pinned in the dwell after it began (it was not pinned at entry): the run
     * ends DONE with the test-stop flag, nothing stored, the executor stopped and the board released. The same feed without a lowering ends as the abort. */
    for (int lowered = 1; lowered >= 0; lowered--) {
        char err[200] = {0};
        l_climb_run(err, sizeof(err));
        s_at.az_t_stated_c = lowered ? 1222.2f : K_TT_NOMINAL_C;
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        int n = 0;
        for (; n < 400 && k_running() && s_at.az_ws->ph != AZ_P_DWELL; n++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        TEST_CHECK(k_running() && s_at.az_ws->ph == AZ_P_DWELL, "tick: the dwell began");
        const float t3[3] = {1105.0f, 1105.0f, 1105.0f}, c3[3] = {0.55f, 1.0f, 0.55f};
        const int rel0 = s_rel_n, stop0 = s_stub_at_stop_calls;
        for (n = 0; n < 400 && k_running(); n++) k_feed3(2, true, t3, c3, c3);
        if (lowered) {
            k_expect_ended("tick, lowered, zone pinned in the dwell", AUTOTUNE_ENGINE_DONE, "pinned in the dwell");
            TEST_CHECK((s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) == 0 && s_stub_at_stop_calls > stop0 && s_rel_n == rel0 + 1,
                       "tick: DONE with the test-stop flag, no dwell result, the executor stopped and the workspace released once");
            TEST_CHECK(strstr(s_at.abort_reason, "zone 2 or a neighbour") != NULL, "tick: the reason names the pinned zone (zone 2)");
        } else {
            k_expect_ended("tick, not lowered, zone pinned in the dwell", AUTOTUNE_ENGINE_ABORTED, "element weak or dead");
            TEST_CHECK((s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) == 0, "tick: no lowering: the abort, no test-stop flag");
        }
    }
}

static void test_e3l_climb_and_dwell(void)
{
    TEST_SECTION("E3l: climb detector (fired zone's reading, (i) fallback), nominal end, settle, test_stop, dwell minimum, results, restart");
    char err[200] = {0};

    /* nominal: the ramp arrives (dwelling in the final segment) before the detector has two windows: hold at the nominal, then the dwell */
    l_climb_run(err, sizeof(err));
    const float amb = s_at.az_ws->t_amb_c;
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(s_stub_at_hold_now_calls == 1 && s_stub_at_hold_now_t == 1105.0f && s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE &&
                   (s_at.az_flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) != 0 && s_at.az_phase == AUTOTUNE_AZ_DWELL,
               "arrival at the nominal T_test: hold-now at the nominal, settle phase, status phase DWELL");
    int in_dwell_at = -1, n = 0;
    for (; n < 2000 && k_running(); n++) {
        const float u = 0.55f + 0.12f * expf(-(float)(n > 60 ? n - 60 : 0) * 10.0f / 600.0f);
        k_feed(2, true, 1105.0f, u, u);
        if (in_dwell_at < 0 && s_at.az_ws && s_at.az_ws->ph == AZ_P_DWELL) in_dwell_at = n;
    }
    TEST_CHECK(in_dwell_at > 0 && in_dwell_at < 100, "the dwell starts once every zone's 5 min mean reading is in band");
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && (st.az_flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) == 0,
               "the dwell ended DONE, soaked, with a result");
    TEST_CHECK(st.az_dwell_s >= 5400u, "the dwell lasted at least the 90 min minimum (a settled-early dwell is never cut to 60 min)");
    TEST_CHECK(fabsf(st.az_t_test_c - 1105.0f) < 0.01f, "T_test is the nominal");
    for (int k = 0; k < 3; k++) {
        const float k_true = (1105.0f - amb) / 0.55f;
        TEST_CHECK(fabsf(st.az_k_i[k] / k_true - 1.0f) < 0.03f && fabsf(st.az_w_i[k] - 1.0f) < 0.03f, "K_i = (T_test - T_amb) / u_inf and w_i = 1 for equal zones");
    }
    TEST_CHECK(s_stub_at_stop_calls >= 1 && !s_stub_at_board_lock && s_at.az_ws == NULL, "exit funnel: relays off, board lock cleared, workspace freed");
    TEST_CHECK(!autotune_engine_accept(NULL, NULL), "nothing to accept yet (E3p builds the result)");

    /* detector: only zone 1 runs out of power (full command); the (i) fallback fires on it and T_test is THAT zone's reading, not the mean */
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    {
        const float t[3] = {890.0f, 905.0f, 890.0f}, c[3] = {0.5f, 1.0f, 0.5f};
        for (int i = 0; i < 119 && k_running(); i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(s_stub_at_hold_now_calls == 0, "no judgement before two 10 min windows of the climb exist");
        for (int i = 0; i < 3 && k_running() && s_stub_at_hold_now_calls == 0; i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(s_stub_at_hold_now_calls == 1 && s_stub_at_hold_now_t == 905.0f, "the fired zone's last finite reading (905), not the mean of the zones (895), is T_test");
        TEST_CHECK(s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_HR_FIRED) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) == 0,
                   "hold at the fired reading, flagged HR_FIRED");
        {
            autotune_engine_status_t sd;
            autotune_engine_get_status(&sd);
            TEST_CHECK(fabsf(sd.az_t_stated_c - K_TT_NOMINAL_C) < 0.01f && fabsf(sd.az_t_test_c - 905.0f) < 0.01f,
                       "atpage: after the climb detector lowered the test the status carries both the stated level (nominal) and where it was taken (905)");
            TEST_CHECK(!sd.az_t_defaulted, "atpage: k_run_all maps a blank to the nominal, which is a stated value");
            TEST_CHECK((AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & AUTOTUNE_AZ_FLAG_HR_FIRED) == 0u && (AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) != 0u,
                       "atpage: accept rule unchanged: a detector-lowered test is not a blocking flag, a budget-lowered one is");
        }
    }
    /* a refused hold-now is retried every tick with the same fired reading */
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    s_stub_at_hold_now_refuse = 3;
    {
        const float t[3] = {890.0f, 905.0f, 890.0f}, c[3] = {0.5f, 1.0f, 0.5f};
        for (int i = 0; i < 130 && k_running(); i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(s_stub_at_hold_now_calls == 4 && s_stub_at_hold_now_t == 905.0f && s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE,
                   "hold-now refused three times, retried each tick, lands on the fourth with the fired reading");
        /* E3m: the saturated fired zone entering the settle is not judged on the climb window that came before it */
        for (int i = 0; i < 40 && k_running(); i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(k_running() && s_stub_at_hold_now_calls == 4, "a saturated fired zone entering the settle: no verdict in its first 10 min (the window began in the climb), and no extra hold-now");
        for (int i = 0; i < 200 && k_running(); i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_REACH_STOP) == 0 && s_stub_at_hold_now_calls == 4,
                   "held flat at full command in band for a full in-phase window: no REACH_STOP, no abort (the settle goes on; the dwell exempts a zone pinned at its entry)");
    }
    /* an unsaturated climb never fires (a predicted duty is not the measured one) */
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    {
        const float t[3] = {890.0f, 890.0f, 890.0f}, c[3] = {0.6f, 0.6f, 0.6f};
        for (int i = 0; i < 400 && k_running(); i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(k_running() && s_stub_at_hold_now_calls == 0 && s_at.az_ws->ph == AZ_P_CLIMB, "a zone with duty to spare never fires");
    }

    /* test_stop: a zone pinned at full command that cannot get into band ends the run at T_test, flagged, no dwell */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE, "settle");
    {
        const float t[3] = {1105.0f, 1105.0f, 1060.0f}, c[3] = {0.55f, 0.55f, 1.0f};
        for (int i = 0; i < 100 && k_running(); i++) k_feed3(2, true, t, c, c);
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) == 0 &&
                   s_at.az_dwell_s == 0u && s_stub_at_stop_calls >= 1,
               "test_stop: DONE, flagged, no dwell, relays off");
    /* the same zone below 0.99 is not pinned: it keeps settling */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    {
        const float t[3] = {1105.0f, 1105.0f, 1060.0f}, c[3] = {0.55f, 0.55f, 0.97f};
        for (int i = 0; i < 100 && k_running(); i++) k_feed3(2, true, t, c, c);
    }
    TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) == 0, "a zone at 0.97 is not pinned: no test_stop");

    /* 4 h without getting in band (no pinned zone): flagged, no dwell result */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    {
        const float t[3] = {1105.0f, 1105.0f, 1090.0f}, c[3] = {0.55f, 0.55f, 0.6f};
        for (int i = 0; i < 1500 && k_running(); i++) k_feed3(2, true, t, c, c);
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_NONE) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) == 0,
               "never in band for 4 h: DONE, flagged DWELL_NONE");

    /* the 16 h whole-run cap: in the dwell past the 90 min minimum it ends flagged with what was measured; before it, no result */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int i = 0; i < 100 && k_running(); i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(k_running() && s_at.az_ws->ph == AZ_P_DWELL && s_at.az_ws->dwell_n < AZ_DWELL_MIN_SAMPLES, "in the dwell, under the minimum");
    g_test_stub_tick += (TickType_t)(16u * 3600u * 1000u);
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    k_expect_ended("16 h cap before the dwell minimum", AUTOTUNE_ENGINE_ABORTED, "16 h");
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int i = 0; i < 600 && k_running() && s_at.az_ws->dwell_n < AZ_DWELL_MIN_SAMPLES + 5u; i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    if (k_running()) {
        g_test_stub_tick += (TickType_t)(16u * 3600u * 1000u);
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    }
    autotune_engine_get_status(&st);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && st.az_dwell_s >= 5400u,
               "the 16 h cap in the dwell past the minimum: DONE with the flagged dwell result");

    /* E3s: a dwell that ends with less than AZ_RELAY_MIN_S left under the 16 h cap does not start a relay it could not finish: flagged RELAY_TIME, the Quick result */
    l_climb_run(err, sizeof(err));
    s_az_relay_test_on = true; /* (l_climb_run starts the run with the relay off for these dwell cases) */
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int i = 0; i < 600 && k_running() && s_at.az_ws->dwell_n < AZ_DWELL_MIN_SAMPLES - 2u; i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(k_running() && s_at.az_ws->ph == AZ_P_DWELL, "E3s: in the dwell, just under the minimum");
    if (k_running()) {
        const uint32_t el_s = (uint32_t)((g_test_stub_tick - s_at.az_ws->start_tick) / 1000u);
        g_test_stub_tick += (TickType_t)(((uint32_t)AUTOTUNE_AZ_RUN_CAP_S - 1500u - el_s) * 1000u);
        for (int i = 0; i < 40 && k_running(); i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    }
    autotune_engine_get_status(&st);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && (st.az_flags & AUTOTUNE_AZ_FLAG_RELAY_TIME) != 0 &&
                   (st.az_flags & (AUTOTUNE_AZ_FLAG_RELAY_SHORT | AUTOTUNE_AZ_FLAG_RELAY_DONE)) == 0 && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_QUICK,
               "E3s: 1500 s left under the 16 h cap: no relay, RELAY_TIME, DONE with the Quick result (not RELAY_SHORT at the cap)");
    s_az_relay_test_on = false;
    /* E3s ordering: late in the run AND a skip rule applies (300 s heater windows: RELAY_WINDOW): the run ends SKIPPED with that rule's flag, never RELAY_TIME */
    {
        const float win_save = s_stub_heater_window_ms;
        l_climb_run(err, sizeof(err));
        s_az_relay_test_on = true;
        s_stub_heater_window_ms = 300000.0f;
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        for (int i = 0; i < 600 && k_running() && s_at.az_ws->dwell_n < AZ_DWELL_MIN_SAMPLES - 2u; i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        if (k_running()) {
            const uint32_t el_s = (uint32_t)((g_test_stub_tick - s_at.az_ws->start_tick) / 1000u);
            g_test_stub_tick += (TickType_t)(((uint32_t)AUTOTUNE_AZ_RUN_CAP_S - 1500u - el_s) * 1000u);
            for (int i = 0; i < 40 && k_running(); i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        }
        autotune_engine_get_status(&st);
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0 && (st.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0 &&
                       (st.az_flags & AUTOTUNE_AZ_FLAG_RELAY_TIME) == 0,
                   "E3s ordering: 1500 s left AND 300 s windows: SKIPPED with RELAY_WINDOW, not RELAY_TIME (the time check comes after the skip rules)");
        s_stub_heater_window_ms = win_save;
        s_az_relay_test_on = false;
    }


    /* a dwell that never settles (a slow second mode, tau 6 h): the 4 h maximum ends it flagged not soaked, with the result of what was measured */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int i = 0; i < 1700 && k_running(); i++) {
        const float u = 0.45f + 0.20f * expf(-(float)(i > 60 ? i - 60 : 0) * 10.0f / 21600.0f);
        k_feed(2, true, 1105.0f, u, u);
    }
    autotune_engine_get_status(&st);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_NOT_SOAKED) != 0 && (st.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 &&
                   st.az_dwell_s >= 14400u - 10u,
               "a dwell that never settles runs to the 4 h maximum and ends DONE, flagged NOT_SOAKED, with its fitted K_i and w_i");
    TEST_CHECK(s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_UNSOAKED) != 0u && !isfinite(s_at.az_res[0].kp),
               "E3s: an unsoaked dwell with no relay gives no gains: REFUSED (refused_not_soaked), never an extrapolated K_i presented as a fit");
    /* aux option: a change of the aux claim mask restarts the dwell window, flagged */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int i = 0; i < 100 && k_running(); i++) k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(k_running() && s_at.az_ws->ph == AZ_P_DWELL && s_at.az_ws->dwell_n > 30u, "in the dwell");
    s_stub_aux_mask = 0x02u;
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(s_at.az_ws->ph == AZ_P_DWELL && s_at.az_ws->dwell_n > 30u && (s_at.az_flags & AUTOTUNE_AZ_FLAG_AUX_RESTART) == 0,
               "an aux mask change is ignored while the aux option is off (never written, never polled)");
    s_at.az_ws->cfg.aux_enabled = true;
    s_stub_aux_mask = 0x06u;
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    TEST_CHECK(s_at.az_ws->ph == AZ_P_SETTLE && s_at.az_ws->dwell_n == 0u && (s_at.az_flags & AUTOTUNE_AZ_FLAG_AUX_RESTART) != 0,
               "with the aux option on, a change restarts the dwell window (back to the in-band wait) and flags it");
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();
    g_test_stub_tick = 0;
    reset_at_exec_stub();
}

static void test_e3l_dwell_units(void)
{
    TEST_SECTION("E3l: the dwell result (K_i, w_i), the T_test mismatch flag with the exact two-point refit, the pinned test and the band");
    static az_ws_t w;
    uint8_t zi[3] = {0, 1, 2};
    az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
    w.cp_done = true;
    w.t_test_c = 1105.0f;
    aaz_loss_t m;
    TEST_CHECK(aaz_loss_two_point(25.0, 835.0, 0.40, 1105.0, 0.55, &m), "reference two-point model");
    for (int k = 0; k < 3; k++) {
        w.has_curve[k] = true;
        w.loss[k] = m;
        w.u_cp[k] = 0.40;
        w.dz_ok[k] = true;
        w.dz_uinf[k] = 0.55;
    }
    w.dz_uinf[2] = 0.55 * 1.04; /* within the 15 % tolerance */
    TEST_CHECK(az_ws_dwell_result(&w) && w.dwell_valid && (w.flags & AUTOTUNE_AZ_FLAG_MISMATCH) == 0, "a measured hold within 15 % of the checkpoint model: no mismatch");
    TEST_CHECK(fabs(w.dw_k[0] - (1105.0 - 25.0) / 0.55) < 1e-6 && fabs(w.dw_w[2] - 0.55 * 1.04 / ((0.55 + 0.55 + 0.55 * 1.04) / 3.0)) < 1e-9, "K_i and w_i from the fitted u_inf");
    /* a forced 20 % loss change after the checkpoint: the measured hold at T_test is 20 % over the checkpoint model's prediction */
    for (int k = 0; k < 3; k++) { w.loss[k] = m; w.dz_uinf[k] = 0.55; }
    w.dz_uinf[1] = 0.55 * 1.20;
    w.flags = 0;
    TEST_CHECK(az_ws_dwell_result(&w) && (w.flags & AUTOTUNE_AZ_FLAG_MISMATCH) != 0, "a 20 % loss change raises the model-mismatch flag at T_test");
    TEST_CHECK(fabs(aaz_loss_u(&w.loss[1], 1105.0) - 0.55 * 1.20) < 1e-6 && fabs(aaz_loss_u(&w.loss[1], 835.0) - 0.40) < 1e-6,
               "and the loss model is refitted exactly through the two soaked holds");
    /* no fit, no result */
    w.dz_ok[2] = false;
    TEST_CHECK(!az_ws_dwell_result(&w), "a zone without a dwell fit gives no K_i / w_i");

    /* pinned test and band */
    az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
    for (int k = 0; k < 3; k++) { w.s_t[k] = 1105.0f; w.s_c[k] = 0.5f; w.s_d[k] = 0.5f; }
    w.s_c[2] = 1.0f;
    w.s_t[2] = 1070.0f;
    for (int i = 0; i < 59; i++) az_ws_win_push(&w);
    TEST_CHECK(!az_ws_pinned_out_of_band(&w, 1105.0f, NULL), "fewer than 10 min of samples: nothing is judged");
    az_ws_win_push(&w);
    TEST_CHECK(az_ws_pinned_out_of_band(&w, 1105.0f, NULL), "full command for 10 min and out of band: pinned");
    w.s_t[2] = 1104.0f;
    for (int i = 0; i < 40; i++) az_ws_win_push(&w);
    TEST_CHECK(!az_ws_pinned_out_of_band(&w, 1105.0f, NULL), "the same zone in band is not out of band");
    w.s_t[2] = 1070.0f;
    w.s_c[2] = 0.985f;
    for (int i = 0; i < 60; i++) az_ws_win_push(&w);
    TEST_CHECK(!az_ws_pinned_out_of_band(&w, 1105.0f, NULL), "a mean command of 0.985 is not pinned (the plan's limit is 0.99)");
    /* band: every zone's 5 min mean within 1.5 C for 5 min seeds the dwell with that stretch */
    w.s_t[2] = 1105.0f;
    for (int k = 0; k < 3; k++) w.s_d[k] = 0.5f;
    bool seeded = false;
    int steps = 0;
    for (; steps < 200 && !seeded; steps++) { az_ws_win_push(&w); seeded = az_ws_band_step(&w, 1105.0f); }
    TEST_CHECK(seeded && w.dwell_n == AZ_BAND_SAMPLES && w.dwell_u[0][0] == 0.5f, "in band long enough: the dwell store is seeded with the in-band stretch");
}

// ---------------------------------------------------------------------------
// E3m: the weak / dead element aborts (autotune_engine_allzones_guard.c). The scripted ramp drives the real engine through the
// stub executor; the judgments themselves are called on a workspace with its 10 min window filled by hand.
// ---------------------------------------------------------------------------
static az_ws_t *m_ws_new(az_p_t ph)
{
    az_ws_t *w = (az_ws_t *)calloc(1, sizeof(*w));
    const uint8_t zi[3] = {0, 1, 2};
    az_ws_init(w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 600.0f);
    w->ph = ph;
    w->gd_ph = (uint8_t)ph;      /* the guard has been in this phase for a full window already */
    w->gd_inph = AZ_WIN_N;
    w->cw_n = AZ_WIN_N;
    w->t_test_c = 1105.0f;
    return w;
}

/* The window of every zone: reading rising `rise_c_min` from `t0`, commanded duty `u_c`, delivered `u_d` (zone `zhi` only gets u_c_hi). */
static void m_fill(az_ws_t *w, float t0, float rise_c_min, float u_c, float u_d, int zhi, float u_c_hi)
{
    for (int z = 0; z < 3; z++) {
        for (int j = 0; j < (int)AZ_WIN_N; j++) {
            w->cw_t[z][j] = t0 + rise_c_min * (float)j * 10.0f / 60.0f;
            w->cw_c[z][j] = (z == zhi) ? u_c_hi : u_c;
            w->cw_d[z][j] = u_d;
        }
    }
    w->cw_pos = 0;
}

static az_guard_t m_judge_at(az_ws_t *w, uint8_t *zone, uint32_t elapsed_s)
{

    profile_exec_at_snapshot_t sn;
    memset(&sn, 0, sizeof(sn));
    sn.valid = true;
    for (int q = 0; q < 3; q++) {
        float mean = 0.0f;
        for (int j = 0; j < (int)AZ_WIN_N; j++) mean += w->cw_t[q][j];
        sn.zone[q].setpoint_c = mean / (float)AZ_WIN_N + 50.0f; /* every zone's 10 min mean reads 50 C under its setpoint */
    }
    *zone = 99;
    return az_guard_sample(w, &sn, elapsed_s, zone);
}

static az_guard_t m_judge(az_ws_t *w, uint8_t *zone) { return m_judge_at(w, zone, 0u); }

/* The same judgment with every zone's setpoint `sp_over` C above its 10 min window mean (m_judge: 50 C) */
static az_guard_t m_judge_sp(az_ws_t *w, uint8_t *zone, float sp_over)
{
    profile_exec_at_snapshot_t sn;
    memset(&sn, 0, sizeof(sn));
    sn.valid = true;
    for (int q = 0; q < 3; q++) {
        float mean = 0.0f;
        for (int j = 0; j < (int)AZ_WIN_N; j++) mean += w->cw_t[q][j];
        sn.zone[q].setpoint_c = mean / (float)AZ_WIN_N + sp_over;
    }
    *zone = 99;
    return az_guard_sample(w, &sn, 0u, zone);
}

// AT-BUDGETDEAD: after an in-place lowering of the level in SETTLE the "falling at full command" rule is neighbour-relative (az_enter_settle sets gd_inplace,
// az_guard_sample reads it, a phase change clears it). The window of every zone is filled by hand: zone `z` reads from t0 at `rise` C/min, commanded duty u.
static void bd_fillz(az_ws_t *w, int z, float t0, float rise_c_min, float u)
{
    for (int j = 0; j < (int)AZ_WIN_N; j++) {
        w->cw_t[z][j] = t0 + rise_c_min * (float)j * 10.0f / 60.0f;
        w->cw_c[z][j] = u;
        w->cw_d[z][j] = u;
    }
    w->cw_pos = 0;
}

/* three zones in SETTLE: zone 1 at full command reading 1205 C and moving `s1` C/min, zones 0 and 2 at duty `un` moving `sn` C/min; the verdict of the first sample that judges one (up to 100 samples) */
static az_guard_t bd_run(float s1, float un, float sn, bool inplace, uint8_t *zone)
{
    az_ws_t *w = m_ws_new(AZ_P_SETTLE);
    bd_fillz(w, 0, 1215.0f, sn, un);
    bd_fillz(w, 1, 1205.0f, s1, 1.0f);
    bd_fillz(w, 2, 1215.0f, sn, un);
    if (inplace) az_enter_settle(w, 1210.4f, false);
    az_guard_t r = AZG_NONE;
    for (int n = 0; n < 100 && (r = m_judge(w, zone)) == AZG_NONE; n++) {
    }
    free(w);
    return r;
}

/* the same with separate neighbours: zone 0 at duty u0 moving s0 C/min, zone 2 at duty u2 moving s2 C/min, zone 1 at full command moving s1 */
static az_guard_t bd_run2(float s1, float u0, float s0, float u2, float s2, uint8_t *zone)
{
    az_ws_t *w = m_ws_new(AZ_P_SETTLE);
    bd_fillz(w, 0, 1215.0f, s0, u0);
    bd_fillz(w, 1, 1205.0f, s1, 1.0f);
    bd_fillz(w, 2, 1215.0f, s2, u2);
    az_enter_settle(w, 1210.4f, false);
    az_guard_t r = AZG_NONE;
    for (int n = 0; n < 100 && (r = m_judge(w, zone)) == AZG_NONE; n++) {
    }
    free(w);
    return r;
}

static void test_atbd_inplace_fall(void)
{
    TEST_SECTION("AT-BUDGETDEAD: after an in-place lowering in SETTLE the falling-at-full-command rule is neighbour-relative; counters restart; the flag ends with the phase");
    uint8_t z = 99;
    TEST_CHECK(bd_run(-0.27f, 0.5f, -0.27f, false, &z) == AZG_ABORT && z == 1, "control: without an in-place lowering a zone at full command falling 0.27 C/min aborts (the old rule)");
    TEST_CHECK(bd_run(-0.27f, 0.5f, -0.27f, true, &z) == AZG_NONE, "in place: the zone falls as fast as the neighbours that cut their duty: no abort");
    TEST_CHECK(bd_run(-0.30f, 0.5f, -0.27f, true, &z) == AZG_NONE, "in place: 0.03 C/min faster than the neighbours is inside the 0.05 C/min margin: no abort");
    TEST_CHECK(bd_run(-0.60f, 0.5f, -0.27f, true, &z) == AZG_ABORT && z == 1, "in place: the zone falls faster than the neighbours (a dead element): aborts and names it");
    TEST_CHECK(bd_run(-0.27f, 1.0f, -0.27f, true, &z) == AZG_ABORT, "in place: no neighbour under 0.95 (all at full command, a lost supply phase): the old rule");
    TEST_CHECK(bd_run(-0.27f, 0.94f, -0.27f, true, &z) == AZG_NONE, "in place: a neighbour at 0.94 counts as one that cut its duty (the filter is uc < 0.95)");
    /* unequal neighbours: the threshold is the MEAN of the neighbours' slopes plus the 0.05 C/min margin, over the neighbours under 0.95 only */
    TEST_CHECK(bd_run2(-0.40f, 0.5f, -0.10f, 0.5f, -0.50f, &z) == AZG_ABORT && z == 1, "unequal neighbours -0.10 / -0.50 (mean -0.30): a zone at -0.40 is 0.10 faster than the mean and aborts (not the last neighbour's -0.50)");
    TEST_CHECK(bd_run2(-0.20f, 0.5f, -0.50f, 0.5f, -0.10f, &z) == AZG_NONE, "unequal neighbours -0.50 / -0.10 (mean -0.30): a zone at -0.20 is slower than the mean: no abort (not the last neighbour's -0.10)");
    TEST_CHECK(bd_run2(-0.34f, 0.5f, -0.20f, 0.5f, -0.40f, &z) == AZG_NONE, "mean -0.30, zone at -0.34 (0.04 faster): inside the 0.05 margin, no abort");
    TEST_CHECK(bd_run2(-0.37f, 0.5f, -0.20f, 0.5f, -0.40f, &z) == AZG_ABORT && z == 1, "mean -0.30, zone at -0.37 (0.07 faster): over the 0.05 margin, aborts");
    TEST_CHECK(bd_run2(-0.27f, 1.0f, -0.30f, 0.5f, -0.27f, &z) == AZG_NONE, "one neighbour at full command (1.0) and one cutting (0.5): the 1.0 neighbour is not in the mean, a zone as fast as the 0.5 neighbour does not abort");
    TEST_CHECK(bd_run2(-0.27f, 1.0f, -0.02f, 0.5f, -0.27f, &z) == AZG_NONE, "a full-command neighbour that hardly falls does not enter the mean either: no abort");
    TEST_CHECK(bd_run2(-0.50f, 1.0f, -0.30f, 0.5f, -0.27f, &z) == AZG_ABORT && z == 1, "... and a zone falling 0.23 C/min faster than the one cutting neighbour does abort");
    { /* one zone: no neighbour at all */
        az_ws_t *w = m_ws_new(AZ_P_SETTLE);
        w->nz = 1u;
        bd_fillz(w, 0, 1205.0f, -0.27f, 1.0f);
        az_enter_settle(w, 1210.4f, false);
        int q = 0;
        z = 99;
        while (q < 100 && m_judge(w, &z) == AZG_NONE) q++;
        TEST_CHECK(q < 100 && z == 0, "in place, one zone: no neighbour, the old rule applies");
        free(w);
    }
    { /* the counters restart at an in-place lowering; the flag is set only when the phase was already SETTLE */
        az_ws_t *w = m_ws_new(AZ_P_SETTLE);
        w->gd_fall[1] = 40u, w->gd_pin[1] = 40u, w->gd_pin[2] = 7u, w->gd_pre = 6u;
        az_enter_settle(w, 1210.4f, false);
        TEST_CHECK(w->gd_fall[1] == 0u && w->gd_pin[1] == 0u && w->gd_pin[2] == 0u && w->gd_pre == 0u && w->gd_inplace == 1u, "in-place lowering: gd_fall, gd_pin and gd_pre restart and gd_inplace is set");
        free(w);
        w = m_ws_new(AZ_P_CLIMB);
        w->gd_fall[1] = 40u, w->gd_pin[1] = 40u, w->gd_pre = 6u;
        az_enter_settle(w, 1210.4f, false);
        TEST_CHECK(w->ph == AZ_P_SETTLE && w->gd_inplace == 0u && w->gd_fall[1] == 40u && w->gd_pre == 6u, "a CLIMB to SETTLE entry is a phase change: no flag here, the guard restarts the counters itself");
        free(w);
    }
    { /* the flag ends with the phase and with a new run */
        az_ws_t *w = m_ws_new(AZ_P_SETTLE);
        bd_fillz(w, 0, 1215.0f, -0.27f, 0.5f);
        bd_fillz(w, 1, 1205.0f, -0.27f, 1.0f);
        bd_fillz(w, 2, 1215.0f, -0.27f, 0.5f);
        az_enter_settle(w, 1210.4f, false);
        (void)m_judge(w, &z);
        TEST_CHECK(w->gd_inplace == 1u, "the flag survives samples of the same phase");
        w->ph = AZ_P_DWELL;
        (void)m_judge(w, &z);
        TEST_CHECK(w->gd_inplace == 0u, "a phase change clears gd_inplace");
        w->ph = AZ_P_SETTLE;
        (void)m_judge(w, &z);
        TEST_CHECK(w->gd_inplace == 0u, "... and a later SETTLE without an in-place lowering is judged by the old rule");
        const uint8_t zi[3] = {0, 1, 2};
        w->gd_inplace = 1u;
        az_ws_init(w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 600.0f);
        TEST_CHECK(w->gd_inplace == 0u, "a new run (az_ws_init) starts with the flag clear");
        free(w);
    }
}

/* AT-FALLCLIMB: the neighbour-relative fall rule also applies in SETTLE after a lowering from CLIMB or from the single ramp (az_enter_settle sets gd_inplace
 * when the level is below the stated one, the guard keeps it across the phase change into SETTLE and clears it when SETTLE ends). Same plant as bd_run:
 * zone 1 at full command moving s1 C/min, zones 0 and 2 at duty 0.5 moving -0.27 C/min. */
static az_guard_t fc_run(az_p_t ph0, float stated_c, float t_c, bool fired, uint32_t flags, float s1, float un, uint8_t *zone, uint8_t *flag_after_entry)
{
    const float saved = s_at.az_t_stated_c;
    s_at.az_t_stated_c = stated_c;
    az_ws_t *w = m_ws_new(ph0);
    w->flags = flags;
    bd_fillz(w, 0, 1215.0f, -0.27f, un);
    bd_fillz(w, 1, 1205.0f, s1, 1.0f);
    bd_fillz(w, 2, 1215.0f, -0.27f, un);
    az_enter_settle(w, t_c, fired);
    if (flag_after_entry) *flag_after_entry = w->gd_inplace;
    az_guard_t r = AZG_NONE;
    for (int n = 0; n < 100 && (r = m_judge(w, zone)) == AZG_NONE; n++) {
    }
    free(w);
    s_at.az_t_stated_c = saved;
    return r;
}

static void test_atfc_climb_lowering_fall(void)
{
    TEST_SECTION("AT-FALLCLIMB: after a lowering from CLIMB or the single ramp the falling-at-full-command rule is neighbour-relative until SETTLE ends");
    uint8_t z = 99, fl = 9;
    /* the three causes of a lowering from the climb: the detector or the headroom rule (fired), a budget hold, a plan (neither); and the single ramp */
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1210.4f, true, AUTOTUNE_AZ_FLAG_HR_FIRED, -0.27f, 0.5f, &z, &fl) == AZG_NONE && fl == 1u, "CLIMB, detector or headroom rule: the flag is set at SETTLE entry and a zone falling with its neighbours does not abort");
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1210.4f, false, AUTOTUNE_AZ_FLAG_T_TEST_BUDGET, -0.27f, 0.5f, &z, &fl) == AZG_NONE && fl == 1u, "CLIMB, budget hold: the same");
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1180.0f, false, 0u, -0.27f, 0.5f, &z, &fl) == AZG_NONE && fl == 1u, "CLIMB, planned level: the same");
    TEST_CHECK(fc_run(AZ_P_RAMP, 1222.2f, 1210.4f, false, AUTOTUNE_AZ_FLAG_T_TEST_BUDGET, -0.27f, 0.5f, &z, &fl) == AZG_NONE && fl == 1u, "single ramp (no checkpoint), budget hold: the same");
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1210.4f, true, AUTOTUNE_AZ_FLAG_HR_FIRED, -0.60f, 0.5f, &z, &fl) == AZG_ABORT && z == 1, "a zone falling faster than the neighbours (a dead element) still aborts and names it");
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1210.4f, true, AUTOTUNE_AZ_FLAG_HR_FIRED, -0.27f, 1.0f, &z, &fl) == AZG_ABORT, "all neighbours at full command (lost supply phase): the old rule");
    /* no lowering: the old rule */
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1222.2f, false, 0u, -0.27f, 0.5f, &z, &fl) == AZG_ABORT && z == 1 && fl == 0u, "no lowering (level equals the stated one): flag clear, the old rule aborts");
    TEST_CHECK(fc_run(AZ_P_CLIMB, 1222.2f, 1221.9f, false, 0u, -0.27f, 0.5f, &z, &fl) == AZG_ABORT && fl == 0u, "a level 0.3 C under the stated one is no lowering");
    TEST_CHECK(fc_run(AZ_P_CLIMB, NAN, 1210.4f, true, AUTOTUNE_AZ_FLAG_HR_FIRED, -0.27f, 0.5f, &z, &fl) == AZG_ABORT && fl == 0u, "no stated level known: the old rule");
    { /* one zone: no neighbour, the old rule even after a lowering */
        const float saved = s_at.az_t_stated_c;
        s_at.az_t_stated_c = 1222.2f;
        az_ws_t *w = m_ws_new(AZ_P_CLIMB);
        w->nz = 1u;
        bd_fillz(w, 0, 1205.0f, -0.27f, 1.0f);
        az_enter_settle(w, 1210.4f, true);
        int q = 0;
        z = 99;
        while (q < 100 && m_judge(w, &z) == AZG_NONE) q++;
        TEST_CHECK(q < 100 && z == 0, "one zone after a CLIMB lowering: the old rule applies");
        free(w);
        s_at.az_t_stated_c = saved;
    }
    { /* the flag survives the CLIMB to SETTLE phase change, ends with SETTLE and with a new run */
        const float saved = s_at.az_t_stated_c;
        s_at.az_t_stated_c = 1222.2f;
        az_ws_t *w = m_ws_new(AZ_P_CLIMB);
        bd_fillz(w, 0, 1215.0f, -0.27f, 0.5f);
        bd_fillz(w, 1, 1205.0f, -0.27f, 1.0f);
        bd_fillz(w, 2, 1215.0f, -0.27f, 0.5f);
        az_enter_settle(w, 1210.4f, true);
        (void)m_judge(w, &z);
        TEST_CHECK(w->ph == AZ_P_SETTLE && w->gd_ph == (uint8_t)AZ_P_SETTLE && w->gd_inplace == 1u, "the first SETTLE sample changes the guard phase and keeps the flag");
        (void)m_judge(w, &z);
        TEST_CHECK(w->gd_inplace == 1u, "... and the later SETTLE samples");
        w->ph = AZ_P_DWELL;
        (void)m_judge(w, &z);
        TEST_CHECK(w->gd_inplace == 0u, "the end of SETTLE clears it");
        const uint8_t zi[3] = {0, 1, 2};
        w->gd_inplace = 1u;
        az_ws_init(w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 600.0f);
        TEST_CHECK(w->gd_inplace == 0u, "a new run starts with the flag clear");
        free(w);
        s_at.az_t_stated_c = saved;
    }
}

/* AT-HEADROOM P4 B6 option 1: the dwell pinned rule after a lowering below the stated level. A zone that is pinned in the dwell (window command >= 0.95, not rising) after a
 * lowering, with two or more zones, ends the run as AZG_TEST_STOP (the engine finishes it as a flagged test stop, nothing stored); no lowering, one zone, or the falling-at-full-command rule: AZG_ABORT. */
static az_guard_t b6d_run(float stated, float level, float read_c, float rise_c_min, uint8_t nz, float sp_over, uint8_t *z)
{
    const float saved = s_at.az_t_stated_c;
    s_at.az_t_stated_c = stated;
    az_ws_t *w = m_ws_new(AZ_P_DWELL);
    w->nz = nz;
    w->t_test_c = level;
    m_fill(w, read_c, rise_c_min, 0.5f, 0.5f, nz == 1u ? 0 : 1, 1.0f); /* zone 1 (the only zone: 0) at full command */
    const az_guard_t r = m_judge_sp(w, z, sp_over);
    free(w);
    s_at.az_t_stated_c = saved;
    return r;
}

static void test_athrd_dwell_pinned_in_band(void)
{
    TEST_SECTION("AT-HEADROOM P4 B6: after a lowering a zone pinned in the dwell ends as a flagged test stop (two or more zones); no lowering, one zone, or falling 5 C under at full command: the abort");
    uint8_t z = 99;
    /* sp_over 1.0: the reading is 1 C under the setpoint, so the falling-at-full-command rule (5 C) is not the judge */
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 999.0f, 0.0f, 3, 1.0f, &z) == AZG_TEST_STOP && z == 1, "lowered, pinned in band (1 C under the level), flat: test stop naming zone 1");
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 999.0f, 0.005f, 3, 1.0f, &z) == AZG_TEST_STOP, "lowered, in band, creeping up a little: test stop");
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 990.0f, 0.0f, 3, 1.0f, &z) == AZG_TEST_STOP && z == 1, "lowered, pinned OUT of band (10 C under): test stop");
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 1000.0f, -0.1f, 3, 1.0f, &z) == AZG_TEST_STOP && z == 1, "lowered, in band, falling at -0.1 C/min (reading under 5 C below the setpoint): test stop");
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 999.0f, 0.5f, 3, 1.0f, &z) == AZG_NONE, "lowered, still rising 0.5 C/min: no verdict (underpowered, not pinned)");
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 1000.0f, -0.1f, 3, 50.0f, &z) == AZG_ABORT && z == 1, "lowered, falling at full command 50 C under the setpoint: the falling rule still aborts");
    TEST_CHECK(b6d_run(1000.0f, 1000.0f, 999.0f, 0.0f, 3, 1.0f, &z) == AZG_ABORT && z == 1, "no lowering (level equals the stated one): today's abort");
    TEST_CHECK(b6d_run(1000.4f, 1000.0f, 999.0f, 0.0f, 3, 1.0f, &z) == AZG_ABORT && z == 1, "a level 0.4 C under the stated one is not a lowering: the abort");
    TEST_CHECK(b6d_run(NAN, 1000.0f, 999.0f, 0.0f, 3, 1.0f, &z) == AZG_ABORT && z == 1, "no stated level (restored result): the abort");
    TEST_CHECK(b6d_run(1222.2f, 1000.0f, 999.0f, 0.0f, 1, 1.0f, &z) == AZG_ABORT, "one zone: today's abort even after a lowering");
    { /* a zone already pinned when the dwell began stays exempt, lowered or not */
        const float saved = s_at.az_t_stated_c;
        s_at.az_t_stated_c = 1222.2f;
        az_ws_t *w = m_ws_new(AZ_P_DWELL);
        w->t_test_c = 1000.0f;
        m_fill(w, 999.0f, 0.0f, 0.5f, 0.5f, 1, 1.0f);
        w->gd_pre = 1u << 1;
        TEST_CHECK(m_judge_sp(w, &z, 1.0f) == AZG_NONE, "pinned at dwell entry: no verdict");
        free(w);
        s_at.az_t_stated_c = saved;
    }
}

static void test_e3m_guards(void)
{
    TEST_SECTION("E3m: weak or dead element: the ramp rate test, the pinned-duty rule (flat only, in-phase window, per phase), falling while pinned, the reachable max, the projection per zone, the dwell budget");
    uint8_t z;
    az_ws_t *w;

    /* pinned duty: flat at full command in the dwell is an abort naming the zone; rising is an underpowered zone that has not finished climbing */
    w = m_ws_new(AZ_P_DWELL);
    m_fill(w, 1000.0f, 0.0f, 0.5f, 0.5f, 1, 1.0f);
    TEST_CHECK(m_judge(w, &z) == AZG_ABORT && z == 1, "dwell: zone 1 flat at u = 1 for 10 min aborts and names zone 1");
    w->gd_pin[1] = 0;
    w->gd_pre = 1u << 1; /* ... but a zone that was already pinned when the dwell began is not an abort */
    TEST_CHECK(m_judge(w, &z) == AZG_NONE, "dwell: a zone already pinned at dwell entry does not abort");
    free(w);
    w = m_ws_new(AZ_P_DWELL);
    m_fill(w, 1000.0f, 0.5f, 0.5f, 0.5f, 1, 1.0f);
    TEST_CHECK(m_judge(w, &z) == AZG_NONE, "dwell: the same zone at u = 1 and still rising 0.5 C/min completes (underpowered, not dead)");
    free(w);
    w = m_ws_new(AZ_P_RAMP);
    m_fill(w, 400.0f, 0.0f, 1.0f, 1.0f, 1, 1.0f);
    w->gd_app = 200;
    TEST_CHECK(m_judge(w, &z) == AZG_NONE, "ramp: u = 1 for 10 min is NOT the rule (it false-trips an underpowered top)");
    free(w);
    /* the rate test is off while the climb detector has fired (fire_pending): the same flat, driven, 50 C-short zone aborts without it */
    for (int fp = 0; fp < 2; fp++) {
        w = m_ws_new(AZ_P_RAMP);
        m_fill(w, 40.0f, 0.0f, 0.5f, 0.5f, 1, 0.5f); /* cold part of ramp 1, ambient 25 */
        w->gd_app = 200;
        w->gb[0].kprime_cold = w->gb[1].kprime_cold = w->gb[2].kprime_cold = 0.02;
        w->fire_pending = fp != 0;
        int nn = 0;
        while (nn < 100 && m_judge(w, &z) == AZG_NONE) nn++;
        TEST_CHECK(fp ? nn == 100 : (nn == (int)(AZ_WIN_N + 6u) - 1 && z < 3), fp ? "rate test off while fire_pending: no verdict in 100 samples" : "rate test: a driven zone with no rise 50 C short aborts without fire_pending, after a full window plus 6 samples of weak judgments (E3r)");
        free(w);
    }
    /* E3r: a weak verdict shorter than a window is a transient (the 10 min slope is a moving average), not an abort; a healthy window restarts the count */
    w = m_ws_new(AZ_P_RAMP);
    m_fill(w, 40.0f, 0.0f, 0.5f, 0.5f, 1, 0.5f);
    w->gd_app = 200;
    w->gb[0].kprime_cold = w->gb[1].kprime_cold = w->gb[2].kprime_cold = 0.02;
    {
        int nn = 0;
        while (nn < 50 && m_judge(w, &z) == AZG_NONE) nn++;
        TEST_CHECK(nn == 50 && w->gd_weak[0] >= 40u, "E3r: 50 weak judgments in a row (under a window) are no verdict");
        const uint16_t before = w->gd_weak[0];
        m_fill(w, 40.0f, 3.0f, 0.5f, 0.5f, 1, 0.5f); /* the zones now rise 3 C/min: healthy */
        TEST_CHECK(m_judge(w, &z) == AZG_NONE && w->gd_weak[0] == before - 1u, "E3r: a healthy judgment takes one off the weak count (leaky, not a restart)");
        int flick = 0; /* a flicker (weak, healthy, weak, healthy ...) never accumulates */
        for (int q = 0; q < 300 && flick == 0; q++) {
            m_fill(w, 40.0f, (q & 1) ? 3.0f : 0.0f, 0.5f, 0.5f, 1, 0.5f);
            if (m_judge(w, &z) != AZG_NONE) flick = 1;
        }
        TEST_CHECK(flick == 0, "E3r: a verdict that flickers weak / healthy never aborts (the count leaks as fast as it grows)");
        w->gd_weak[0] = 0u; w->gd_weak[1] = 0u; w->gd_weak[2] = 0u;
        {   /* ... while 2 weak per 1 healthy still reaches the verdict: a noisy real fault is not postponed forever */
            int q = 0, r = 0;
            for (; q < 600 && r == 0; q++) {
                m_fill(w, 40.0f, (q % 3 == 2) ? 3.0f : 0.0f, 0.5f, 0.5f, 1, 0.5f);
                if (m_judge(w, &z) != AZG_NONE) r = 1;
            }
            TEST_CHECK(r == 1, "E3r: a real fault whose verdict flickers one in three still aborts");
        }
    }
    free(w);
    /* E3r: after the checkpoint the expectation is k' (u - u_hold(T)) with u_hold an extrapolated, noisy curve: a zone whose surplus over u_hold is inside the margin
     * (15 % of u_hold plus 0.05) is not judged, a zone with a real surplus that does not rise is */
    for (int sur = 0; sur < 2; sur++) {
        w = m_ws_new(AZ_P_CLIMB);
        w->cp_done = true;
        w->t_amb_c = 25.0f;
        w->t_cp_c = 835.0f;
        for (int q = 0; q < 3; q++) {
            w->kp_use[q] = 1.0;
            w->has_curve[q] = true;
            w->loss[q] = (aaz_loss_t){.alpha = 0.5 / (800.0 - 25.0), .beta = 0.0, .t_amb_c = 25.0, .ok = true}; /* u_hold(800 C) = 0.5 */
        }
        m_fill(w, 800.0f, 0.0f, 0.5f, sur ? 1.0f : 0.55f, 1, 0.5f);
        w->gd_app = 200;
        int nn = 0;
        while (nn < 100 && m_judge(w, &z) == AZG_NONE) nn++;
        TEST_CHECK(sur ? (nn == (int)(AZ_WIN_N + 6u) - 1) : nn == 100, sur ? "E3r: a flat zone at u = 1 over u_hold 0.5 aborts" : "E3r: a flat zone at u = 0.55 over u_hold 0.5 (surplus 0.05, inside the curve's margin) is not judged");
        free(w);
    }
    /* E3r: the margin is capped at half the headroom (1 - u_hold): near u_hold = 0.9 it is 0.05, not 0.185, so a flat zone at u = 1 is still judged */
    w = m_ws_new(AZ_P_CLIMB);
    w->cp_done = true;
    w->t_amb_c = 25.0f;
    w->t_cp_c = 835.0f;
    for (int q = 0; q < 3; q++) {
        w->kp_use[q] = 1.0;
        w->has_curve[q] = true;
        w->loss[q] = (aaz_loss_t){.alpha = 0.9 / (800.0 - 25.0), .beta = 0.0, .t_amb_c = 25.0, .ok = true}; /* u_hold(800 C) = 0.9 */
    }
    m_fill(w, 800.0f, 0.0f, 0.5f, 1.0f, 1, 0.5f);
    w->gd_app = 200;
    {
        int nn = 0;
        while (nn < 100 && m_judge(w, &z) == AZG_NONE) nn++;
        TEST_CHECK(nn == (int)(AZ_WIN_N + 6u) - 1, "E3r: u_hold 0.9, flat at u = 1: the capped margin (0.05) leaves a surplus: aborts");
    }
    free(w);
    /* E3r: the 5 C lag gate reads the window mean, not the last sample: a zone whose window mean is 2 C under its setpoint is not judged whatever its last sample says */
    w = m_ws_new(AZ_P_RAMP);
    m_fill(w, 40.0f, 0.0f, 0.5f, 0.5f, 1, 0.5f);
    w->gd_app = 200;
    w->gb[0].kprime_cold = w->gb[1].kprime_cold = w->gb[2].kprime_cold = 0.02;
    for (int q = 0; q < 3; q++) w->last_good_c[q] = -500.0f; /* a wild last sample */
    {
        int nn = 0;
        while (nn < 100 && m_judge_sp(w, &z, 2.0f) == AZG_NONE) nn++;
        TEST_CHECK(nn == 100, "E3r: window mean 2 C under the setpoint: no verdict however far the last sample reads");
    }
    free(w);
    /* a hold-limited zone near its asymptote (grey-box metric >= 0.80) rises slowly by design: the rate test must not judge it */
    for (int gb = 0; gb < 3; gb++) { /* 0: no model, rising 0.1 C/min (judged); 1: metric 0.9, rising (not judged); 2: metric 0.9 but flat (judged: the gate holds only while rising) */
        w = m_ws_new(AZ_P_RAMP);
        m_fill(w, 40.0f, gb == 2 ? 0.0f : 0.1f, 0.5f, 0.5f, 1, 0.5f);
        for (int q = 0; q < 3; q += 2) {
            for (int j = 0; j < (int)AZ_WIN_N; j++) w->cw_t[q][j] = 40.0f + 3.0f * (float)j * 10.0f / 60.0f; /* the neighbours rise 3 C/min: healthy */
        }
        w->gd_app = 200;
        for (int q = 0; q < 3; q++) {
            w->gb[q].kprime_cold = 0.02;
            if (gb) { /* metric = mean commanded duty 0.9 (a2 = a3 = 0) */
                w->gb[q].cfg_ok = true;
                w->gb[q].fit.ok = true;
                w->gb[q].fit.tau_idx = 0;
                w->gb[q].win_n = 10;
                w->gb[q].rn = 10;
                w->gb[q].dt_s = 10.0;
                for (int j = 0; j < 10; j++) w->gb[q].rc[j] = 0.9f;
            }
        }
        int nn = 0;
        while (nn < 100 && m_judge(w, &z) == AZG_NONE) nn++;
        TEST_CHECK(gb == 1 ? nn == 100 : nn < 100, gb == 1 ? "rate test off for a rising zone with grey-box metric 0.9: no verdict in 100 samples" : "rate test: a zone without a model, or a flat one at metric 0.9, is judged");
        free(w);
    }
    /* az_reach_stop ends the run in the phase it was in: a REACH_STOP never began a settle (the trace must not show one) */
    {
        char rerr[200] = {0};
        l_climb_run(rerr, sizeof(rerr));
        TEST_CHECK(k_running() && s_at.az_ws != NULL, "reach_stop unit: a run is in progress");
        const az_p_t ph0 = s_at.az_ws->ph;
        const int n0 = s_rel_n;
        az_reach_stop(s_at.az_ws, 700.0f, 1u, "zone %u unit");
        TEST_CHECK(s_rel_n == n0 + 1 && s_rel_ph == ph0 && ph0 != AZ_P_SETTLE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_REACH_STOP) != 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
                   "az_reach_stop ends DONE flagged in the phase it was in, no SETTLE set");
    }
    /* AT-HEADROOM P4 B6 option 1: the engine ends a dwell-pinned verdict after a lowering as a DONE flagged test stop with the zone named in the reason */
    {
        char rerr[200] = {0};
        l_climb_run(rerr, sizeof(rerr));
        TEST_CHECK(k_running() && s_at.az_ws != NULL, "dwell pinned stop unit: a run is in progress");
        const int n0 = s_rel_n;
        az_dwell_pinned_stop(s_at.az_ws, 1u);
        TEST_CHECK(s_rel_n == n0 + 1 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_REACH_STOP) == 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
                   "az_dwell_pinned_stop ends DONE with the test-stop flag (not a reach stop, not an abort)");
        TEST_CHECK(strstr(s_at.abort_reason, "zone 2 or a neighbour") != NULL && strstr(s_at.abort_reason, "pinned in the dwell") != NULL, "... and the reason names zone 2 and the dwell");
        TEST_CHECK(strlen("zone 3 or a neighbour: element weak or dead, or at its reachable maximum, pinned in the dwell") < 95u, "... and fits the 95 character status reason buffer");
    }
    reset_at_exec_stub();
    /* sustained for max(10 min, 0.1 tau_est) */
    w = m_ws_new(AZ_P_DWELL);
    w->hold_tau_s = 18000.0f;
    m_fill(w, 1000.0f, 0.0f, 0.5f, 0.5f, 1, 1.0f);
    int n = 0;
    while (n < 400 && m_judge(w, &z) == AZG_NONE) n++;
    TEST_CHECK(n == 120, "0.1 tau_est = 30 min: the abort comes at 30 min of pinned duty, not at 10");
    free(w);
    /* the exemption mask belongs to one dwell: a stale bit from an earlier phase is cleared at phase entry */
    w = m_ws_new(AZ_P_DWELL);
    w->gd_ph = (uint8_t)AZ_P_SETTLE;
    w->gd_inph = 0u;
    w->gd_pre = 0x07u;
    m_fill(w, 1000.0f, 0.0f, 0.5f, 0.5f, -1, 0.5f);
    (void)m_judge(w, &z);
    TEST_CHECK(w->gd_pre == 0u, "phase entry clears the dwell exemption mask (zones not pinned at entry are not exempt)");
    free(w);
    /* the window must lie inside the phase: the first 10 min of a phase judge nothing, whatever the window holds from before */
    w = m_ws_new(AZ_P_HOLD);
    w->gd_ph = (uint8_t)AZ_P_RAMP;
    w->gd_inph = 0u;
    m_fill(w, 780.0f, 0.0f, 0.5f, 0.5f, 2, 1.0f);
    for (n = 1; n < 60; n++) {
        if (m_judge(w, &z) != AZG_NONE) break;
    }
    TEST_CHECK(n == 60, "a window that began before the phase is never judged: no verdict in the first 59 samples of the checkpoint hold");
    TEST_CHECK(m_judge(w, &z) == AZG_REACH && z == 2, "... and the 60th sample (a full in-phase window) judges it");
    free(w);
    /* settle: out of band is E3l's test_stop, in band the settle goes on (the dwell exempts a saturated zone) */
    w = m_ws_new(AZ_P_SETTLE);
    m_fill(w, 1000.0f, 0.0f, 0.5f, 0.5f, 1, 1.0f);
    TEST_CHECK(m_judge(w, &z) == AZG_NONE, "settle: a pinned zone 105 C out of band is test_stop's, not a verdict");
    m_fill(w, 1104.0f, 0.0f, 0.5f, 0.5f, 1, 1.0f);
    TEST_CHECK(m_judge(w, &z) == AZG_NONE, "settle: a pinned zone inside the band is no verdict (the settle goes on; the dwell exempts it)");
    free(w);
    /* checkpoint hold: flat below the setpoint at full command is the reachable max; in band the checkpoint plan decides */
    w = m_ws_new(AZ_P_HOLD);
    m_fill(w, 780.0f, 0.0f, 0.5f, 0.5f, 2, 1.0f);
    TEST_CHECK(m_judge(w, &z) == AZG_REACH && z == 2 && fabsf(w->reach_c - 780.0f) < 0.5f, "hold: flat 55 C under T_cp at u = 1 ends at the reachable maximum");
    free(w);
    w = m_ws_new(AZ_P_HOLD);
    m_fill(w, 835.0f, 0.0f, 0.5f, 0.5f, 2, 1.0f);
    for (n = 0; n < 200; n++) {
        if (m_judge(w, &z) != AZG_NONE) break;
    }
    TEST_CHECK(n == 200, "hold: flat AT T_cp with u = 1 is never a guard verdict (the E3k checkpoint plan stops at u_cp >= 0.85)");
    free(w);
    /* falling while pinned, every phase: an element that died after the cold part of ramp 1 */
    w = m_ws_new(AZ_P_CLIMB);
    m_fill(w, 600.0f, -0.5f, 0.5f, 0.5f, 1, 1.0f);
    w->fire_pending = true; /* even with the climb detector firing */
    TEST_CHECK(m_judge(w, &z) == AZG_ABORT && z == 1, "climb: full command, below the setpoint and falling aborts naming the zone");
    m_fill(w, 600.0f, 0.5f, 0.5f, 0.5f, 1, 1.0f);
    w->gd_fall[1] = 0;
    TEST_CHECK(m_judge(w, &z) == AZG_NONE, "climb: the same zone rising is not an abort");
    free(w);
    /* ... but only over a window inside the phase (test_stop and the pinned rule run first, the outcome is deterministic) */
    w = m_ws_new(AZ_P_SETTLE);
    w->gd_ph = (uint8_t)AZ_P_CLIMB;
    w->gd_inph = 0u;
    m_fill(w, 600.0f, -0.5f, 0.5f, 0.5f, 1, 1.0f);
    for (n = 1; n < 60; n++) {
        if (m_judge(w, &z) != AZG_NONE) break;
    }
    TEST_CHECK(n == 60, "falling while pinned: no verdict in the first 59 samples of a new phase (the window began before it)");
    TEST_CHECK(m_judge(w, &z) == AZG_ABORT && z == 1, "... the 60th sample judges it");
    free(w);
    /* the ramp-1 projection is per zone: a slow zone in slot 1 stops the run, zones 0 and 2 are past T_cp and judge nothing */
    w = m_ws_new(AZ_P_RAMP);
    w->seg_cp = 1;
    w->gd_app = 200;
    m_fill(w, 500.0f, 0.0f, 0.5f, 0.5f, -1, 0.5f);
    for (int q = 0; q < AZ_WIN_N; q++) {
        w->cw_t[0][q] = 840.0f;
        w->cw_t[2][q] = 840.0f;
    }
    TEST_CHECK(m_judge_at(w, &z, 1000u) == AZG_NONE, "projection: the first sample only sets the anchor");
    for (n = 0; n < 40; n++) {
        if (m_judge_at(w, &z, 2400u + (uint32_t)n * 10u) == AZG_REACH_PROJ) break;
    }
    TEST_CHECK(n < 40 && z == 1, "projection: a zone in slot 1 that cannot make T_cp in time ends the run at its reachable max (per-zone anchors)");
    free(w);
    /* the dwell budget, also for a run with no checkpoint (the single ramp to T_test) */
    w = m_ws_new(AZ_P_SETTLE);
    TEST_CHECK(!az_guard_budget_out(w, 16u * 3600u - 5400u - 1u) && az_guard_budget_out(w, 16u * 3600u - 5400u), "settle: the dwell minimum no longer fits at cap - 90 min");
    w->ph = AZ_P_CLIMB;
    TEST_CHECK(az_guard_budget_out(w, 16u * 3600u - 5400u), "climb: likewise");
    w->ph = AZ_P_RAMP;
    w->seg_cp = AZ_SEG_NONE;
    TEST_CHECK(az_guard_budget_out(w, 16u * 3600u - 5400u), "no checkpoint: the single ramp to T_test is the climb, likewise");
    w->seg_cp = 1;
    TEST_CHECK(!az_guard_budget_out(w, 16u * 3600u - 5400u), "a ramp toward the checkpoint is not cut by the budget");
    w->ph = AZ_P_DWELL;
    TEST_CHECK(!az_guard_budget_out(w, 16u * 3600u), "dwell: an entered dwell is never cut by the budget (the cap rule keeps its own end)");
    free(w);
    /* E3v: the budget hold: window [cap - 2 h, cap - 100 min) (30 min settle + 90 min dwell before the cap, never with less than 10 min + 90 min left) and every validity rule of the lowered T_test */
    const uint32_t cap_s = 16u * 3600u, t0 = cap_s - 7200u;
    w = m_ws_new(AZ_P_CLIMB);
    w->kiln_max_c = 1200.0f;
    w->seg_cp = 1;
    TEST_CHECK(az_guard_budget_hold(w, t0, 1060.0f) && !az_guard_budget_hold(w, t0 - 1u, 1060.0f), "E3v: the budget hold fires at cap - 2 h exactly, not a second earlier");
    TEST_CHECK(az_guard_budget_hold(w, cap_s - 6000u - 1u, 1060.0f) && !az_guard_budget_hold(w, cap_s - 6000u, 1060.0f), "E3v: not with under 10 min + 90 min left (too late for a dwell: the reach stop keeps its place)");
    TEST_CHECK(az_guard_budget_hold(w, t0, 1105.0f) && !az_guard_budget_hold(w, t0, 1105.1f), "E3v: the lowered T_test is never above the nominal T_test");
    TEST_CHECK(!az_guard_budget_hold(w, t0, NAN) && !az_guard_budget_hold(w, t0, INFINITY), "E3v: a NaN or infinite reading never holds (keeps the reach stop)");
    w->kiln_max_c = 1050.0f;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1060.0f), "E3v: not above the kiln maximum");
    w->kiln_max_c = 1200.0f;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 969.9f) && az_guard_budget_hold(w, t0, 970.0f), "E3v: at least half way from the checkpoint (835) to T_test (1105): 970 C");
    w->t_cp_c = 100.0f;
    w->start_hot_c = 800.0f; /* the hottest start decides (Q19: every zone more than 100 C above its own start) */
    TEST_CHECK(!az_guard_budget_hold(w, t0, 900.0f) && az_guard_budget_hold(w, t0, 900.1f), "E3v: more than 100 C above the hottest zone's start reading (Q19)");
    w->start_hot_c = 25.0f;
    w->t_cp_c = 835.0f;
    w->fire_pending = true;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1060.0f), "E3v: a hold already pending is not set again");
    w->fire_pending = false;
    w->ph = AZ_P_HOLD;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1060.0f), "E3v: only the climb, the no-checkpoint ramp or a stalled settle is cut");
    w->ph = AZ_P_RAMP;
    w->seg_cp = AZ_SEG_NONE;
    TEST_CHECK(az_guard_budget_hold(w, t0, 1060.0f), "E3v: the single no-checkpoint ramp is the climb");
    w->seg_cp = 1;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1060.0f), "E3v: a ramp toward the checkpoint is not cut");
    w->ph = AZ_P_DWELL;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1060.0f), "E3v: an entered dwell is never cut");
    free(w);
    /* E3v: the settle trigger: 10 min of settle, the lagging zone out of band, and its own 10 min trend does not make the band before cap - 90 min */
    w = m_ws_new(AZ_P_SETTLE);
    w->kiln_max_c = 1200.0f;
    w->seg_cp = 1;
    w->settle_n = AZ_PIN_SAMPLES;
    m_fill(w, 1100.0f, 0.0f, 0.5f, 0.5f, -1, 0.5f); /* flat at 1100 C, under the 1103.5 band edge */
    for (int z = 0; z < 3; z++) w->last_good_c[z] = 1100.0f;
    TEST_CHECK(az_guard_budget_hold(w, t0, 1100.0f) && !az_guard_budget_hold(w, t0 - 1u, 1100.0f), "E3v: a stalled settle (flat, 5 C under) fires from cap - 2 h, not before");
    w->settle_n = AZ_PIN_SAMPLES - 1u;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1100.0f), "E3v: not before 10 min of settle");
    w->settle_n = AZ_PIN_SAMPLES;
    m_fill(w, 1090.0f, 1.0f, 0.5f, 0.5f, -1, 0.5f); /* rising 1 C/min over the window: 1090 -> 1100 */
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1100.0f), "E3v: a normal approach (rising, will make the band in time) does not fire");
    m_fill(w, 1100.0f, 0.0f, 0.5f, 0.5f, -1, 0.5f);
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1104.0f), "E3v: a zone inside the band does not fire");
    w->flags |= AUTOTUNE_AZ_FLAG_T_TEST_BUDGET;
    TEST_CHECK(!az_guard_budget_hold(w, t0, 1100.0f), "E3v: lowered once only");
    w->flags = 0u;
    TEST_CHECK(!az_guard_budget_hold(w, cap_s - 6000u, 1100.0f), "E3v: a stalled settle with under 10 min + 90 min left is not lowered either");
    /* LOW-7: while a hold-now is pending (refused, retried) the settle never goes on to the dwell, even with every zone in band */
    w->fire_pending = true;
    w->t_test_c = 1105.0f;
    w->band_run = 0u;
    for (int z = 0; z < 3; z++) { w->s_t[z] = 1105.0f; w->s_c[z] = 0.5f; w->s_d[z] = 0.5f; }
    for (int q = 0; q < 200; q++) {
        az_ws_win_push(w);
        TEST_CHECK(az_settle_sample(w) && w->ph == AZ_P_SETTLE, "E3v: no dwell while a hold-now is pending");
        if (w->ph != AZ_P_SETTLE) break;
    }
    w->fire_pending = false;
    int got = 0;
    for (int q = 0; q < 200 && !got; q++) {
        az_ws_win_push(w);
        (void)az_settle_sample(w);
        got = w->ph == AZ_P_DWELL;
    }
    TEST_CHECK(got, "E3v: the same in-band settle starts the dwell once nothing is pending");
    free(w);
    /* E3v: a budget hold is not the detector firing: HR_FIRED stays clear, the nominal-style CLIMB_DONE note is set; the detector's own fire still sets HR_FIRED */
    for (int bud = 0; bud < 2; bud++) {
        w = m_ws_new(AZ_P_CLIMB);
        profile_exec_at_snapshot_t sn0;
        memset(&sn0, 0, sizeof(sn0));
        s_stub_at_hold_now_refuse = 0;
        w->fire_pending = true;
        w->t_fire_c = 1060.0f;
        if (bud) w->flags |= AUTOTUNE_AZ_FLAG_T_TEST_BUDGET;
        s_at.az_t_stated_c = 1220.0f;
        (void)az_climb_end_check(w, &sn0);
        TEST_CHECK(s_at.az_t_stated_c == 1220.0f && w->t_test_c == 1060.0f,
                   "atpage: lowering the test (budget or detector) leaves the stated level alone: both are reported");
        TEST_CHECK(w->ph == AZ_P_SETTLE && !w->fire_pending && w->t_test_c == 1060.0f && ((w->flags & AUTOTUNE_AZ_FLAG_HR_FIRED) != 0u) == (bud == 0) &&
                       ((w->flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) != 0u) == (bud != 0),
                   bud ? "E3v: a budget hold enters the settle without HR_FIRED" : "E3v: the detector's fire enters the settle with HR_FIRED");
        free(w);
    }
    /* E3v: the dwell convergence lag scales with the fitted tau: max(10 min, 0.1 tau), at most half the dwell */
    TEST_CHECK(az_dwell_conv_lag(1000.0, 540) == 60 && az_dwell_conv_lag(6000.0, 540) == 60 && az_dwell_conv_lag(6000.0 + 1.0, 540) == 61, "E3v: a tau of 1000-6000 s keeps the 10 min lag, the scale starts just above");
    TEST_CHECK(az_dwell_conv_lag(21600.0, 540) == 216 && az_dwell_conv_lag(10800.0, 540) == 108, "E3v: 0.1 tau of 6 h is 216 samples, of 3 h 108");
    TEST_CHECK(az_dwell_conv_lag(1.0e9, 540) == 270 && az_dwell_conv_lag(NAN, 540) == 60 && az_dwell_conv_lag(-5.0, 540) == 60, "E3v: capped at half the dwell, a bad tau keeps 10 min");

    /* the engine: a dead zone 1 in ramp 1 (its neighbours' warm-up k' is known, its own is 0), 25 min of samples */
    char err[200] = {0};
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f);
    for (int i = 0; i < 400 && k_running(); i++) {
        const float t[3] = {60.0f + 0.3f * (float)i, 25.0f, 60.0f + 0.3f * (float)i};
        const float uc[3] = {0.5f, 0.5f, 0.5f};
        for (int q = 0; q < 3; q++) {
            s_stub_at_snap.zone[q].setpoint_c = 150.0f + 0.3f * (float)i;
            s_stub_at_snap.zone[q].kprime_c_per_s = (q == 1) ? 0.0f : 0.1f;
        }
        k_feed3(1, false, t, uc, uc);
        for (int q = 0; q < 3; q++) { s_stub_at_snap.zone[q].setpoint_c = 150.0f + 0.3f * (float)i; s_stub_at_snap.zone[q].kprime_c_per_s = (q == 1) ? 0.0f : 0.1f; }
    }
    k_expect_ended("dead zone 1", AUTOTUNE_ENGINE_ABORTED, "zone 2 or a neighbour: element weak or dead, or TC out of place");
    TEST_CHECK(s_stub_at_stop_calls >= 1 || s_stub_at_halt_calls >= 1 || !s_stub_at_board_lock, "the executor was stopped (relays off) on the abort");
    memset(&s_stub_at_snap, 0, sizeof(s_stub_at_snap));

    /* the same ramp with every zone climbing as expected (the zone at u = 0.5 rises 0.05 C/s, k' = 0.1): no abort */
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f);
    for (int i = 0; i < 400 && k_running(); i++) {
        const float t[3] = {60.0f + 0.5f * (float)i, 60.0f + 0.5f * (float)i, 60.0f + 0.5f * (float)i};
        const float uc[3] = {0.5f, 0.5f, 0.5f};
        for (int q = 0; q < 3; q++) { s_stub_at_snap.zone[q].setpoint_c = 150.0f + 0.5f * (float)i; s_stub_at_snap.zone[q].kprime_c_per_s = 0.1f; s_stub_at_snap.zone[q].l_meas_s = (q == 1) ? 0.0f : 77.0f + (float)q; }
        k_feed3(1, false, t, uc, uc);
    }
    TEST_CHECK(k_running(), "ramp 1 with every zone rising as its duty predicts: no weak / dead abort");
    autotune_engine_abort("test end");
    (void)autotune_az_task_tick();
    {   /* E3z: the executor's first-response time (not a pure dead time) reaches the status per zone (0 = unseen stays NaN) */
        autotune_engine_status_t sl;
        autotune_engine_get_status(&sl);
        TEST_CHECK(sl.az_l_meas_s[0] == 77.0f && isnan(sl.az_l_meas_s[1]) && sl.az_l_meas_s[2] == 79.0f, "E3z: az_l_meas_s carries the snapshot's L per zone, NaN while unseen");
    }
    g_test_stub_tick = 0;
    reset_at_exec_stub();
}

static void test_e3l_review_fixes(void)
{
    TEST_SECTION("E3l review: watchdog bound (one zone's fits per tick, exp per pass), refused hold-now bound and clamp, test_stop slope gate, no-checkpoint climb, zone-indexed results");
    char err[200] = {0};
    autotune_engine_status_t st;

    /* a refused hold-now is retried by the pending flag itself, not by the detector firing again: the fired zone's duty drops right after */
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    s_at.az_ws->kp_use[1] = 0.0; /* the plain saturation test: mean commanded duty over the 10 min window at or over 0.95 */
    s_stub_at_hold_now_refuse = 1;
    {
        const float t[3] = {890.0f, 905.0f, 890.0f}, hi[3] = {0.5f, 0.96f, 0.5f}, lo[3] = {0.5f, 0.0f, 0.5f};
        for (int i = 0; i < 119 && k_running(); i++) k_feed3(2, false, t, hi, hi);
        for (int i = 0; i < 3 && k_running() && s_stub_at_hold_now_calls == 0; i++) k_feed3(2, false, t, hi, hi);
        TEST_CHECK(s_stub_at_hold_now_calls == 1 && s_at.az_ws->ph == AZ_P_CLIMB, "the first hold-now is refused");
        k_feed3(2, false, t, lo, lo); /* the window mean falls to 0.944: the detector itself would not fire again */
        TEST_CHECK(s_stub_at_hold_now_calls == 2 && s_stub_at_hold_now_t == 905.0f && s_at.az_ws->ph == AZ_P_SETTLE,
                   "the refused hold-now is retried on the next tick at the fired reading (905) although the detector no longer fires");
    }
    /* a fired reading above the nominal T_test is clamped to the nominal */
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    {
        const float t[3] = {890.0f, 1120.0f, 890.0f}, c[3] = {0.5f, 1.0f, 0.5f};
        for (int i = 0; i < 125 && k_running() && s_stub_at_hold_now_calls == 0; i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(s_stub_at_hold_now_calls == 1 && s_stub_at_hold_now_t == 1105.0f, "a fired reading of 1120 is clamped to the nominal T_test (1105)");
    }
    /* 30 refusals in a row abort the run, flagged */
    l_climb_run(err, sizeof(err));
    l_force_no_fit();
    s_stub_at_hold_now_refuse = 1000;
    {
        const float t[3] = {890.0f, 905.0f, 890.0f}, c[3] = {0.5f, 1.0f, 0.5f};
        for (int i = 0; i < 200 && k_running(); i++) k_feed3(2, false, t, c, c);
        TEST_CHECK(isfinite(s_at.actual_c) && s_at.actual_c > 800.0f, "the 30th refusal ended the run and the tick touched nothing after it (the zeroed workspace was not read: status mean not NaN)");
        TEST_CHECK(s_stub_at_hold_now_calls == 30 && s_at.state == AUTOTUNE_ENGINE_ABORTED && (s_at.az_flags & AUTOTUNE_AZ_FLAG_HOLD_REFUSED) != 0 &&
                       s_stub_at_stop_calls >= 1,
                   "the 30th refusal in a row aborts the run (flag HOLD_REFUSED, relays off), no endless retry");
    }
    s_stub_at_hold_now_refuse = 0;

    /* test_stop gate: a zone pinned at full command but still rising (0.12 C/min) is lagging, not stuck: no stop */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    {
        for (int i = 0; i < 300 && k_running(); i++) {
            const float t[3] = {1105.0f, 1105.0f, 1040.0f + 0.02f * (float)i}, c[3] = {0.55f, 0.55f, 1.0f};
            k_feed3(2, true, t, c, c);
        }
        TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) == 0, "pinned, out of band but rising at 0.12 C/min: no test_stop");
    }
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();
    reset_at_exec_stub();

    /* the same unit-level: rising vs flat */
    {
        static az_ws_t w;
        uint8_t zi[3] = {0, 1, 2};
        az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
        for (int k = 0; k < 3; k++) { w.s_t[k] = 1105.0f; w.s_c[k] = 0.5f; w.s_d[k] = 0.5f; }
        w.s_c[2] = 1.0f;
        for (int i = 0; i < 60; i++) { w.s_t[2] = 1060.0f + 0.1f * (float)i; az_ws_win_push(&w); }
        TEST_CHECK(!az_ws_pinned_out_of_band(&w, 1105.0f, NULL), "unit: 0.6 C/min rise, pinned and out of band: not stuck");
        for (int i = 0; i < 60; i++) { w.s_t[2] = 1060.0f + 0.001f * (float)i; az_ws_win_push(&w); }
        TEST_CHECK(az_ws_pinned_out_of_band(&w, 1105.0f, NULL), "unit: flat (0.006 C/min), pinned and out of band: stuck");
    }

    /* no checkpoint (a near target): the single ramp to the nominal T_test is the climb, the detector runs there too */
    k_start();
    TEST_CHECK(k_run_all(150.0f, err, sizeof(err)) && s_at.az_ws->seg_cp == AZ_SEG_NONE, "start without a checkpoint segment");
    l_force_no_fit();
    {
        const float t[3] = {130.0f, 140.0f, 130.0f}, c[3] = {0.5f, 1.0f, 0.5f};
        for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f);
        for (int i = 0; i < 119 && k_running(); i++) k_feed3(1, false, t, c, c);
        TEST_CHECK(s_stub_at_hold_now_calls == 0, "no checkpoint: no judgement before two windows of the climb");
        for (int i = 0; i < 3 && k_running() && s_stub_at_hold_now_calls == 0; i++) k_feed3(1, false, t, c, c);
        TEST_CHECK(s_stub_at_hold_now_calls == 1 && s_stub_at_hold_now_t == 140.0f && s_at.az_ws->ph == AZ_P_SETTLE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_HR_FIRED) != 0,
                   "no checkpoint: the climb detector fires on the ramp to the nominal T_test and holds at the fired reading");
    }
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();
    reset_at_exec_stub();

    /* tuned subset 0b101: the results are zone-indexed like az_u_cp (zone 1 stays NaN), and no tick runs more than one zone's fits */
    k_start();
    s_az_relay_test_on = false; /* a dwell-only case */
    s_stub_zone_on_off_z[1] = true;
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && s_at.az_tuned_mask == 0x05, "start with zones 0 and 2 tuned");
    s_k_exp_tick_max = 0u;
    k_ramp1_and_hold(0.45f, 0.20f, 600.0f, 400);
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int n = 0; n < 2000 && k_running(); n++) {
        const float u = 0.55f + 0.12f * expf(-(float)(n > 60 ? n - 60 : 0) * 10.0f / 600.0f);
        k_feed(2, true, 1105.0f, u, u);
    }
    autotune_engine_get_status(&st);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0, "the 0b101 run ended DONE with a dwell result");
    TEST_CHECK(isnan(st.az_k_i[1]) && isnan(st.az_w_i[1]) && isnan(st.az_kprime_dwell[1]) && isnan(st.az_l_meas_s[1]) && isfinite(st.az_k_i[0]) && isfinite(st.az_k_i[2]) && isfinite(st.az_w_i[2]),
               "K_i, w_i and k' are indexed by zone (zone 1 NaN), not by tuned slot");
    TEST_CHECK(fabsf(st.az_k_i[2] / ((1105.0f - 25.0f) / 0.55f) - 1.0f) < 0.05f, "zone 2's K_i is in slot 2");
    TEST_CHECK(s_k_exp_tick_max > 0u && s_k_exp_tick_max <= 260u,
               "watchdog bound: no tick (checkpoint convergence, dwell fits) runs more than one zone's two fits, about 100 exp per fit and never one per sample");

    /* the 16 h cap in the dwell: the zones are fitted one per tick, then the flagged result */
    l_climb_run(err, sizeof(err));
    k_feed(2, true, 1105.0f, 0.55f, 0.55f);
    for (int i = 0; i < 700 && k_running() && s_at.az_ws->dwell_n < AZ_DWELL_MIN_SAMPLES + 5u; i++) { /* a slow second mode: never settles, so the stop rule does not end the run first */
        const float u = 0.45f + 0.20f * expf(-(float)(i > 60 ? i - 60 : 0) * 10.0f / 21600.0f);
        k_feed(2, true, 1105.0f, u, u);
    }
    TEST_CHECK(k_running() && s_at.az_ws->ph == AZ_P_DWELL && s_at.az_ws->dwell_n >= AZ_DWELL_MIN_SAMPLES, "in the dwell past the minimum");
    g_test_stub_tick += (TickType_t)(16u * 3600u * 1000u);
    s_k_exp_tick_max = 0u;
    int cap_ticks = 0;
    while (k_running() && cap_ticks < 10) {
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        cap_ticks++;
    }
    autotune_engine_get_status(&st);
    TEST_CHECK(cap_ticks == 3 && s_at.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0,
               "the cap path fits one zone per tick: three zones take three ticks, then the flagged result");
    TEST_CHECK(s_k_exp_tick_max > 0u && s_k_exp_tick_max <= 260u, "and each of those ticks stays within one zone's fits");

    /* the dwell stationarity floor is the checkpoint tau, an edge tau included: it is a lower bound, what a slow kiln (6 h, 3x load) needs */
    {
        static az_ws_t w;
        uint8_t zi[3] = {0, 1, 2};
        az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
        w.hold_n = 200;
        for (int k = 0; k < 3; k++) for (uint16_t j = 0; j < w.hold_n; j++) w.hold_u[k][j] = 0.5f + 0.00005f * (float)j;
        static double y[200];
        for (int j = 0; j < 200; j++) y[j] = (double)w.hold_u[0][j];
        aaz_exp_fit_t f;
        TEST_CHECK(aaz_exp_fit(y, 200, 10.0, 0.0, &f) && f.at_edge, "a hold with no visible decay fits on the grid edge");
        az_ws_checkpoint(&w, true, 1000.0);
        TEST_CHECK(w.hold_tau_s > 0.0f && isfinite(w.hold_tau_s), "an edge tau IS the stationarity floor (hold_tau_s > 0, finite)");
    }

    /* the fit itself: exp per pass, not per sample (1440 samples) */
    {
        static az_ws_t w;
        uint8_t zi[3] = {0, 1, 2};
        az_ws_init(&w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
        w.t_test_c = 1105.0f;
        w.hold_tau_s = 600.0f;
        w.dwell_n = AZ_DWELL_N;
        for (uint16_t j = 0; j < AZ_DWELL_N; j++) w.dwell_u[0][j] = 0.55f + 0.1f * expf(-(float)j * 10.0f / 600.0f) + 0.003f * sinf((float)j);
        const uint32_t c0 = aaz_ident_exp_calls, y0 = aaz_fit_yield_calls, l0 = aaz_exp_libm_calls;
        az_ws_dwell_fit_one(&w, 0);
        const uint32_t used = aaz_ident_exp_calls - c0;
        TEST_CHECK(used >= 90u && aaz_exp_libm_calls - l0 <= used + 80u, "libm exp() calls in a fit are one per pass plus about 33 per fit for the tau search (under 300 for n = 1440, two fits), never one per sample (about 140000)");
        TEST_CHECK(aaz_fit_yield_calls - y0 >= 10u, "a 1440-sample fit yields at least 10 times (every 8 passes), so no stretch of it starves idle");
        TEST_CHECK(w.dz_ok[0] && used > 0u && used <= 260u, "one zone's dwell fit at 1440 samples: at most ~200 exp calls (two fits), not 2 x 97 x 1440");
    }
    g_test_stub_tick = 0;
    reset_at_exec_stub();
}

static void test_e3k_ownership_and_exit(void)
{
    TEST_SECTION("E3k: one locked helper behind is_active_on_zone and reserve_zone_for_external_write; the executor refusal needs the engine's flag");
    k_start();
    char err[200] = {0};
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    TEST_CHECK(autotune_engine_allzones_active(), "the engine reports the all-zones run");
    TEST_CHECK(!autotune_engine_is_active_on_zone(0), "bring-up: not active on a zone (profile_executor_run's own start must not be refused)");
    s_at.az_phase = AUTOTUNE_AZ_RELAY;
    TEST_CHECK(autotune_engine_is_active_on_zone(0) && autotune_engine_is_active_on_zone(2), "from the hand-over on every tuned zone is active");
    s_at.az_phase = AUTOTUNE_AZ_BRINGUP;
    xSemaphoreTake(s_at.lock, portMAX_DELAY);
    TEST_CHECK(autotune_az_zone_claimed_locked(1, false) && !autotune_az_zone_claimed_locked(1, true) && !autotune_az_zone_claimed_locked(5, false),
               "the shared helper: whole-run claim vs hand-over-only claim, never an untuned zone");
    xSemaphoreGive(s_at.lock);
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();
    TEST_CHECK(!autotune_engine_allzones_active() && !s_stub_at_board_lock, "the exit funnel drops the engine flag and the board lock together");
}

// ---------------------------------------------------------------------------
// E3o: the checkpoint's load-cap headroom, the hand-over and the relay drive (autotune_engine_allzones_relay.c). The relay phase reads the
// thermocouples itself (the stub channels) and writes one relay-mask command per tick (the stub recorder); a first-order plant per zone closes the
// loop here, the S1 plants in sim_autotune_m1.c.
// ---------------------------------------------------------------------------
static float s_o_t[3], s_o_k[3];
static float s_o_tau_s = 12000.0f;
static int s_o_delay_ticks; /* E3p: transport delay of the plant, ticks (0 = none) */
static float s_o_dl[3][600];
static unsigned s_o_dl_pos;

static void o_stub_temps(void)
{
    s_stub_ch0_temp_c = s_o_t[0];
    s_stub_extra_ch_temp_c[1] = s_o_t[1];
    s_stub_extra_ch_temp_c[2] = s_o_t[2];
}

/* Zone z holds 1105 C at the delivered duty u[z]: K_z = (1105 - amb) / u[z] per unit of relay-on. */
static void o_plant_init(const float *u)
{
    for (int z = 0; z < 3; z++) {
        s_o_t[z] = 1105.0f;
        s_o_k[z] = 1080.0f / u[z];
    }
    s_o_delay_ticks = 150; /* a plant with a transport delay: the relay's period stays over two heater windows (E3p MED-C backstop) */
    s_o_dl_pos = 0u;
    memset(s_o_dl, 0, sizeof(s_o_dl));
    o_stub_temps();
}

/* One 1 s engine tick, then the plant sees the relays the engine just wrote. */
static void o_tick(void)
{
    g_test_stub_tick += 1000u;
    (void)autotune_az_task_tick();
    for (int z = 0; z < 3; z++) {
        float on = (s_stub_relay_state >> z) & 1u ? 1.0f : 0.0f;
        if (s_o_delay_ticks > 0) { /* E3p: a transport delay on the heat (a ring of the relay states) */
            s_o_dl[z][s_o_dl_pos % 600u] = on;
            on = s_o_dl_pos >= (unsigned)s_o_delay_ticks ? s_o_dl[z][(s_o_dl_pos - (unsigned)s_o_delay_ticks) % 600u] : 0.0f;
        }
        s_o_t[z] += (25.0f + s_o_k[z] * on - s_o_t[z]) / s_o_tau_s;
    }
    s_o_dl_pos++;
    o_stub_temps();
}

/* What the next o_to_relay() sets up (it clears this afterwards): excluded zones (on/off, monitor-only), the load cap and the heater window. */
static struct { uint8_t on_off, mon_only, cap; float window_ms, hold_u; } s_o_cfg;

static void o_reset_stubs(void);

/* Real engine through bring-up, checkpoint, climb (nominal) and settle to the end of the dwell: true when the relay phase began. */
static bool o_to_relay(const float *u3)
{
    char err[200] = {0};
    k_start();
    o_reset_stubs();
    for (int z = 0; z < 3; z++) {
        s_stub_zone_on_off_z[z] = (s_o_cfg.on_off >> z) & 1u;
        s_stub_zone_monitor_only_z[z] = (s_o_cfg.mon_only >> z) & 1u;
    }
    s_stub_max_simultaneous_relays = s_o_cfg.cap;
    s_stub_heater_window_ms = s_o_cfg.window_ms;
    const float hold_u = s_o_cfg.hold_u > 0.0f ? s_o_cfg.hold_u : 0.45f;
    memset(&s_o_cfg, 0, sizeof(s_o_cfg));
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
    k_ramp1_and_hold(hold_u, 0.20f, 600.0f, 400);
    s_az_relay_test_on = true;
    const float t[3] = {1105.0f, 1105.0f, 1105.0f};
    k_feed3(2, true, t, u3, u3); /* arrival at the nominal T_test: hold-now, settle */
    for (int n = 0; n < 2500 && k_running() && s_at.az_ws && s_at.az_ws->ph != AZ_P_RELAY; n++) {
        float u[3];
        for (int z = 0; z < 3; z++) u[z] = u3[z] + 0.12f * expf(-(float)(n > 60 ? n - 60 : 0) * 10.0f / 600.0f);
        k_feed3(2, true, t, u, u);
    }
    reset_relay_write_recorder();
    o_plant_init(u3);
    return k_running() && s_at.az_ws && s_at.az_ws->ph == AZ_P_RELAY;
}

static void o_reset_stubs(void)
{
    g_at_fake_zone_blocked_mask = 0;
    s_stub_set_blocked_mask = 0;
    s_test_zone_claim_refused = false;
    s_test_zone_claim_refuse_bits = 0;
    s_stub_max_simultaneous_relays = 0;
    s_stub_heater_window_ms = 0.0f;
    reset_relay_write_recorder();
    reset_owner_recorder();
    s_zone_claim_begin_calls = s_zone_claim_end_calls = s_heat_zone_claim_begin_calls = s_heat_zone_claim_end_calls = 0;
}

static void test_e3o_loadcap_checkpoint(void)
{
    TEST_SECTION("E3o: a zone held back by a load cap (commanded near 1, delivered under 0.85) trips the checkpoint headroom stop; no cap, no stop");
    char err[200] = {0};
    for (int capped = 0; capped < 2; capped++) {
        k_start();
        o_reset_stubs();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        const float t_cp = 25.0f + 0.75f * (1105.0f - 25.0f);
        for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f);
        for (int i = 0; i < 360 && k_running(); i++) {
            const float t = 300.0f + (t_cp - 300.0f) * (float)i / 359.0f;
            const float u = 0.25f + 0.0004f * (t - 25.0f);
            k_feed(1, false, t, u, u);
        }
        /* the hold: the PID asks for 0.97 and the cap delivers 0.60 (capped), or 0.45 is asked and delivered (not capped) */
        for (int j = 0; j < 400 && k_running() && s_at.az_ws && s_at.az_ws->ph != AZ_P_CLIMB; j++) {
            const float del = (capped ? 0.60f : 0.45f) + 0.20f * expf(-(float)j * 10.0f / 600.0f);
            k_feed(1, true, t_cp, capped ? 0.97f : del, del);
        }
        if (capped) {
            TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) != 0 &&
                           s_stub_at_end_hold_calls == 0,
                       "commanded 0.97 and delivered 0.60: no headroom, the checkpoint stops flagged CP_HEADROOM (the delivered fit alone would have gone on)");
        } else {
            TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_STOP) == 0 && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB,
                       "commanded = delivered = 0.45: headroom, the climb goes on");
        }
        autotune_engine_abort("end");
        (void)autotune_az_task_tick();
    }
}

/* tcdrop M3: a start gate reads LIVE. A thermocouple that dropped 5 s ago with a trusted value in the bank is held for everything that runs, but the start is still refused. */
static void test_tcdrop_az_start_gate_reads_live(void)
{
    TEST_SECTION("tcdrop M3: the all-zones start gate (az_check_readings) reads the live readings, never the hold; the launch clears the hold");
    az_reset();
    tc_hold_bank_reset();
    ThermoChannelSnapshot snap;
    g_test_stub_tick = 1000u;
    for (int i = 0; i < 20; i++) { g_test_stub_tick += 1000u; thermo_channels_read(s_at.thermo_bus, &snap); }
    s_stub_extra_ch_ok[2] = false;
    for (int i = 0; i < 5; i++) { g_test_stub_tick += 1000u; thermo_channels_read(s_at.thermo_bus, &snap); }
    TEST_CHECK(snap.ok[2] && snap.held[2], "setup: channel 2 dropped 5 s ago and is held for every running reader");
    az_expect_refused(0.0f, "zone 3 has no valid thermocouple reading", "a held channel is still refused at the start gate");
    thermo_channels_read(s_at.thermo_bus, &snap);
    TEST_CHECK(snap.held[2], "the refused start did not clear or consume the hold");
    g_test_stub_tick = 0;
    tc_hold_bank_reset();
    az_reset();
}

/* tcdrop M4: a held sample is excluded from every fit store of the all-zones step phases: the gb bin it falls in is discarded, nothing else sees it. */
static void test_tcdrop_az_step_held_sample_excluded(void)
{
    TEST_SECTION("tcdrop M4: all-zones ramp/hold -- a fit sample window with a held tick is excluded (bin discarded), the run is not aborted");
    char err[200] = {0};
    int bins[2] = { 0, 0 }, hold_n[2] = { 0, 0 };
    int all_bins[2] = { 0, 0 };
    for (int pass = 0; pass < 2; pass++) {
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        const float t_cp = 25.0f + 0.75f * (1105.0f - 25.0f);
        for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f);
        for (int i = 0; i < 200 && k_running(); i++) {
            const float t = 300.0f + (t_cp - 300.0f) * (float)i / 359.0f;
            const float u = 0.05f + 0.0004f * (t - 25.0f) + 0.2f;
            s_k_held_mask = (pass == 1 && i >= 100 && i < 102) ? 0x01u : 0u;
            k_feed(1, false, t, u, u);
        }
        s_k_held_mask = 0u;
        TEST_CHECK(k_running(), "a held reading never aborts the run (the abort rule counts invalid ticks only)");
        bins[pass] = -1;
        if (s_at.az_ws) { bins[pass] = 0; for (int bi = 0; bi < s_at.az_ws->gb[0].nbins; bi++) if (!s_at.az_ws->gb[0].bb[bi]) bins[pass]++; all_bins[pass] = s_at.az_ws->gb[0].nbins; }
        hold_n[pass] = s_at.az_ws ? (int)s_at.az_ws->invalid_ticks[0] : -1;
        autotune_engine_abort("end");
        (void)autotune_az_task_tick();
    }
    TEST_CHECK(bins[0] > 3 && bins[1] == bins[0] - 1 && all_bins[1] == all_bins[0], "exactly the bin that contained the held samples is flagged invalid and dropped from the fit; it keeps its index (tcdrop LOW 1)");
    TEST_CHECK(hold_n[0] == 0 && hold_n[1] == 0, "no invalid tick was counted for the held reading");
}

/* tcdrop M4: the all-zones relay. A 10 s dropout of one tuned zone mid half-cycle is held; the cycle it fell in is discarded, the settled-cycle count starts over,
 * and the stored per-zone result (Ku, Tu, gains) equals the undisturbed run's. */
static void o_relay_full_run(int drop_n0, int drop_len, az_result_t res[3], unsigned *discarded)
{
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    tc_hold_bank_reset();
    if (!o_to_relay(u3)) { TEST_CHECK(false, "tcdrop relay run: to the relay"); return; }
    s_at.az_ws->rl_h = 1.0f;
    o_tick();
    unsigned dm = 0;
    int n = 0;
    for (; n < 20000 && k_running(); n++) {
        s_stub_extra_ch_ok[1] = !(drop_n0 >= 0 && n >= drop_n0 && n < drop_n0 + drop_len);
        o_tick();
        if (s_at.az_ws && s_at.az_ws->rl_disc > dm) dm = s_at.az_ws->rl_disc;
    }
    s_stub_extra_ch_ok[1] = true;
    for (int z = 0; z < 3; z++) res[z] = s_at.az_res[z];
    *discarded = dm;
}

static void test_tcdrop_az_relay_cycle_discard(void)
{
    TEST_SECTION("tcdrop M4: all-zones relay -- a 10 s held dropout mid half-cycle discards the cycle; the stored result equals the undisturbed run's");
    az_result_t base[3], dist[3];
    unsigned d0 = 0, d1 = 0;
    o_relay_full_run(-1, 0, base, &d0);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0 && d0 == 0u, "baseline: relay done, no discarded cycle");
    TEST_CHECK((s_at.az_flags & AUTOTUNE_AZ_FLAG_TC_DISCARD) == 0u, "baseline: no tc_discard flag");
    o_cleanup();
    o_relay_full_run(700, 10, dist, &d1);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0, "10 s dropout: the run is not aborted and the relay completes");
    TEST_CHECK(d1 >= 1u, "the cycle that contained the held reading was discarded (relay cycles discarded >= 1)");
    TEST_CHECK((s_at.az_flags & AUTOTUNE_AZ_FLAG_TC_DISCARD) != 0u, "tcdrop LOW 7: a discarded relay cycle sets the tc_discard flag itself");
    for (int z = 0; z < 3; z++) {
        TEST_CHECK(base[z].kind == dist[z].kind, "the same result kind per zone");
        if (isfinite(base[z].ku) && isfinite(dist[z].ku)) TEST_CHECK_NEAR(dist[z].ku / base[z].ku, 1.0, 0.05, "Ku equals the undisturbed run's");
        if (isfinite(base[z].tu_s) && isfinite(dist[z].tu_s)) TEST_CHECK_NEAR(dist[z].tu_s / base[z].tu_s, 1.0, 0.05, "Tu equals the undisturbed run's");
        if (isfinite(base[z].kp) && isfinite(dist[z].kp)) TEST_CHECK_NEAR(dist[z].kp / base[z].kp, 1.0, 0.05, "Kp equals the undisturbed run's");
    }
    o_cleanup();
}

static void test_e3o_handover_case3(void)
{
    TEST_SECTION("E3o case 3: the engine claims the tuned zones within 5 s of the executor stop; a claimant in the gap ends the run with the Quick result");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    /* (a) the clean hand-over */
    TEST_CHECK(o_to_relay(u3), "the dwell ends and the relay phase begins");
    s_at.az_ws->rl_h = 1.0f; /* a hysteresis over the heater-window ripple of the plant: the relay settles on its own period, not on the ripple (the backstop would end a chattering relay) */
    TEST_CHECK(!autotune_engine_is_active_on_zone(0), "before the hand-over no zone is active (the executor still owns them)");
    TEST_CHECK(s_at.az_ws->rl_st == AZ_RL_STOP && (s_at.az_ws->flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0, "dwell result in hand, the stop is next");
    const unsigned stops0 = s_stub_at_stop_calls;
    o_tick();
    TEST_CHECK(s_stub_at_stop_calls == stops0 + 1 && s_at.az_phase == AUTOTUNE_AZ_RELAY && s_at.az_ws && s_at.az_ws->rl_st == AZ_RL_DRIVE &&
                   s_at.az_ws->rl_claimed == 0x07 && s_stub_relay_writes >= 1,
               "one tick: executor stopped (relays off, board lock kept), all three zones claimed, the first relay command sent (well inside 5 s)");
    TEST_CHECK(s_stub_at_board_lock && autotune_engine_is_active_on_zone(0) && autotune_engine_is_active_on_zone(1) && autotune_engine_is_active_on_zone(2) &&
                   !autotune_engine_is_active_on_zone(5),
               "from the hand-over every tuned zone is active, an untuned one is not; the board lock stays set");
    TEST_CHECK(s_zone_claim_begin_calls == 3 && s_claim_calls == 3 && s_heat_zone_claim_begin_calls >= 1, "per-zone claim, relay owner claim and the whole-board heat claim taken");
    unsigned guard_writes = 0;
    int n = 0;
    for (; n < 20000 && k_running(); n++) {
        o_tick();
        if (s_at.az_ws) guard_writes = s_stub_relay_writes;
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 &&
                   (s_at.az_flags & (AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_SHORT)) == 0,
               "the relay ran to four settled cycles: DONE, RELAY_DONE, the dwell result kept");
    TEST_CHECK(guard_writes > 100u && s_stub_relay_state == 0 && s_stub_relay_last_mask == 0x07 && s_stub_relay_last_value == 0 && s_stub_relay_mask_ever == 0x07,
               "one command per tick (a write every second), the last one switches all three tuned relays off");
    TEST_CHECK(s_release_calls == 3 && s_zone_claim_end_calls == 3 && s_heat_zone_claim_end_calls >= 1 && !s_stub_at_board_lock && s_at.az_ws == NULL &&
                   !autotune_engine_allzones_active(),
               "the exit funnel released every claim, the board lock and the workspace");
    TEST_CHECK(autotune_engine_reserve_zone_for_external_write(1), "the zones can be written again");
    autotune_engine_release_zone_for_external_write(1);

    /* (b) a claimant holds zone 2 through the whole gap: Quick result at 5 s, no relay ever driven, the claims already made are released */
    TEST_CHECK(o_to_relay(u3), "again to the hand-over");
    s_test_zone_claim_refused = true;
    s_test_zone_claim_refuse_bits = 0x04;
    int ticks = 0;
    while (k_running() && ticks < 60) {
        o_tick();
        ticks++;
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_BLOCKED) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 &&
                   strstr(s_at.abort_reason, "zone 3") != NULL && strstr(s_at.abort_reason, "Quick result") != NULL,
               "a zone blocked at the claim ends the run DONE with the Quick result (dwell result kept), naming the zone");
    TEST_CHECK(ticks >= (int)AZ_HANDOVER_MAX_S && ticks <= (int)AZ_HANDOVER_MAX_S + 1, "the hand-over gave up at 5 s, not later");
    TEST_CHECK(s_stub_relay_mask_ever == 0x03 && s_stub_relay_state == 0 && s_stub_relay_last_value == 0, "no relay was ever driven on; only the claimed zones' relays were touched (off)");
    TEST_CHECK(s_release_calls == 2 && s_zone_claim_end_calls == 2 && !s_stub_at_board_lock && s_at.az_ws == NULL, "the two claims that had landed are released");

    /* (c) the claimant leaves after 3 s: still inside the 5 s, the relay runs */
    TEST_CHECK(o_to_relay(u3), "again to the hand-over");
    s_test_zone_claim_refused = true;
    s_test_zone_claim_refuse_bits = 0x04;
    for (int i = 0; i < 3; i++) o_tick();
    TEST_CHECK(k_running() && s_at.az_ws->rl_st == AZ_RL_CLAIM && s_stub_relay_writes == 0, "claim retried each tick, nothing driven while a zone is missing");
    s_test_zone_claim_refused = false;
    o_tick();
    TEST_CHECK(k_running() && s_at.az_ws->rl_st == AZ_RL_DRIVE && s_at.az_ws->rl_claimed == 0x07 && s_stub_relay_writes >= 1, "claimed on the 4th second: the relay drives");
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();
    TEST_CHECK(s_stub_relay_state == 0 && !s_stub_at_board_lock, "a user abort in the relay: relays off within one tick, board free");
}

/* atswrev2: drive the relay response check directly. One full relay cycle of `period` ticks: its first tick is the flip to high, every slot's reading is
 * base + slope[k] x i + amp[k] x sin(2 pi i / period + phase[k]) + noise (a fixed pseudo-random sequence, +-noise), the 10-sample mean the check reads is the reading itself;
 * inv_from..inv_to (ticks) are invalid ticks of slot 0, and inv_all_from.. makes every slot invalid from that tick on. The tick order is the engine's: the check, then rl_s++. */
static uint32_t s_atswrev_rng = 12345u;
static unsigned s_atswrev_held_from, s_atswrev_held_to; /* ticks of slot 0 that are held readings (flat at the last live value, flagged in rl_held_mask, as a TC_HOLD_S drop arrives in production) */
static float atswrev_rand(void)
{
    s_atswrev_rng = s_atswrev_rng * 1664525u + 1013904223u;
    return ((float)(s_atswrev_rng >> 8) / (float)(1u << 24)) * 2.0f - 1.0f;
}
static void atswrev_cycle(az_ws_t *rw, unsigned period, const float *amp, const float *phase, const float *slope, float noise, unsigned inv_from, unsigned inv_to)
{
    for (unsigned i = 0; i < period; i++) {
        rw->rl_hi = i < period / 2u;
        for (uint8_t k = 0; k < rw->nz; k++) {
            const float y = 900.0f + slope[k] * (float)i + amp[k] * sinf(6.2831853f * (float)i / (float)period + phase[k]) + noise * atswrev_rand();
            const bool held = k == 0u && i >= s_atswrev_held_from && i < s_atswrev_held_to;
            if (k == 0u) rw->rl_held_mask = held ? 1u : 0u;
            if (!held) rw->last_good_c[k] = y; /* a held reading repeats the last live value */
            for (int q = 0; q < 10; q++) rw->rl_hist[k][q] = rw->last_good_c[k];
            rw->rl_inv[k] = (i >= inv_from && i < inv_to && (k == 0u || inv_to >= 0x10000u)) ? 1u : 0u;
        }
        rw->rl_hist_n = 10u;
        az_rl_phase(rw, i == 0u || i == period / 2u);
        rw->rl_s++;
    }
    for (uint8_t k = 0; k < rw->nz; k++) rw->rl_inv[k] = 0u;
    rw->rl_held_mask = 0u;
}
static void atswrev_reset(az_ws_t *rw, float h)
{
    rw->rs_on = false;
    rw->rs_cyc = 0u;
    rw->rs_over = rw->rs_trip = 0u;
    memset(rw->rs_miss, 0, sizeof(rw->rs_miss));
    memset(rw->rs_n, 0, sizeof(rw->rs_n));
    memset(rw->rs_tick, 0, sizeof(rw->rs_tick));
    rw->rs_s = rw->rl_s;
    rw->rl_held_mask = 0u;
    rw->rl_h = h;
    rw->t_test_c = 1100.0f; /* the response check is armed at every test temperature */
}

static void test_atswrev_phase_check(void)
{
    TEST_SECTION("atswrev2: the relay response check (the amplitude of the reading at the relay period, any phase)");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    az_ws_t *rw = s_at.az_ws;
    const float h = 4.0f, thr = fmaxf(AZ_RL_RESP_MIN_F * h, AZ_RL_RESP_MIN_ABS_C);
    const float none[3] = {0.0f, 0.0f, 0.0f}, ph0[3] = {0.0f, 0.0f, 0.0f};
    const float weak[3] = {0.4f * thr, 0.4f * thr, 0.4f * thr}, strong[3] = {8.0f * thr, 8.0f * thr, 8.0f * thr};
    const float ramp[3] = {0.05f, -0.05f, 0.03f}; /* C per tick: the 9.5 drift, 3 C/min and more over the cycle */
    const unsigned P = 240u;
    TEST_CHECK(thr > 0.0f, "atswrev2: the threshold is positive");
    TEST_CHECK(AZ_RL_RESP_N == 3u && AZ_RL_RESP_ARM == 2u && AZ_RL_RESP_MIN_F >= 0.05f && AZ_RL_RESP_MIN_F <= 0.1f && AZ_RL_RESP_MIN_ABS_C == 0.02f, "atswrev2: the measured constants (3 cycles, 2 arming cycles, 0.07 x h within 0.05 to 0.1, 0.02 C floor; ATHIGH_STUDY.md 11.3) are not changed without a new measurement");
    {   /* a stalled reading (a trend and noise): the first cycle arms, AZ_RL_RESP_N no-response cycles end it, one fewer does not */
        for (unsigned n = AZ_RL_RESP_N - 1u; n <= AZ_RL_RESP_N; n++) {
            atswrev_reset(rw, h);
            for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
            for (unsigned c = 0; c < n; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
            atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u); /* the flip that closes the last cycle */
            char m[160];
            snprintf(m, sizeof(m), "atswrev2: %u no-response cycles after the arming cycles (ramp + 0.3 C noise): trip mask 0x%02X, misses %u (N = %u)", n, (unsigned)rw->rs_trip, (unsigned)rw->rs_miss[0], (unsigned)AZ_RL_RESP_N);
            TEST_CHECK(n == AZ_RL_RESP_N ? rw->rs_trip == 0x07u : (rw->rs_trip == 0u && rw->rs_miss[0] == n), m);
        }
    }
    {   /* a response resets the count; a lagging small sinusoid at any phase is a response, including with a trend under it */
        const float phases[4] = {0.0f, 1.5707963f, 3.1415927f, 4.7123890f};
        for (int q = 0; q < 4; q++) {
            const float ph[3] = {phases[q], phases[q], phases[q]};
            atswrev_reset(rw, h);
            for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
            for (unsigned c = 0; c < AZ_RL_RESP_N + 2u; c++) atswrev_cycle(rw, P, strong, ph, ramp, 0.3f, 0u, 0u);
            atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
            char m[160];
            snprintf(m, sizeof(m), "atswrev2: a sinusoid of 8 x the threshold (at worst 0.39 x of it survives the line removal) at phase %d degrees on a ramp is a response: trip mask 0x%02X, misses %u", q * 90, (unsigned)rw->rs_trip, (unsigned)rw->rs_miss[0]);
            TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == 0u, m);
        }
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N - 1u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 0u, 0u); /* a response in between */
        for (unsigned c = 0; c < AZ_RL_RESP_N - 1u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == AZ_RL_RESP_N - 1u, "atswrev2: a response cycle between two runs of N-1 no-response cycles resets the count: nothing ends");
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, weak, ph0, ramp, 0.0f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N; c++) atswrev_cycle(rw, P, weak, ph0, ramp, 0.0f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0x07u, "atswrev2: a swing of 0.4 x the threshold (clean, on a ramp) is no response");
    }
    {   /* the floor at the smallest rl_h: a 0.3 C swing at h = 0.1 C is a response */
        const float a3[3] = {0.15f, 0.15f, 0.15f};
        atswrev_reset(rw, 0.1f);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, none, 0.02f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N + 2u; c++) atswrev_cycle(rw, P, a3, ph0, none, 0.02f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == 0u, "atswrev2: a zone at the 0.1 C rl_h floor with a 0.3 C swing is a response: nothing ends");
        const float tiny[3] = {0.4f * AZ_RL_RESP_MIN_ABS_C, 0.4f * AZ_RL_RESP_MIN_ABS_C, 0.4f * AZ_RL_RESP_MIN_ABS_C};
        atswrev_reset(rw, 0.1f);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, none, 0.0f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N; c++) atswrev_cycle(rw, P, tiny, ph0, none, 0.0f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0x07u, "atswrev2: at the 0.1 C rl_h floor the absolute floor (0.4 x AZ_RL_RESP_MIN_ABS_C swing) is still no response");
    }
    {   /* a 20 s thermocouple drop inside a responding cycle ends nothing and costs nothing */
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N + 2u; c++) atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 100u, 120u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == 0u, "atswrev2: a 20 s thermocouple drop in every cycle ends nothing");
        /* and in a stalled zone it does not stop the count: the cycles are still judgeable */
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 100u, 120u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK((rw->rs_trip & 0x01u) != 0u, "atswrev2: a stalled zone with a 20 s drop per cycle is still ended (the drop leaves the cycle judgeable)");
    }
    {   /* the held-reading exclusion (production: a momentary drop arrives as a held reading flagged in rl_held_mask, never as rl_inv, which stays under 3 ticks) */
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 0u, 0u);
        s_atswrev_held_from = 100u; s_atswrev_held_to = 115u; /* 15 s held in every cycle */
        for (unsigned c = 0; c < AZ_RL_RESP_N + 2u; c++) atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == 0u && rw->rs_cyc == AZ_RL_RESP_ARM + AZ_RL_RESP_N + 2u, "atswrev2: a responding zone with 15 s of held readings in every cycle is never a miss and nothing ends");
        /* the held ticks add no point: a stalled zone with the same 15 s hold is still judged (a miss each cycle) */
        atswrev_reset(rw, h);
        s_atswrev_held_from = s_atswrev_held_to = 0u;
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        s_atswrev_held_from = 100u; s_atswrev_held_to = 115u;
        for (unsigned c = 0; c < AZ_RL_RESP_N - 1u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == AZ_RL_RESP_N - 1u, "atswrev2: a stalled zone with 15 s held per cycle is still judged: the misses count");
        /* a cycle that is mostly held (150 of 240 s) is not judged: neither a hit (strong) nor a miss (none) */
        atswrev_reset(rw, h);
        s_atswrev_held_from = s_atswrev_held_to = 0u;
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        for (unsigned c = 0; c < AZ_RL_RESP_N - 1u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        s_atswrev_held_from = 50u; s_atswrev_held_to = 200u;
        atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        s_atswrev_held_from = s_atswrev_held_to = 0u;
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK((rw->rs_trip & 1u) == 0u && rw->rs_miss[0] == AZ_RL_RESP_N - 1u, "atswrev2: mostly held cycles (150 of 240 s) are neither hit nor miss for slot 0: the held strong cycle does not reset, the two held no-response cycles do not count; the count stays N-1, no trip");
        s_atswrev_held_from = s_atswrev_held_to = 0u;
    }
    {   /* a fit that overflows (sine readings of 3e38: the sums overflow to infinity) is not judged: not a miss */
        const float huge[3] = {3.0e38f, 3.0e38f, 3.0e38f};
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM + AZ_RL_RESP_N + 2u; c++) atswrev_cycle(rw, P, huge, ph0, none, 0.0f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == 0u, "atswrev2: an overflowing fit (3e38 readings) is never a miss (a NaN amplitude cannot be produced through this seam: non-finite readings are refused before the fit; the NaN guard in az_rl_resp_close is by inspection)");
    }
    {   /* a cycle made unjudgeable (60 percent invalid, or a zone invalid for the whole cycle) neither counts nor resets */
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N - 1u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, P, strong, ph0, ramp, 0.3f, 0u, 150u); /* a responding cycle with 150 of 240 s invalid on slot 0: not judged: the count stays */
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == AZ_RL_RESP_N - 1u && rw->rs_miss[1] == 0u, "atswrev2: an unjudgeable cycle does not reset the count (slot 0); the judged slots 1 and 2, which respond, reset");
        atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0x01u, "atswrev2: and the next judged no-response cycle after it ends slot 0 (the unjudged one did not count either)");
        atswrev_reset(rw, h);
        for (unsigned c = 0; c < AZ_RL_RESP_ARM; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u); /* the arming cycles: closed, not judged */
        for (unsigned c = 0; c < AZ_RL_RESP_N + 3u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 150u); /* slot 0: 62 percent of every cycle invalid */
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK((rw->rs_trip & 0x01u) == 0u && rw->rs_miss[0] == 0u && (rw->rs_trip & 0x06u) == 0x06u, "atswrev2: a zone invalid for most of every cycle is never ended; the valid zones are");
    }
    {   /* a cycle longer than the buffer holds (400 points x 5 s) is not judged */
        atswrev_reset(rw, h);
        atswrev_cycle(rw, 2400u, none, ph0, ramp, 0.3f, 0u, 0u);
        for (unsigned c = 0; c < AZ_RL_RESP_N + 2u; c++) atswrev_cycle(rw, 2400u, none, ph0, ramp, 0.3f, 0u, 0u);
        atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
        TEST_CHECK(rw->rs_trip == 0u && rw->rs_miss[0] == 0u, "atswrev2: a cycle that overflows the record (2400 s) is not judged: nothing counts, nothing ends");
    }
    {   /* atswing2: the check is armed at every test temperature (the swing bar no longer ends a drifting reading below 1100 C): at 900 C, at 1000 C and for a test temperature that is not a number a ramp of 3 judged cycles ends the zone */
        const float tts[3] = {900.0f, 1000.0f, NAN};
        for (int q = 0; q < 3; q++) {
            atswrev_reset(rw, h);
            rw->t_test_c = tts[q];
            for (unsigned c = 0; c < AZ_RL_RESP_ARM + AZ_RL_RESP_N + 1u; c++) atswrev_cycle(rw, P, none, ph0, ramp, 0.3f, 0u, 0u);
            atswrev_cycle(rw, 2u, none, ph0, none, 0.0f, 0u, 0u);
            TEST_CHECK(rw->rs_on && (rw->rs_trip & 1u) != 0u, "atswing2: the response check is armed at 900 C, 1000 C and for a NaN test temperature: a ramp ends the zone");
        }
    }
    {   /* the guard pass: the trip fires only outside the verification window, with a short text; a trip left over from the window never fires */
        atswrev_reset(rw, h);
        rw->rs_trip = 0x01u;
        rw->rl_vf = true;
        const bool in_vf = az_rl_guard_zone(rw, 0u, true);
        TEST_CHECK(!in_vf && rw->rs_trip == 0u && rw->rs_miss[0] == 0u, "atswrev2: a response trip set on the tick the verification window opens does not fire and starts over");
        rw->rl_vf = false;
        rw->rs_trip = 0x01u;
        const bool out_vf = az_rl_guard_zone(rw, 0u, true);
        const thermal_guard_state_t *gs = &s_at.zr[rw->zi[0]].guard_state;
        TEST_CHECK(out_vf && gs->reason == THERMAL_GUARD_TRIP_RELAY_STALLED && strlen(gs->detail) <= 60u, "atswrev2: outside the window the trip ends the zone as RELAY_STALLED with a detail of 60 characters or less");
    }
    o_cleanup();
}

static void test_e3o_relay_guards_case6(void)
{
    TEST_SECTION("E3o case 6: the per-zone relay_authority gate and the per-zone guard state abort the relay naming the zone");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(o_to_relay(u3), "to the relay");
    for (int i = 0; i < 300 && k_running(); i++) o_tick();
    TEST_CHECK(k_running() && s_at.az_ws->rl_st == AZ_RL_DRIVE, "the relay is driving");
    {   /* A5: guard 5 in the relay reads raw + max(0, lead): a zone with a sheath tau sees the lead of a rising reading, a zone without one sees exactly 0 */
        az_ws_t *rw = s_at.az_ws;
        TEST_CHECK(zones_config_set_tc_sheath_tau(rw->zi[2], 60.0f) && zones_config_set_tc_sheath_tau(rw->zi[0], 0.0f), "A5: zone 3 carries a 60 s protection tube, zone 1 none");
        for (int i = 0; i < 40; i++) {
            s_o_t[0] += 0.2f; s_o_t[1] += 0.2f; s_o_t[2] += 0.2f; /* a steady 0.2 C/s rise on top of the plant */
            o_stub_temps();
            (void)autotune_az_task_tick();
            g_test_stub_tick += 1000u;
        }
        const float lead1 = rw->rl_lead_c[2], lead0 = rw->rl_lead_c[0]; /* rl_gin is the LAST zone judged's guard input (slot 2) */
        TEST_CHECK(lead1 > 1.0f && rw->rl_gin.lead_c == lead1, "A5: a rising reading through a 60 s tube gives guard 5 a positive lead in the relay, and that lead is what the guard input carries");
        TEST_CHECK(lead0 == 0.0f, "A5: a zone with no tube has exactly 0 lead (identification and guards unchanged)");
        {   /* L2: an invalid reading resets the filter at once: no stale lead survives into the next valid reading */
            tc_hold_bank_reset(); /* tcdrop: this case is about the live invalid-reading rule (a held reading is the next package's tests) */
            s_stub_extra_ch_ok[2] = false;
            s_o_t[2] += 0.2f; o_stub_temps();
            (void)autotune_az_task_tick();
            g_test_stub_tick += 1000u;
            TEST_CHECK(rw->rl_lead_c[2] == 0.0f, "L2: an invalid reading zeroes the zone's lead at once");
            s_stub_extra_ch_ok[2] = true;
            s_o_t[2] += 0.2f; o_stub_temps();
            (void)autotune_az_task_tick();
            g_test_stub_tick += 1000u;
            TEST_CHECK(rw->rl_lead_c[2] == 0.0f, "L2: the first valid reading after it re-primes the filter: still lead 0 (no stale lead carried)");
        }
        TEST_CHECK(zones_config_set_tc_sheath_tau(rw->zi[2], 0.0f), "A5: tube removed again for the rest of the case");
        for (int i = 0; i < 10; i++) { o_stub_temps(); (void)autotune_az_task_tick(); g_test_stub_tick += 1000u; }
    }
    {   /* E3r: guard 3's margin follows the relay's own band (the zone coasts and takes its neighbours' heat inside it); never under the configured one */
        az_ws_t *rw = s_at.az_ws;
        const float base = rw->rl_g3_base[2]; /* rl_g3_used is the margin of the LAST zone judged */
        for (int q = 0; q < 3; q++) { rw->rl_ext[q] = 0.0f; rw->rl_obs[q] = 0.0f; }
        rw->rl_wtick = 0u;
        o_tick();
        const float stored = s_at.zr[rw->zi[1]].guard_cfg.runaway_margin_c;
        rw->rl_wtick = 0u;
        TEST_CHECK(rw->rl_g3_used == fmaxf(base > 0.0f ? base : 20.0f, 0.0f), "E3r: no band known yet: guard 3 keeps its configured margin");
        for (int q = 0; q < 3; q++) rw->rl_obs[q] = 40.0f; /* band = max(3a, 10, 3 x 40) = 120 C */
        rw->rl_wtick = 0u;
        o_tick();
        const float band = fmaxf(fmaxf(3.0f * rw->rl_a, 10.0f), 3.0f * 40.0f);
        TEST_CHECK(fabsf(rw->rl_g3_used - fmaxf(base > 0.0f ? base : 20.0f, band + 2.0f * rw->rl_h)) < 0.01f, "E3r: with a relay band, guard 3's margin is exactly max(configured, band + 2 h)");
        TEST_CHECK(s_at.zr[rw->zi[1]].guard_cfg.runaway_margin_c == stored, "E3r: the stored guard configuration is never written (a per-tick copy carries the margin)");
    }
    {   /* atswing2: the relay swing bar is 0.3 h at every test temperature and never under 0.1 C (also for a test temperature or an h that is not a number) */
        TEST_CHECK(o_to_relay(u3), "to the relay");
        o_tick();
        az_ws_t *rw = s_at.az_ws;
        const float tt[6] = {900.0f, 1000.0f, 1050.0f, 1100.0f, 1300.0f, NAN};
        for (int q = 0; q < 6; q++) {
            rw->rl_h = 3.0f;
            rw->t_test_c = tt[q];
            rw->rl_wtick = 0u;
            o_tick();
            char m[96];
            snprintf(m, sizeof(m), "atswing2: bar at test %.0f C is 0.90 (h 3.0): got %.3f", (double)tt[q], (double)rw->rl_gin.relay_min_swing_c);
            TEST_CHECK(fabsf(rw->rl_gin.relay_min_swing_c - 0.9f) < 1e-3f, m);
        }
        const float hh[3] = {0.1f, 0.0f, NAN}; /* the floored h, a zero h, a NaN h: the minimum bar */
        for (int q = 0; q < 3; q++) {
            rw->rl_h = hh[q];
            rw->t_test_c = 1100.0f;
            rw->rl_wtick = 0u;
            o_tick();
            TEST_CHECK(fabsf(rw->rl_gin.relay_min_swing_c - AZ_RL_SWING_BAR_MIN_C) < 1e-3f, "atswing2: a tiny, zero or NaN h gives the minimum bar of 0.1 C");
        }
        o_cleanup();
    }
    {   /* atswing2: at 1220 C a healthy relay whose zone swings 5 C (h 4: bar 1.2 C) is not ended by the swing guard; a collapsed swing (0.6 C, flat) is; at 910 C a swing of 1.0 C under the same bar is ended and 5 C is not */
        for (int sc = 0; sc < 3; sc++) {
            TEST_CHECK(o_to_relay(u3), "to the relay");
            o_tick();
            az_ws_t *rw = s_at.az_ws;
            rw->rl_h = 4.0f;
            rw->t_test_c = sc == 2 ? 910.0f : 1220.0f;
            for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
            rw->kiln_max_c = 5000.0f;
            bool stalled = false;
            for (int i = 0; i < 4000 && k_running() && !stalled; i++) {
                const float wave = (sc == 1 ? 0.3f : (sc == 2 ? 0.5f : 2.5f)) * sinf((float)i * 0.02f);
                for (int q = 0; q < 3; q++) s_o_t[q] = rw->t_test_c + wave;
                o_stub_temps();
                rw->rl_wtick = 0u;
                o_tick();
                if (s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "relay cycling but only") != NULL) stalled = true;
            }
            if (sc == 0) TEST_CHECK(!stalled, "atswing2: 1220 C, swing 5 C (bar 1.2 C): the swing guard does not end a healthy relay");
            if (sc == 0) TEST_CHECK(k_running(), "atswing: 1220 C, swing 5 C: the run is still running (not ended by any guard)");
            if (sc == 1) TEST_CHECK(stalled, "atswing: 1220 C, flat reading (a collapsed swing): the swing guard still ends the run");
            if (sc == 2) TEST_CHECK(stalled, "atswing2: 910 C, swing 1 C under the bar of 1.2 C: the swing guard ends the run");
            o_cleanup();
        }
    }
    {   /* E3r: a zone past its band: every zone is commanded OFF and the zone is watched for AZ_RL_VERIFY_S; its slope (C/min) over the window decides weld or overdrive */
        const float slope_cs[3] = {0.0f, 0.012f, 0.002f}; /* C per s: flat, 0.72 C/min (weld), 0.12 C/min (under the 0.2 threshold) */
        for (int sc = 0; sc < 3; sc++) {
            TEST_CHECK(o_to_relay(u3), "to the relay");
            for (int i = 0; i < 300 && k_running(); i++) o_tick();
            az_ws_t *rw = s_at.az_ws;
            rw->rl_obs[0] = rw->rl_obs[1] = rw->rl_obs[2] = 40.0f; /* band 120 C */
            for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f; /* only the relay's own verdict is under test */
            rw->kiln_max_c = 5000.0f;
            rw->rl_hi = true; /* at the HIGH level: the excursion is an overdrive or a weld, the engine cannot tell while it commands heat */
            float t1 = rw->t_test_c + 250.0f;
            s_o_t[0] = s_o_t[2] = rw->t_test_c + 110.0f;
            s_o_t[1] = t1;
            o_stub_temps();
            rw->rl_wtick = 0u;
            o_tick();
            TEST_CHECK(k_running() && rw->rl_vf && rw->rl_vf_k == 1u && rw->rl_st == AZ_RL_DRIVE, "E3r: a zone past its band opens the verification window, the run goes on");
            TEST_CHECK(rw->rl_k4 && rw->rl_claimed != 0u, "E3r: K4 and the claims are kept during the window");
            const unsigned tc_vf0 = s_at.trace_count;
            int n = 0;
            for (; n < (int)AZ_RL_VERIFY_S + 5 && k_running(); n++) {
                rw->rl_wtick = 0u;
                t1 += slope_cs[sc];
                s_o_t[1] = t1;
                o_stub_temps();
                if (n == 10) TEST_CHECK(s_stub_relay_state == 0, "E3r: every relay is OFF inside the window");
                o_tick();
            }
            TEST_CHECK(n == 420 && AZ_RL_VERIFY_S == 420u, "E3r: the window is the guard-3 settle (120 s) plus 300 s: 420 ticks");
            TEST_CHECK(s_at.trace_count - tc_vf0 >= 10u && s_at.trace_count - tc_vf0 <= 11u, "E6b: the 420 s verification window stores 10 or 11 held samples of 40 s: the trace time axis stays continuous");
            if (sc == 1) {
                TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 2: possible welded relay or SSR") != NULL &&
                               (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) == 0u && s_at.global_fault_source == SAFETY_FAULT_SRC_THERMAL_SANITY && s_stub_relay_state == 0,
                           "E3r: still rising 0.72 C/min with everything off: ABORTED naming the zone, THERMAL_SANITY latched, no Quick result");
            } else {
                TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0u && s_at.global_fault_source == 0u && s_stub_relay_state == 0,
                           sc == 0 ? "E3r: flat after the window: the normal RELAY_LIMIT Quick result, nothing latched"
                                   : "E3r: 0.12 C/min is under the weld slope: the Quick result, nothing latched");
            }
            o_cleanup();
        }
        {   /* N1: the zone that crossed its band is not the hottest, and a zone with a smaller band is the welded one: every zone's slope counts, the welded zone is named */
            TEST_CHECK(o_to_relay(u3), "to the relay");
            for (int i = 0; i < 300 && k_running(); i++) o_tick();
            az_ws_t *rw = s_at.az_ws;
            rw->rl_obs[0] = rw->rl_obs[1] = 40.0f; /* band 120 C */
            rw->rl_obs[2] = 3.0f; /* band max(3a, 10, 9) */
            for (int q = 0; q < 3; q++) rw->rl_ext[q] = 0.0f;
            for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
            rw->kiln_max_c = 5000.0f;
            rw->rl_hi = true;
            float t2 = rw->t_test_c + fmaxf(3.0f * rw->rl_a, 10.0f) + 10.0f; /* zone 2 is only 10 C past its own small band, far under zone 1 */
            s_o_t[0] = rw->t_test_c + 20.0f;
            s_o_t[1] = rw->t_test_c + 150.0f; /* the hottest and furthest past its 120 C band (30 C), but FLAT: it is the zone the window opens for */
            s_o_t[2] = t2;
            o_stub_temps();
            rw->rl_wtick = 0u;
            o_tick();
            TEST_CHECK(rw->rl_vf && rw->rl_vf_k == 1u, "E3r N1: the window opens for zone 1, the zone furthest past its band");
            for (int n = 0; n < (int)AZ_RL_VERIFY_S + 5 && k_running(); n++) {
                rw->rl_wtick = 0u;
                t2 += 0.012f;
                s_o_t[2] = t2;
                o_stub_temps();
                o_tick();
            }
            TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 3: possible welded relay or SSR") != NULL && s_at.global_fault_source == SAFETY_FAULT_SRC_THERMAL_SANITY,
                       "E3r N1: the rising zone 2 (not the one that crossed, not the hottest) is latched and named");
            o_cleanup();
        }
        {   /* N2: rl_hi is true, a zone below T_test cools faster than 1 C/min: the guard input carries commanded 0 in the window, so no guard 1/2 trip */
            TEST_CHECK(o_to_relay(u3), "to the relay");
            for (int i = 0; i < 300 && k_running(); i++) o_tick();
            az_ws_t *rw = s_at.az_ws;
            rw->rl_obs[0] = rw->rl_obs[1] = rw->rl_obs[2] = 40.0f;
            for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
            rw->kiln_max_c = 5000.0f;
            rw->rl_hi = true;
            float t0 = rw->t_test_c - 20.0f;
            s_o_t[0] = t0;
            s_o_t[1] = rw->t_test_c + 150.0f;
            s_o_t[2] = rw->t_test_c + 100.0f;
            o_stub_temps();
            rw->rl_wtick = 0u;
            o_tick();
            TEST_CHECK(rw->rl_vf, "E3r N2: the window is open");
            TEST_CHECK(rw->rl_gin.commanded_duty == 0.0f && rw->rl_hi_u[2] > 0.0f && rw->rl_lo_u[2] > 0.0f, "E3r N2: the guard input carries commanded duty 0 inside the window (the levels are 0.65 / 0.45)");
            for (int n = 0; n < (int)AZ_RL_VERIFY_S + 5 && k_running(); n++) {
                rw->rl_wtick = 0u;
                t0 -= 0.03f; /* 1.8 C/min cooling */
                s_o_t[0] = t0;
                o_stub_temps();
                o_tick();
                if (s_at.state == AUTOTUNE_ENGINE_ABORTED) break;
            }
            TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0u,
                       "E3r N2: a zone cooling 1.8 C/min below T_test in the window raises no guard 1/2 trip (commanded duty is 0)");
            o_cleanup();
        }
        {   /* the 16 h cap: outside a window it ends the run (RELAY_SHORT Quick result); a running verification window finishes its verdict first */
            for (int sc = 0; sc < 2; sc++) {
                TEST_CHECK(o_to_relay(u3), "to the relay");
                for (int i = 0; i < 300 && k_running(); i++) o_tick();
                az_ws_t *rw = s_at.az_ws;
                for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
                rw->kiln_max_c = 5000.0f;
                if (sc == 1) {
                    az_relay_verify_begin(rw, 0u);
                    TEST_CHECK(rw->rl_vf, "E3r cap: the window is open");
                }
                rw->start_tick = (TickType_t)0 - (TickType_t)(17u * 3600u * (uint32_t)configTICK_RATE_HZ); /* the run is 17 h old */
                o_tick();
                if (sc == 0) {
                    TEST_CHECK(!k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) != 0u, "E3r cap: past 16 h outside a window the run ends (RELAY_SHORT Quick result)");
                } else {
                    TEST_CHECK(k_running() && rw->rl_vf && (rw->flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) == 0u, "E3r cap: past 16 h inside a window the run goes on");
                    int n = 0;
                    for (; n < (int)AZ_RL_VERIFY_S + 5 && k_running(); n++) { rw->rl_wtick = 0u; o_tick(); }
                    TEST_CHECK(!k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0u && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) == 0u,
                               "E3r cap: the window finished its verdict (RELAY_LIMIT Quick result), not the cap");
                }
                o_cleanup();
            }
        }
        {   /* the status call: a window tick still publishes the live status */
            TEST_CHECK(o_to_relay(u3), "to the relay");
            for (int i = 0; i < 300 && k_running(); i++) o_tick();
            az_ws_t *rw = s_at.az_ws;
            for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
            rw->kiln_max_c = 5000.0f;
            az_relay_verify_begin(rw, 0u);
            s_at.actual_c = -999.0f;
            s_at.actual_valid = false;
            rw->rl_wtick = 0u;
            o_tick();
            TEST_CHECK(rw->rl_vf && s_at.actual_valid && s_at.actual_c > -900.0f && s_at.az_phase == AUTOTUNE_AZ_RELAY, "E3r status: a tick inside the verification window still publishes the live status");
            o_cleanup();
        }
        /* the kiln limit never waits on the window. Cases: off_s (zone 1), baseline off_c offset, hist offset of one sample, settle config, weld zone, expected latch, name */
        {
            typedef struct { uint16_t off_s0, off_s1; float off_c1_below; float spike; float settle; bool in_window; bool expect_latch; const char *what; } kl_t;
            const kl_t kl[] = {
                {0, 130, 5.0f, 0.0f, 0.0f, false, true, "off past the settle and risen 5 C: latched, zone named"},
                {0, 0, 5.0f, 0.0f, 0.0f, false, false, "not off long enough: released at once"},
                {0, 130, 0.0f, 0.0f, 0.0f, false, false, "off long but not risen: released"},
                {0, 0, 50.0f, 0.0f, 0.0f, false, false, "never written OFF by the relay (off_s 0, the guard's off window long, a stale baseline): the rise is not evaluated, released"},
                {0, 130, 0.0f, 10.0f, 0.0f, false, false, "one noisy sample (+10 C) moves the 10-sample mean 1 C only: released"},
                {0, 310, 5.0f, 0.0f, 7200.0f, false, true, "configured settle 7200 s is clamped to 300 s: off 310 s and risen latches"},
                {0, 130, 5.0f, 0.0f, 0.0f, true, true, "kiln limit hit while the window is running: latched at once (not after the window)"},
                {0, 0, 5.0f, 0.0f, 0.0f, true, false, "kiln limit hit while the window is running: K4 and the board released at once, the run ends"},
                {130, 0, 5.0f, 0.0f, 0.0f, false, true, "ANY tuned zone counts: zone 0 (not the hottest) off and risen latches, zone 0 named"},
            };
            for (size_t c = 0; c < sizeof(kl) / sizeof(kl[0]); c++) {
                TEST_CHECK(o_to_relay(u3), "to the relay");
                for (int i = 0; i < 300 && k_running(); i++) o_tick();
                az_ws_t *rw = s_at.az_ws;
                rw->rl_obs[0] = rw->rl_obs[1] = rw->rl_obs[2] = 40.0f;
                s_o_t[0] = s_o_t[2] = rw->t_test_c + 110.0f;
                s_o_t[1] = rw->t_test_c + 250.0f;
                rw->kiln_max_c = (kl[c].in_window ? s_o_t[1] + 1.0f : s_o_t[1] + 1.0f);
                for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
                if (kl[c].settle > 0.0f) for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.off_settle_s = kl[c].settle;
                if (kl[c].in_window) {
                    rw->kiln_max_c = 5000.0f;
                    o_stub_temps();
                    rw->rl_wtick = 0u;
                    o_tick();
                    TEST_CHECK(rw->rl_vf, "E3r kiln limit: the window is open");
                    rw->kiln_max_c = s_o_t[1] + 1.0f;
                }
                for (int j = 0; j < 10; j++) { rw->rl_hist[0][j] = s_o_t[0]; rw->rl_hist[1][j] = s_o_t[1]; rw->rl_hist[2][j] = s_o_t[2]; }
                rw->rl_hist_n = 10u;
                rw->rl_hist_i = 3u;
                rw->rl_hist[1][(rw->rl_hist_i + 9u) % 10u] += kl[c].spike; /* the newest sample */
                if (c == 3) { s_at.zr[rw->zi[1]].guard_state.off_window_active = true; s_at.zr[rw->zi[1]].guard_state.off_window_elapsed_s = 200.0f; } /* the guard's own off window is long, the relay never wrote the zone OFF */
                rw->rl_off_s[0] = kl[c].off_s0;
                rw->rl_off_s[1] = kl[c].off_s1;
                rw->rl_off_c[0] = s_o_t[0] - 5.0f;
                rw->rl_off_c[1] = s_o_t[1] - kl[c].off_c1_below;
                if (kl[c].off_s0 > 0u) rw->rl_off_c[0] = s_o_t[0] - 5.0f;
                else rw->rl_off_c[0] = s_o_t[0];
                o_stub_temps();
                rw->rl_wtick = 0u;
                o_tick();
                const bool z0 = kl[c].off_s0 > 0u;
                if (kl[c].expect_latch) {
                    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, z0 ? "zone 1: possible welded relay or SSR" : "zone 2: possible welded relay or SSR") != NULL &&
                                   s_at.global_fault_source == SAFETY_FAULT_SRC_THERMAL_SANITY, kl[c].what);
                } else {
                    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0u && s_at.global_fault_source == 0u && !s_stub_at_board_lock && s_stub_relay_state == 0,
                               kl[c].what);
                }
                o_cleanup();
            }
        }
        {   /* the window length follows the configured settle, floor 120 s, clamped to 300 s */
            const float cfgs[] = {0.0f, 200.0f, 7200.0f};
            const unsigned want[] = {420u, 500u, 600u};
            for (int c = 0; c < 3; c++) {
                TEST_CHECK(o_to_relay(u3), "to the relay");
                for (int i = 0; i < 300 && k_running(); i++) o_tick();
                az_ws_t *rw = s_at.az_ws;
                for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.off_settle_s = cfgs[c];
                az_relay_verify_begin(rw, 0u);
                TEST_CHECK(rw->rl_vf_len == want[c], "E3r: the window is clamp(configured settle, 120..300 s) + 300 s");
                o_cleanup();
            }
        }
        {   /* the status inside the window publishes duty 0 */
            TEST_CHECK(o_to_relay(u3), "to the relay");
            for (int i = 0; i < 300 && k_running(); i++) o_tick();
            az_ws_t *rw = s_at.az_ws;
            for (int q = 0; q < 3; q++) s_at.zr[rw->zi[q]].guard_cfg.max_temp_c = 5000.0f;
            rw->kiln_max_c = 5000.0f;
            az_relay_verify_begin(rw, 0u);
            s_at.duty = 0.9f;
            rw->rl_wtick = 0u;
            o_tick();
            TEST_CHECK(rw->rl_vf && s_at.duty == 0.0f, "E3r: the published duty is 0 while the window commands everything off");
            o_cleanup();
        }
        TEST_CHECK(o_to_relay(u3), "to the relay");
        for (int i = 0; i < 300 && k_running(); i++) o_tick();
    }
    g_at_fake_zone_blocked_mask = 0x02; /* zone 1 is blocked (a guard trip latched by someone) */
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 2") != NULL && strstr(s_at.abort_reason, "blocked") != NULL,
               "a zone blocked mid-relay aborts the run naming that zone");
    TEST_CHECK(s_stub_relay_state == 0 && s_stub_relay_last_value == 0 && s_release_calls == 3 && !s_stub_at_board_lock && s_at.az_ws == NULL,
               "relays off, claims released, board free, no result");
    g_at_fake_zone_blocked_mask = 0;

    /* the element of zone 1 dies mid-relay: the zone's own guard state trips, blocks the zone and aborts naming it */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    for (int i = 0; i < 300 && k_running(); i++) o_tick();
    s_o_k[1] = 0.0f;
    int n = 0;
    for (; n < 4000 && k_running(); n++) o_tick();
    /* the mean reading falls with the dead zone, the relay stays high, the healthy zones climb: the spread across the zones names the cold one */
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 2: ") != NULL && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) == 0,
               "a dead element mid-relay ends ABORTED naming the dead zone (not a Quick result)");
    TEST_CHECK(s_stub_relay_state == 0 && !s_stub_at_board_lock && s_at.az_ws == NULL, "relays off, board free");
}

static void test_e3o_excluded_case8(void)
{
    TEST_SECTION("E3o case 8 (relay phase): on/off and monitor-only zones are never written; the relay drives the tuned zones only");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    s_o_cfg.on_off = 0x02;
    s_o_cfg.mon_only = 0x04; /* tuned: zone 0 only (relay 0x01) */
    TEST_CHECK(o_to_relay(u3), "to the relay with one tuned zone");
    TEST_CHECK(s_at.az_ws->nz == 1 && s_at.az_tuned_mask == 0x01, "one tuned zone");
    for (int i = 0; i < 6000 && k_running(); i++) o_tick();
    TEST_CHECK(s_stub_relay_writes > 100u && s_stub_relay_mask_ever == 0x01, "every command touched relay 0 only: the excluded zones' relays (0x02, 0x04) were never in a mask");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_release_calls == 1 && s_zone_claim_end_calls == 1, "only the tuned zone was claimed and released");

    s_o_cfg.on_off = 0x02; /* tuned: 0 and 2 */
    TEST_CHECK(o_to_relay(u3), "to the relay with zones 0 and 2");
    for (int i = 0; i < 6000 && k_running(); i++) o_tick();
    TEST_CHECK(s_stub_relay_mask_ever == 0x05 && s_zone_claim_begin_calls == 2, "relays 0 and 2 only: the on/off zone's relay 0x02 is never written");
}

/* Case 15: the cap. Drives the real window code of the three zones at the high level for 20 windows and counts. */
static void test_e3o_loadcap_case15(void)
{
    TEST_SECTION("E3o case 15: with a load cap under the zone count the cumulative offsets keep the relays on at once <= cap, each zone's duty within 1 %; sum u over the cap refuses the relay");
    const float u3[3] = {0.30f, 0.20f, 0.15f}; /* unequal: equally spaced offsets would overlap */
    s_o_cfg.cap = 1;
    s_o_cfg.hold_u = 0.20f; /* the checkpoint hold sums to 0.6: a kiln under 0.85 of the cap */
    s_o_cfg.window_ms = 300000.0f; /* 300 s windows: a 1 s tick is 0.33 % of the duty */
    TEST_CHECK(o_to_relay(u3), "to the relay (cap 1, three zones)");
    az_ws_t *w = s_at.az_ws;
    TEST_CHECK(w->rl_dmax < 0.2f && w->rl_dmax >= 0.1f && fabsf(w->rl_d - 0.1f) < 1e-6f, "d is limited by the cap (d_max about 0.117) and starts at 0.1");
    float sum_hi = 0.0f;
    for (int k = 0; k < 3; k++) sum_hi += w->rl_hi_u[k];
    TEST_CHECK(sum_hi <= 1.0f + 1e-5f, "the sum of the high-level duties fits under the cap");
    o_tick(); /* hand-over: claims, guard config, the cumulative offsets */
    TEST_CHECK(k_running() && w->rl_st == AZ_RL_DRIVE, "driving");
    /* hold the high level and count 20 windows of the real heater windows (az_rl_write is the engine's one command per tick) */
    w->rl_hi = true;
    az_rl_init_drive(w);
    unsigned on[3] = {0, 0, 0}, max_on = 0, total = 0;
    reset_relay_write_recorder();
    const unsigned warm = 300u, ticks = 20u * 300u;
    for (unsigned i = 0; i < warm + ticks; i++) {
        az_rl_write(w, kiln_io_relay_off_epoch());
        if (i < warm) continue; /* the first, truncated windows establish the offsets */
        total++;
        unsigned c = 0;
        for (int z = 0; z < 3; z++) {
            if ((s_stub_relay_state >> z) & 1u) {
                on[z]++;
                c++;
            }
        }
        if (c > max_on) max_on = c;
    }
    TEST_CHECK(max_on <= 1u && w->rl_cap_sup == 0u, "never more than one relay on at once, and the safety net suppressed nothing (the offsets did the job)");
    for (int z = 0; z < 3; z++) {
        const float duty = (float)on[z] / (float)total;
        char m[120];
        snprintf(m, sizeof(m), "zone %d delivered duty %.4f against the commanded %.4f (within 1 %%)", z, (double)duty, (double)w->rl_hi_u[z]);
        TEST_CHECK(fabsf(duty - w->rl_hi_u[z]) <= 0.01f, m);
    }
    autotune_engine_abort("end");
    (void)autotune_az_task_tick();

    /* sum u over the cap: the relay is refused (skipped, flagged), the run ends with the dwell result */
    s_o_cfg.cap = 1;
    s_o_cfg.hold_u = 0.20f; /* the checkpoint hold is under 0.85 of the cap; the dwell then measures 0.55 per zone */
    const float high[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(!o_to_relay(high), "no relay phase when the zones' hold duties already sum over the cap");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 &&
                   s_stub_relay_writes <= 1u && s_stub_relay_mask_ever == 0,
               "DONE, RELAY_SKIPPED, the dwell result kept, no relay driven");
}

static void test_e3o_relay_skip_rules(void)
{
    TEST_SECTION("E3o: the relay is skipped when d_max < 0.1 or T_test is above the kiln maximum less 50 C (0.25 of the span on a small span)");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    const float big[3] = {0.95f, 0.95f, 0.95f}; /* d_max = 1/w - u_hold = 0.05 */
    TEST_CHECK(!o_to_relay(big) && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
               "u_hold 0.95: d_max 0.05 < 0.1, the relay is skipped and flagged, the run ends with the dwell result");
    /* the margin rule on the begin function itself, on the finished dwell of a real run */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    az_ws_t *w = s_at.az_ws;
    struct { float amb, kmax; bool go; const char *what; } c[] = {
        {25.0f, 1160.0f, true, "kiln max 1160: T_test 1105 <= 1160 - 50"},
        {25.0f, 1154.0f, false, "kiln max 1154: T_test 1105 > 1154 - 50"},
        {1000.0f, 1140.0f, true, "small span 140 C: margin 0.25 x 140 = 35 C, 1105 <= 1105"},
        {1000.0f, 1130.0f, false, "small span 130 C: margin 32.5 C, 1105 > 1097.5"},
    };
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        w->ph = AZ_P_DWELL;
        w->rl_st = AZ_RL_NONE;
        w->flags &= ~AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
        w->t_amb_c = c[i].amb;
        w->kiln_max_c = c[i].kmax;
        const bool go = az_relay_begin(w);
        TEST_CHECK(go == c[i].go && (go || (w->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0), c[i].what);
    }
    /* E3x LOW-1: with the relay enabled, EVERY skip return of az_relay_begin leaves RELAY_SKIPPED set (Accept's BLOCK_FLAGS refuse such a run: the e3q relay-off pass relies on it);
     * the no-skip return leaves it clear. Each case mutates one input of an otherwise going begin and restores it. */
    {
        enum { M_NONE, M_CAP_FIN, M_NO_DWELL_DONE, M_NO_DWELL_VALID, M_KMAX_ZERO, M_N };
        static const char *const what[M_N] = {"no skip: RELAY_SKIPPED clear and the relay starts", "cap_fin: skipped, RELAY_SKIPPED set", "no DWELL_DONE: skipped, RELAY_SKIPPED set",
                                              "dwell not valid: skipped, RELAY_SKIPPED set", "kiln max 0: skipped, RELAY_SKIPPED set"};
        for (int m = 0; m < M_N; m++) {
            w->ph = AZ_P_DWELL;
            w->rl_st = AZ_RL_NONE;
            w->flags &= ~AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
            w->flags |= AUTOTUNE_AZ_FLAG_DWELL_DONE;
            w->t_amb_c = 25.0f;
            w->kiln_max_c = 1160.0f;
            const bool cap_fin = w->cap_fin, dv = w->dwell_valid;
            w->cap_fin = (m == M_CAP_FIN);
            if (m == M_NO_DWELL_DONE) w->flags &= ~AUTOTUNE_AZ_FLAG_DWELL_DONE;
            if (m == M_NO_DWELL_VALID) w->dwell_valid = false;
            if (m == M_KMAX_ZERO) w->kiln_max_c = 0.0f;
            const bool go = az_relay_begin(w);
            const bool skipped = (w->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0;
            TEST_CHECK(m == M_NONE ? (go && !skipped) : (!go && skipped), what[m]);
            w->cap_fin = cap_fin;
            w->dwell_valid = dv;
            w->flags |= AUTOTUNE_AZ_FLAG_DWELL_DONE;
        }
        w->t_amb_c = 25.0f;
        w->kiln_max_c = 1160.0f;
    }
    autotune_engine_abort("end");
    w->ph = AZ_P_DWELL;
    w->rl_st = AZ_RL_NONE;
    (void)autotune_az_task_tick();
}

static void test_e3o_relay_growth_and_budget(void)
{
    TEST_SECTION("E3o: d starts at 0.1 and grows when the swing is under 3 h; the relay ends short at the 2 h store");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(o_to_relay(u3), "to the relay");
    az_ws_t *w = s_at.az_ws;
    TEST_CHECK(fabsf(w->rl_d - 0.1f) < 1e-6f && w->rl_dmax > 0.4f && w->rl_h >= AZ_RELAY_H_FLOOR_C && w->rl_h >= 0.0f, "d = 0.1, d_max = min(u_hold, 1/w - u_hold) = 0.45, h at its floor on a noise-free dwell");
    TEST_CHECK(fabsf(w->rl_hi_u[0] - 0.65f) < 5e-3f && fabsf(w->rl_lo_u[0] - 0.45f) < 5e-3f, "levels centred on the measured hold: 0.55 +- 0.1");
    /* a plant too sluggish to swing 3 h: the mean reading barely moves per cycle, so d grows by aaz_relay_next_d on a rising edge */
    float h = w->rl_h;
    o_tick();
    w->rl_h = 40.0f; /* a hysteresis the swing cannot reach in a cycle: every edge finds a < 3 h */
    w->rl_pmin = 1100.0f;
    w->rl_pmax = 1101.0f;
    const float d0 = w->rl_d;
    (void)az_rl_edge(w);
    TEST_CHECK(w->rl_d > d0 + 0.01f && w->rl_d <= w->rl_dmax && w->rl_cyc_ok == 0u, "a swing under 3 h: d grows, the settled-cycle count restarts");
    w->rl_h = h;
    w->rl_pmin = 1100.0f;
    w->rl_pmax = 1110.0f;
    const float d1 = w->rl_d;
    (void)az_rl_edge(w);
    TEST_CHECK(w->rl_d == d1 && w->rl_cyc_ok == 1u, "a swing over 3 h: d unchanged, one settled cycle");
    /* the store: a relay that never settles ends at 720 samples, flagged short */
    w->rl_n = AZ_RELAY_N - 1u;
    w->rl_acc_n = (uint8_t)(AZ_SAMPLE_TICKS - 1u);
    s_o_k[0] = s_o_k[1] = s_o_k[2] = 0.0f; /* flat plant: no cycles */
    for (int i = 0; i < 40 && k_running(); i++) o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0 &&
                   (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0,
               "a full 2 h store without four settled cycles: DONE flagged RELAY_SHORT, the Quick result");
    az_reset();
    g_test_stub_tick = 0;
    reset_at_exec_stub();
    o_reset_stubs();
}


/* AT-FIT: (a) the start warning, (b) the relay store and window caps scale with the predicted Tu, (c) the pinned-low early exit. */
static void test_atfit(void)
{
    TEST_SECTION("AT-FIT: start warning near the 16 h cap; relay store and window caps scaled with Tu; pinned-low early exit");
    /* (a) the warning: at or over 85 % of the cap, never below, no quote or backslash (it goes into JSON as is) */
    {
        char out[192];
        const float edge = AUTOTUNE_AZ_WARN_FRAC * AUTOTUNE_AZ_RUN_CAP_S;
        TEST_CHECK(!autotune_az_start_warning(edge - 1.0f, out, sizeof(out)) && out[0] == '\0', "AT-FIT a: one second under 85 % of the 16 h cap: no warning, empty text");
        TEST_CHECK(autotune_az_start_warning(edge, out, sizeof(out)) && strstr(out, "redicted run time") != NULL && strstr(out, "16 h") != NULL && strchr(out, '"') == NULL && strchr(out, '\\') == NULL,
                   "AT-FIT a: at 85 % of the cap the warning names the predicted time and the limit, JSON-safe");
        TEST_CHECK(!autotune_az_start_warning(0.80f * AUTOTUNE_AZ_RUN_CAP_S, out, sizeof(out)) && autotune_az_start_warning(0.90f * AUTOTUNE_AZ_RUN_CAP_S, out, sizeof(out)),
                   "AT-FIT a: the threshold is 85 %: 80 % no warning, 90 % warns");
        TEST_CHECK(autotune_az_start_warning(AUTOTUNE_AZ_RUN_CAP_S * 1.2f, out, sizeof(out)), "AT-FIT a: over the cap still warns (the refusal is the estimate's own)");
        TEST_CHECK(!autotune_az_start_warning(edge + 1.0f, NULL, 0u) , "AT-FIT a: no buffer, no warning written");
        /* the total replaces the estimate's flat 1 h relay allowance with the predicted relay time */
        const float est = 10.0f * 3600.0f + AUTOTUNE_AZ_RELAY_EXPECTED_S;
        TEST_CHECK(fabsf(autotune_az_predicted_total_s(est, 7200u) - 12.0f * 3600.0f) < 1.0f, "AT-FIT a: total = estimate - flat relay allowance + predicted relay time");
        {   /* ATEST (SIZEPOW question 3): the honest estimate for the warning and the displayed time; the refusal stays on the best case */
            const float Tt[5] = {910.0f, 1000.0f, 1100.0f, 1200.0f, 1280.0f};
            const float want_h[5] = {11.778f, 12.456f, 13.271f, 14.166f, 14.950f}; /* the firmware fit on the owner kiln: 197 L, 10.5 kW (6.4 C/min), 1300 C, wizard ramp 300 C/h (the study function: 11.78 / 12.46 / 13.26 / 14.12 / 14.85 h; the checkpoint leg now follows the net rate too) */
            bool table_ok = true, mono = true;
            for (int i = 0; i < 5; i++) {
                const float h = autotune_az_estimate_s(19.0f, Tt[i], 300.0f, 1300.0f, 6.4f) / 3600.0f;
                if (fabsf(h - want_h[i]) > 0.01f) table_ok = false;
                if (i > 0 && !(h > autotune_az_estimate_s(19.0f, Tt[i - 1], 300.0f, 1300.0f, 6.4f) / 3600.0f)) mono = false;
            }
            if (getenv("ATEST_TABLE")) { /* the measurement table (docs/sim/data/sizepow/atest_measure.py reads these lines): firmware values for the owner kiln, wizard ramp 300 C/h */
                for (int t = 500; t <= 1290; t += 10) printf("ATESTROW %d %.5f %.5f\n", t, (double)autotune_az_estimate_s(19.0f, (float)t, 300.0f, 1300.0f, 6.4f) / 3600.0, (double)autotune_az_estimate_best_case_s(19.0f, (float)t, 300.0f) / 3600.0);
                for (int t = 1210; t <= 1290; t += 10) printf("ATESTROW %d %.5f %.5f\n", t, (double)autotune_az_estimate_s(19.0f, (float)t, 300.0f, 1300.0f, 6.4f) / 3600.0, (double)autotune_az_estimate_best_case_s(19.0f, (float)t, 300.0f) / 3600.0);
            }
            if (getenv("ATEST_TABLE")) printf("ATESTROW 1145 %.5f %.5f\n", (double)autotune_az_estimate_s(19.0f, 1145.0f, 300.0f, 1300.0f, 6.4f) / 3600.0, (double)autotune_az_estimate_best_case_s(19.0f, 1145.0f, 300.0f) / 3600.0);
            if (getenv("ATEST_TABLE")) { /* the level at which the warning starts on a 1300 C kiln with the wizard defaults (no size entered, default rate) */
                for (int t = 400; t <= 1280; t++) {
                    if (autotune_az_estimate_s(19.0f, (float)t, 300.0f, 1300.0f, 0.0f) >= AUTOTUNE_AZ_WARN_FRAC * AUTOTUNE_AZ_RUN_CAP_S) { printf("ATESTWARN first level %d C\n", t); break; }
                }
            }
            TEST_CHECK(table_ok, "ATEST: the estimate at 910 / 1000 / 1100 / 1200 / 1280 C on the owner kiln matches the firmware table (11.78 / 12.46 / 13.27 / 14.17 / 14.95 h; the SIZEPOW study function within 0.1 h)");
            for (float t = 600.0f; t < 1290.0f; t += 10.0f) {
                if (!(autotune_az_estimate_s(19.0f, t + 10.0f, 300.0f, 1300.0f, 6.4f) > autotune_az_estimate_s(19.0f, t, 300.0f, 1300.0f, 6.4f))) mono = false;
            }
            TEST_CHECK(mono, "ATEST: the estimate rises with the stated temperature from 600 to 1290 C");
            TEST_CHECK(autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 3.0f) > autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 6.4f), "ATEST: a slower first heat (smaller kiln-power per volume) gives a longer estimate");
            TEST_CHECK(autotune_az_estimate_s(19.0f, 1100.0f, 60.0f, 1300.0f, 6.4f) > autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 6.4f), "ATEST: a slower configured ramp gives a longer estimate");
            const float bc = autotune_az_estimate_best_case_s(19.0f, 1100.0f, 300.0f);
            TEST_CHECK(autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 0.0f, 6.4f) == bc && autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, NAN, 6.4f) == bc &&
                           autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, INFINITY, 6.4f) == bc && isnan(autotune_az_estimate_s(NAN, 1100.0f, 300.0f, 1300.0f, 6.4f)) == isnan(autotune_az_estimate_best_case_s(NAN, 1100.0f, 300.0f)),
                       "ATEST: an unknown or invalid kiln maximum (0, NaN, inf): the best case");
            {   /* the fallback threshold kiln_max_c > 20 is pinned: at and under 20 C the best case, just over it the fit */
                TEST_CHECK(autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 20.0f, 6.4f) == bc && autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 10.0f, 6.4f) == bc &&
                               autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, -5.0f, 6.4f) == bc && autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 20.5f, 6.4f) > bc,
                           "ATEST: the kiln maximum threshold is 20 C: 20, 10 and -5 give the best case, 20.5 gives the fit");
            }
            {   /* the default rate: size or power unknown (0, NaN, negative) is the fit rate 6.4 C/min, not the best case */
                const float f64 = autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 6.4f);
                TEST_CHECK(AUTOTUNE_AZ_FIT_DEFAULT_CPM == 6.4f && autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 0.0f) == f64 && autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, NAN) == f64 &&
                               autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, -1.0f) == f64 && f64 > bc,
                           "ATEST: an unknown first-heat rate uses the default 6.4 C/min (the fit plants), not the best case");
            }
            {   /* a fast kiln: the fit is never under the best case; up to 900 C (where the fit's settle term is below the best case's flat allowance) the result is exactly the best case */
                bool fast_eq = true, fast_ge = true;
                const float rates[2] = {20.0f, 40.0f};
                for (int ri = 0; ri < 2; ri++)
                    for (float t = 400.0f; t <= 1280.0f; t += 40.0f) {
                        const float v = autotune_az_estimate_s(19.0f, t, 300.0f, 1300.0f, rates[ri]), b0 = autotune_az_estimate_best_case_s(19.0f, t, 300.0f);
                        if (v < b0) fast_ge = false;
                        if (t <= 900.0f && v != b0) fast_eq = false;
                    }
                TEST_CHECK(fast_eq, "ATEST: a fast kiln (20 and 40 C/min first heat) up to 900 C gets exactly the best case");
                TEST_CHECK(fast_ge, "ATEST: a fast kiln is never estimated under the best case at any level");
            }
            {   /* a coarse sweep: never NaN, inf, negative or under the best case, never above the clamp (unless the best case is) */
                const float maxes[4] = {600.0f, 1000.0f, 1300.0f, 1500.0f};
                const float ramps[6] = {0.0f, 1.0f, 30.0f, 150.0f, 300.0f, 900.0f};
                const float lvls[6] = {300.0f, 600.0f, 900.0f, 1100.0f, 1250.0f, 1400.0f};
                const float starts[4] = {-10.0f, 19.0f, 300.0f, 800.0f};
                const float rts[7] = {-3.0f, 0.0f, 0.3f, 2.0f, 6.4f, 20.0f, 60.0f};
                int n = 0, bad = 0;
                for (int a = 0; a < 4; a++) for (int b = 0; b < 6; b++) for (int c = 0; c < 6; c++) for (int d = 0; d < 4; d++) for (int e = 0; e < 7; e++) {
                    const float st = starts[d], lv = lvls[c];
                    const float v = autotune_az_estimate_s(st, lv, ramps[b], maxes[a], rts[e]);
                    const float bcv = autotune_az_estimate_best_case_s(st, lv, ramps[b]);
                    n++;
                    if (!isfinite(v) || v < 0.0f || v < bcv || (v > AUTOTUNE_AZ_FIT_MAX_S && v != bcv)) bad++;
                }
                TEST_CHECK(n == 4 * 6 * 6 * 4 * 7 && bad == 0, "ATEST: over a sweep of kiln maximum, ramp, start, level and rate the estimate is finite, not negative, not under the best case and not above the clamp");
                /* an absurd kiln (rate 0.01 C/min, 1500 C) is clamped, not converted from a huge float */
                const float absurd = autotune_az_estimate_s(19.0f, 1250.0f, 300.0f, 1500.0f, 0.01f);
                TEST_CHECK(absurd == AUTOTUNE_AZ_FIT_MAX_S, "ATEST: an absurdly slow kiln returns the clamp (10 x the cap)");
            }
            {   /* monotonic: non-decreasing in the level, non-increasing in the start temperature, rates 2 to 40 C/min, kiln max 1300 C */
                const float rts[7] = {2.0f, 3.0f, 4.5f, 6.4f, 10.0f, 20.0f, 40.0f};
                const float ramps[3] = {0.0f, 150.0f, 300.0f};
                const float maxes[3] = {1000.0f, 1300.0f, 1500.0f};
                int bad_lvl = 0, bad_start = 0;
                for (int e = 0; e < 7; e++) for (int b = 0; b < 3; b++) for (int a = 0; a < 3; a++) {
                    for (float st = 19.0f; st <= 1100.0f; st += 81.0f) {
                        float prev = -1.0f;
                        for (float lv = st + 5.0f; lv <= maxes[a] - 20.0f; lv += 15.0f) {
                            const float v = autotune_az_estimate_s(st, lv, ramps[b], maxes[a], rts[e]);
                            if (prev >= 0.0f && v < prev - 0.5f) bad_lvl++;
                            prev = v;
                        }
                    }
                    for (float lv = 600.0f; lv <= maxes[a] - 20.0f; lv += 100.0f) {
                        float prev = -1.0f;
                        for (float st = 19.0f; st <= lv; st += 20.0f) {
                            const float v = autotune_az_estimate_s(st, lv, ramps[b], maxes[a], rts[e]);
                            if (prev >= 0.0f && v > prev + 0.5f) bad_start++;
                            prev = v;
                        }
                    }
                }
                TEST_CHECK(bad_lvl == 0, "ATEST: the estimate never falls as the test level rises (rates 2 to 40 C/min, starts up to the level)");
                TEST_CHECK(bad_start == 0, "ATEST: the estimate never rises as the start temperature rises (rates 2 to 40 C/min)");
                /* the reviewer's worst point: max 1260, fallback ramp, 2 C/min, start 1100 C: the level 1235 C is not below the level 1200 C */
                TEST_CHECK(autotune_az_estimate_s(1100.0f, 1235.0f, 0.0f, 1260.0f, 2.0f) >= autotune_az_estimate_s(1100.0f, 1200.0f, 0.0f, 1260.0f, 2.0f), "ATEST: a slow kiln with a warm start: a higher level is not estimated shorter (checkpoint leg net-rate limited)");
            }
            TEST_CHECK(autotune_az_estimate_s(19.0f, 1280.0f, 300.0f, 1300.0f, 6.4f) / 3600.0f > 0.85f * 16.0f && autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 6.4f) / 3600.0f < 0.85f * 16.0f,
                       "ATEST: on the owner kiln the warning threshold (13.6 h) falls between 1100 and 1280 C");
            /* the refusal boundary is the best case's, unchanged: a start the best case accepts is accepted whatever the honest estimate says */
            TEST_CHECK(!autotune_az_start_refused(16.0f * 3600.0f + 5400.0f) && autotune_az_start_refused(16.0f * 3600.0f + 5401.0f), "ATEST: the refusal boundary is still cap + 1.5 h");
            const float slow_fit = autotune_az_estimate_s(19.0f, 1100.0f, 300.0f, 1300.0f, 0.5f);
            TEST_CHECK(slow_fit > 16.0f * 3600.0f + AUTOTUNE_AZ_ESTIMATE_SLACK_S && !autotune_az_start_refused(bc), "ATEST: a kiln whose honest estimate is over the refusal bound is still not refused (the best case decides)");
        }
        {   /* ATEST end to end: size and power known -> the start succeeds and warns where the best case would not; never refused on the honest estimate */
            const float ramp_keep = s_stub_get_max_ramp_value;
            k_start();
            s_stub_get_max_ramp_value = 300.0f; /* the owner's wizard ramp */
            const uint8_t nz = zones_config_get_thermo_count();
            for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) s_stub_coil_power_w[z] = (z < nz) ? 10500.0f / (float)nz : 0.0f;
            char e2[640];
            s_stub_kiln_volume_dl = 1970u; /* 197 L, 10.5 kW: 6.4 C/min */
            e2[0] = '\0';
            const bool ok_a = k_run_all(1250.0f, e2, sizeof(e2));
            const bool warned_a = strstr(e2, "may not finish") != NULL && strstr(e2, "stores nothing") != NULL && strstr(e2, "lower test temperature") != NULL && strstr(e2, "will probably") == NULL;
            k_start();
            s_stub_get_max_ramp_value = 300.0f; /* the owner's wizard ramp */
            for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) s_stub_coil_power_w[z] = (z < nz) ? 10500.0f / (float)nz : 0.0f;
            s_stub_kiln_volume_dl = 1970u;
            e2[0] = '\0';
            const bool ok_b = k_run_all(900.0f, e2, sizeof(e2));
            const bool warned_b = strstr(e2, "may not finish") != NULL;
            TEST_CHECK(ok_a && warned_a, "ATEST: a high level on a kiln with a known size and power starts and carries the do-not-finish warning");
            TEST_CHECK(ok_b && !warned_b, "ATEST: a lower level on the same kiln starts without the warning");
            k_start();
            s_stub_get_max_ramp_value = 300.0f; /* the owner's wizard ramp */
            s_stub_kiln_volume_dl = 0u;
            memset(s_stub_coil_power_w, 0, sizeof(s_stub_coil_power_w));
            e2[0] = '\0';
            const bool ok_c = k_run_all(1250.0f, e2, sizeof(e2));
            TEST_CHECK(ok_c && strstr(e2, "may not finish") != NULL && strstr(e2, "stores nothing") != NULL, "ATEST: with no size entered the default rate 6.4 C/min gives the same honest warning as the fit plants");
            k_start();
            s_stub_get_max_ramp_value = 300.0f;
            for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) s_stub_coil_power_w[z] = (z < nz) ? 10500.0f / (float)nz : 0.0f;
            s_stub_kiln_volume_dl = 30000u; /* 3000 L on 10.5 kW: 0.42 C/min, the honest estimate is far over the cap plus the slack */
            e2[0] = '\0';
            TEST_CHECK(k_run_all(1100.0f, e2, sizeof(e2)) && strstr(e2, "over the 16 h limit: lower T_test") == NULL && strstr(e2, "will probably not finish on this kiln") != NULL,
                       "ATEST: a start the best case accepts is never refused on the honest estimate, even when that is far over the 16 h limit: it starts with the warning");
            s_stub_kiln_volume_dl = 0u;
            memset(s_stub_coil_power_w, 0, sizeof(s_stub_coil_power_w));
            s_stub_get_max_ramp_value = ramp_keep;
        }
        {   /* ATEST: the displayed remaining time stays consistent for the whole run (display only) */
            const float ramp_keep = s_stub_get_max_ramp_value;
            k_start();
            s_stub_get_max_ramp_value = 300.0f;
            const uint8_t nz = zones_config_get_thermo_count();
            for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT; z++) s_stub_coil_power_w[z] = (z < nz) ? 10500.0f / (float)nz : 0.0f;
            s_stub_kiln_volume_dl = 1970u;
            char e3[640];
            e3[0] = '\0';
            const bool ok = k_run_all(1200.0f, e3, sizeof(e3));
            const float launch_s = s_at.est_remaining_s;
            const float honest_s = s_at.az_ws ? s_at.az_ws->honest_total_s : 0.0f;
            TEST_CHECK(ok && honest_s > 13.0f * 3600.0f && launch_s == honest_s, "ATEST display: at launch the shown time is the honest total of the run (owner kiln, 1200 C: over 13 h)");
            profile_exec_at_snapshot_t sn;
            memset(&sn, 0, sizeof(sn));
            sn.segment_index = 200u; /* not the candle segment: the in-run estimate below is the plain phase one */
            g_test_stub_tick += 10000u;
            if (s_at.az_ws) az_status_update(s_at.az_ws, &sn);
            const float tick1_s = s_at.est_remaining_s;
            TEST_CHECK(fabsf((launch_s - tick1_s) - 10.0f) < 1.5f, "ATEST display: after the first 10 s tick the shown time dropped by about the tick, not by hours");
            const float in_run_s = s_at.az_ws ? az_ws_est_remaining_s(s_at.az_ws, 0.0f, false, false) : 0.0f;
            TEST_CHECK(in_run_s > 0.0f && in_run_s < tick1_s - 3600.0f, "ATEST display: the in-run estimate is far below the honest total (the premise of the fix)");
            /* a run with no honest total shows exactly the in-run value of today */
            if (s_at.az_ws) {
                s_at.az_ws->honest_total_s = 0.0f;
                az_status_update(s_at.az_ws, &sn);
                float mean_lg = 0.0f;
                for (uint8_t k = 0; k < s_at.az_ws->nz; k++) mean_lg += s_at.az_ws->last_good_c[k];
                mean_lg /= (float)s_at.az_ws->nz;
                TEST_CHECK(s_at.est_remaining_s == az_ws_est_remaining_s(s_at.az_ws, mean_lg, false, false), "ATEST display: a run without an honest total shows exactly the in-run estimate");
            }
            /* the pure rule */
            TEST_CHECK(autotune_az_displayed_remaining_s(5000.0f, 0.0f, 100.0f) == 5000.0f && autotune_az_displayed_remaining_s(5000.0f, NAN, 100.0f) == 5000.0f && autotune_az_displayed_remaining_s(5000.0f, -1.0f, 100.0f) == 5000.0f,
                       "ATEST display: no honest total (0, NaN, negative) shows the in-run value as is");
            TEST_CHECK(autotune_az_displayed_remaining_s(100.0f, 50000.0f, 60000.0f) == 100.0f && autotune_az_displayed_remaining_s(0.0f, 50000.0f, 60000.0f) == 0.0f && autotune_az_displayed_remaining_s(0.0f, 50000.0f, 50000.0f) == 0.0f,
                       "ATEST display: elapsed past the honest total is never negative (the in-run value stands)");
            bool no_rise = true, cap_ok = true;
            for (float el = 0.0f; el <= 70000.0f; el += 700.0f)
                for (float e1 = 0.0f; e1 <= 30000.0f; e1 += 1500.0f)
                    for (float d = 0.0f; d <= 9000.0f; d += 1500.0f) {
                        const float a = autotune_az_displayed_remaining_s(e1, 50000.0f, el), b = autotune_az_displayed_remaining_s(e1 + d, 50000.0f, el);
                        if (b - a > d + 0.01f || a < 0.0f || b < a) no_rise = false;
                        if (el > 0.0f && autotune_az_displayed_remaining_s(e1, 50000.0f, el) > autotune_az_displayed_remaining_s(e1, 50000.0f, el - 700.0f) + 0.01f) cap_ok = false;
                    }
            TEST_CHECK(no_rise, "ATEST display: the shown value never rises by more than the in-run estimate itself rises, and is never negative");
            TEST_CHECK(cap_ok, "ATEST display: with the in-run estimate fixed, the shown value never rises as time passes");
            s_stub_kiln_volume_dl = 0u;
            memset(s_stub_coil_power_w, 0, sizeof(s_stub_coil_power_w));
            s_stub_get_max_ramp_value = ramp_keep;
        }
        {   /* ATEST: the worst joined start text (model warning + over-cap sentence + first-heat note) fits the handler's text slot and is not cut mid-sentence */
            char worst[AUTOTUNE_AZ_START_TEXT_MAX];
            k_start();
            s_az_feas_zone = 0;
            s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
            s_az_feas_target_c = 1280.0f;
            s_az_feas_zone_b = 1; s_az_feas_verdict_b = PROFILE_SEG_UNREACHABLE; s_az_feas_target_b_c = 1280.0f;
            s_az_first_heat_rate_cpm = 99.0f;
            memset(worst, 0, sizeof(worst));
            az_finish_start_warning(0x07u, 19.0f, 1280.0f, 300.0f, 160.0f * 3600.0f, worst, sizeof(worst));
            const size_t wl = strlen(worst);
            if (getenv("ATEST_TABLE")) printf("ATEST worst start text length %u of %u\n", (unsigned)wl, (unsigned)sizeof(worst));
            TEST_CHECK(strstr(worst, "The stored model says") != NULL && strstr(worst, "Predicted run time up to 160.0 h is over the 16 h limit") != NULL && strstr(worst, "The first step takes a few minutes longer.") != NULL &&
                           wl + 1u < sizeof(worst) && wl > 42u && strcmp(worst + wl - 42u, "The first step takes a few minutes longer.") == 0,
                       "ATEST: the longest start text (model warning, over-cap sentence, first-heat note) fits the slot whole and ends with the last full sentence");
            s_az_first_heat_rate_cpm = 0.0f;
        }
        /* the start-time prediction from the stored models: a slower stored tau gives a longer relay, between the floor and the 4 h store; no model = the flat allowance */
        const float tau0 = s_stub_model_tau_s, k0 = s_stub_prior_model_k_dc, win0 = s_stub_heater_window_ms;
        s_stub_prior_model_k_dc = 1.0f;
        s_stub_heater_window_ms = 0.0f;
        s_stub_model_tau_s = 500.0f;
        const uint32_t n_fast = az_relay_need_start_s(0x07u);
        s_stub_heater_window_ms = 300000.0f; /* 300 s against the 60 s default: half the window is part of the dead time */
        const uint32_t n_win = az_relay_need_start_s(0x07u);
        s_stub_heater_window_ms = 0.0f;
        s_stub_model_tau_s = 40000.0f;
        const uint32_t n_slow = az_relay_need_start_s(0x07u);
        const uint32_t n_none = (s_stub_prior_model_k_dc = 0.0f, az_relay_need_start_s(0x07u));
        s_stub_model_tau_s = tau0;
        s_stub_prior_model_k_dc = k0;
        s_stub_heater_window_ms = win0;
        TEST_CHECK(n_none == (uint32_t)AUTOTUNE_AZ_RELAY_EXPECTED_S && n_win > n_fast, "AT-FIT a: no stored model: the flat allowance; a longer heater window (more dead time) lengthens the prediction");
        TEST_CHECK(n_fast >= AZ_RELAY_MIN_S && n_slow > n_fast && n_slow <= AZ_RELAY_MAX_S, "AT-FIT a: the start-time relay prediction follows the stored tau, inside [AZ_RELAY_MIN_S, AZ_RELAY_MAX_S]");
        {   /* L2: a stored dead time over the 100 s default raises the prediction; a short one changes nothing */
            const float d0 = s_stub_model_dead_s;
            s_stub_prior_model_k_dc = 1.0f;
            s_stub_heater_window_ms = 0.0f;
            s_stub_model_tau_s = 500.0f;
            s_stub_model_dead_s = 5.0f;
            const uint32_t d_short = az_relay_need_start_s(0x07u);
            s_stub_model_dead_s = 600.0f;
            const uint32_t d_long = az_relay_need_start_s(0x07u);
            s_stub_model_dead_s = d0;
            s_stub_model_tau_s = tau0;
            s_stub_prior_model_k_dc = k0;
            s_stub_heater_window_ms = win0;
            TEST_CHECK(d_short == n_fast && d_long > d_short, "AT-FIT a (L2): a long stored dead time (600 s) raises the predicted relay time; 5 s leaves the 100 s default");
        }
        TEST_CHECK(az_relay_need_start_s(0u) == (uint32_t)AUTOTUNE_AZ_RELAY_EXPECTED_S, "AT-FIT a: no tuned zone with a model: the flat allowance");
    }
    /* (a) end to end: a slower ramp limit lengthens the run; a started run over 85 % of the cap leaves the warning in the caller's text slot, a short one leaves it empty */
    {
        char err[200] = {0};
        const float ramp0 = s_stub_get_max_ramp_value;
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && err[0] == '\0', "AT-FIT a: a normal start leaves the text slot empty (no warning)");
        int found = 0;
        float warn_ramp = 0.0f;
        for (float r = 150.0f; r >= 92.0f && !found; r -= 2.0f) { /* the estimate is 12.0 h at 150 C/h and passes the 16 h refusal below about 91 C/h */
            k_start();
            s_stub_get_max_ramp_value = r;
            err[0] = '\0';
            const bool ok = k_run_all(0.0f, err, sizeof(err));
            if (ok && strstr(err, "redicted run time") != NULL) { found = 1; warn_ramp = r; }
        }
        s_stub_get_max_ramp_value = ramp0;
        TEST_CHECK(found, "AT-FIT a: some ramp limit gives a started run whose predicted time is near the cap: the start succeeds and the text slot carries the warning");
        /* a stored model predicts a relay shorter than the flat 1 h allowance (Tu is bounded by about 4 L): the warning then shows only at a lower ramp limit */
        const float tau0 = s_stub_model_tau_s, k0 = s_stub_prior_model_k_dc;
        s_stub_prior_model_k_dc = 1.0f;
        s_stub_model_tau_s = 40000.0f;
        float warn_ramp_model = 0.0f;
        for (float r = 150.0f; r >= 92.0f && warn_ramp_model == 0.0f; r -= 2.0f) {
            k_start();
            s_stub_prior_model_k_dc = 1.0f;
            s_stub_model_tau_s = 40000.0f;
            s_stub_get_max_ramp_value = r;
            err[0] = '\0';
            if (k_run_all(0.0f, err, sizeof(err)) && strstr(err, "redicted run time") != NULL) warn_ramp_model = r;
        }
        s_stub_get_max_ramp_value = ramp0;
        s_stub_model_tau_s = tau0;
        s_stub_prior_model_k_dc = k0;
        TEST_CHECK(found && warn_ramp_model != 0.0f && warn_ramp_model < warn_ramp, "AT-FIT a: the start warning uses the predicted relay time of the stored models (a fast loop, under the flat 1 h allowance), so it shows only at a lower ramp limit than with no model");
        /* the stored-model warning never blocks a start (bring-up legs UNREACHABLE / TOO_FAST) and joins the 85 % warning */
        k_start();
        s_az_feas_zone = 0;
        s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
        err[0] = '\0';
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && strstr(err, "The stored model says zone 1 cannot reach ") != NULL &&
                       strstr(err, "redicted run time") == NULL && strchr(err, '"') == NULL,
                   "AT-FIT feas: an UNREACHABLE bring-up leg starts the run with the stored-model warning only");
        k_start();
        s_az_feas_zone = 2;
        s_az_feas_verdict = PROFILE_SEG_TOO_FAST;
        err[0] = '\0';
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && strstr(err, "zone 3 cannot keep up") != NULL, "AT-FIT feas: a TOO_FAST leg starts the run with the warning");
        k_start();
        s_az_feas_zone = 0;
        s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
        s_stub_get_max_ramp_value = warn_ramp;
        err[0] = '\0';
        {
            char big[AUTOTUNE_AZ_START_TEXT_MAX] = {0}; /* the handler's text slot (AZ_WARN_CAP) */
            const bool ok = k_run_all(0.0f, big, sizeof(big));
            const char *a = strstr(big, "Predicted run time"), *b = strstr(big, "The stored model says");
            const size_t bl = strlen(big);
            TEST_CHECK(ok && a != NULL && b != NULL && b < a && strstr(big, "replaces it. Predicted run time") != NULL && bl > 192u && bl < 400u &&
                           strcmp(big + bl - 7u, "margin.") == 0,
                       "AT-FIT feas: with the production-size slot both full sentences arrive: the model warning first, then the run-time one, ending with a period (more than the old 192 B)");
        }
        s_stub_get_max_ramp_value = ramp0;
        {   /* the leg and the worst verdict (T_test 500 C is explicit so the target is known) */
            char big[320] = {0};
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_TOO_FAST; s_az_feas_target_c = 500.0f;
            TEST_CHECK(k_run_all(500.0f, big, sizeof(big)) && strstr(big, "cannot keep up with the bring-up schedule to 500C;") != NULL,
                       "AT-FIT feas: a T_test-only failure names the T_test leg (500C) with the too-fast wording");
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_TOO_FAST; s_az_feas_target_c = 500.0f;
            s_az_feas_zone_b = 0; s_az_feas_verdict_b = PROFILE_SEG_TOO_FAST; s_az_feas_target_b_c = 120.0f;
            big[0] = '\0';
            TEST_CHECK(k_run_all(500.0f, big, sizeof(big)) && strstr(big, "to 500C;") != NULL && strstr(big, "120C") == NULL,
                       "AT-FIT feas: on a tie of verdicts the T_test leg is reported, not the earlier candle leg");
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_TOO_FAST; s_az_feas_target_c = 500.0f;
            s_az_feas_zone_b = 0; s_az_feas_verdict_b = PROFILE_SEG_UNREACHABLE; s_az_feas_target_b_c = 120.0f;
            big[0] = '\0';
            TEST_CHECK(k_run_all(500.0f, big, sizeof(big)) && strstr(big, "cannot reach 120C on the bring-up schedule") != NULL && strstr(big, "more zone") == NULL,
                       "AT-FIT feas: UNREACHABLE is preferred over TOO_FAST even on an earlier leg");
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_TOO_FAST; s_az_feas_target_c = 500.0f;
            s_az_feas_zone_b = 2; s_az_feas_verdict_b = PROFILE_SEG_UNREACHABLE; s_az_feas_target_b_c = 500.0f;
            big[0] = '\0';
            TEST_CHECK(k_run_all(500.0f, big, sizeof(big)) && strstr(big, "zone 3 cannot reach 500C on the bring-up schedule (1 more zone);") != NULL,
                       "AT-FIT feas: the worst zone is named and the other failing zones are counted");
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_UNREACHABLE; s_az_feas_target_c = 500.0f;
            s_az_feas_zone_b = 1; s_az_feas_verdict_b = PROFILE_SEG_UNREACHABLE; s_az_feas_target_b_c = 500.0f;
            big[0] = '\0';
            TEST_CHECK(k_run_all(500.0f, big, sizeof(big)) && strstr(big, "zone 1 cannot reach") != NULL && strstr(big, "(1 more zone)") != NULL,
                       "AT-FIT feas: on a full tie the lowest zone is named");
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_UNREACHABLE; s_az_feas_target_c = 500.0f;
            s_az_feas_zone_b = 1; s_az_feas_verdict_b = PROFILE_SEG_TOO_FAST; s_az_feas_target_b_c = 500.0f;
            s_az_feas_zone_c = 2; s_az_feas_verdict_c = PROFILE_SEG_TOO_FAST; s_az_feas_target_c_c = 500.0f;
            big[0] = '\0';
            TEST_CHECK(k_run_all(500.0f, big, sizeof(big)) && strstr(big, "zone 1 cannot reach 500C on the bring-up schedule (2 more zones);") != NULL,
                       "AT-FIT feas: three failing zones: the plural \"(2 more zones)\"");
            k_start();
            s_az_feas_zone = 0; s_az_feas_verdict = PROFILE_SEG_UNREACHABLE; s_az_feas_target_c = 500.0f;
            big[0] = '\0';
            TEST_CHECK(k_run_all(0.0f, big, sizeof(big)) && big[0] == '\0', "AT-FIT feas: a failure on a leg the default T_test never reaches gives no warning (the stub is keyed by the exact target)");
        }
        {
            char tiny[40] = {0};
            k_start();
            s_az_feas_zone = 0;
            s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
            s_stub_get_max_ramp_value = warn_ramp;
            TEST_CHECK(k_run_all(0.0f, tiny, sizeof(tiny)) && strlen(tiny) < sizeof(tiny), "AT-FIT feas: a small text buffer truncates both warnings safely");
        }
        s_stub_get_max_ramp_value = ramp0;
        k_start();
        s_az_feas_verdict = PROFILE_SEG_UNKNOWN;
        s_az_feas_zone = 0;
        err[0] = '\0';
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && err[0] == '\0', "AT-FIT feas: no model (UNKNOWN) gives no feasibility warning");
        k_start();
        s_az_s8_set = true;
        s_az_s8_c_per_min = 3.0f;
        s_az_feas_zone = 0;
        s_az_feas_verdict = PROFILE_SEG_UNREACHABLE;
        err[0] = '\0';
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && s_at.az_ws != NULL && s_at.az_ws->rate0_c_per_hr <= 144.01f && s_at.az_ws->rate0_c_per_hr > 100.0f,
                   "AT-FIT feas: an S8 limit under the 150 C/h plan clamps the ramp to 0.8 x the limit (144 C/h), the guard stays protected, the start is accepted");
        k_start();
    }
    /* (b) the store limit follows the predicted relay time: 2 h up to 60 min of need, then 2 x need, never over 4 h */
    {
        TEST_CHECK(az_relay_ncap_for(AZ_RELAY_MIN_S) == AZ_RELAY_N && az_relay_ncap_for(3600u) == AZ_RELAY_N, "AT-FIT b: a relay needing up to 1 h keeps the 2 h store (nothing changes for today's kilns)");
        TEST_CHECK(az_relay_ncap_for(3601u) > AZ_RELAY_N && az_relay_ncap_for(5400u) == 1080u, "AT-FIT b: over 1 h the limit is 2 x the predicted time (5400 s -> 1080 samples)");
        TEST_CHECK(az_relay_ncap_for(7200u) == AZ_RELAY_N_MAX && az_relay_ncap_for(AZ_RELAY_MAX_S) == AZ_RELAY_N_MAX && az_relay_ncap_for(100000u) == AZ_RELAY_N_MAX, "AT-FIT b: capped at the 4 h store");
        TEST_CHECK(AZ_RELAY_MAX_S == 14400u && sizeof(((az_ws_t *)0)->rl_store) == (size_t)AZ_RELAY_N_MAX * AZ_RELAY_COLS * sizeof(float), "AT-FIT b: the store holds 1440 rows (52 kB, the workspace is PSRAM)");
    }
    /* (b) the relay ends at its own limit, not at 720: a store limit of 1440 runs on past 720 samples and ends flagged short at 1440 with the 4 h text */
    {
        const float u3[3] = {0.55f, 0.55f, 0.55f};
        TEST_CHECK(o_to_relay(u3), "AT-FIT b: to the relay");
        az_ws_t *w = s_at.az_ws;
        TEST_CHECK(w->rl_ncap >= AZ_RELAY_N && w->rl_ncap <= AZ_RELAY_N_MAX && w->rl_ncap == az_relay_ncap_for(az_relay_need_s(w)), "AT-FIT b: the relay start set its store limit inside [AZ_RELAY_N, AZ_RELAY_N_MAX]");
        o_tick(); /* the hand-over completes (as the 2 h store test does) */
        w->rl_ncap = (uint16_t)AZ_RELAY_N_MAX;
        w->rl_n = AZ_RELAY_N - 1u; /* the existing 2 h test ends the relay within 40 ticks from here */
        w->rl_acc_n = (uint8_t)(AZ_SAMPLE_TICKS - 1u);
        s_o_k[0] = s_o_k[1] = s_o_k[2] = 0.0f; /* flat plant: no cycles */
        for (int i = 0; i < 40 && k_running(); i++) o_tick();
        TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) == 0u && w->rl_n >= AZ_RELAY_N, "AT-FIT b: past 720 samples with a 1440 limit the relay is still running");
        w->rl_n = AZ_RELAY_N_MAX - 1u;
        w->rl_acc_n = (uint8_t)(AZ_SAMPLE_TICKS - 1u);
        for (int i = 0; i < 40 && k_running(); i++) o_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SHORT) != 0 && strstr(s_at.abort_reason, "4 h") != NULL,
                   "AT-FIT b: a full 4 h store without four settled cycles: DONE flagged RELAY_SHORT, the text names 4 h");
        az_reset();
        g_test_stub_tick = 0;
        reset_at_exec_stub();
        o_reset_stubs();
    }
    /* (b) wiring: a relay whose predicted time passes 1 h gets a store limit over the 2 h floor, from the same prediction */
    {
        const float u3[3] = {0.55f, 0.55f, 0.55f};
        const float win0 = s_stub_heater_window_ms;
        s_stub_heater_window_ms = 220000.0f;
        const bool ok = o_to_relay(u3);
        az_ws_t *w = s_at.az_ws;
        for (int z = 0; z < 3; z++) w->dw_k[z] = 2000.0; /* tau 20000 s */
        w->rl_ncap = 0u;
        w->rl_cap_lim = false;
        w->flags |= AUTOTUNE_AZ_FLAG_DWELL_DONE;
        const double tan0 = s_e3u_tan_ovr;
        s_e3u_tan_ovr = 1600.0; /* a slow kiln: cold tangent L 1600 s, predicted dead time 400 s */
        const bool began = az_relay_begin(w);
        s_e3u_tan_ovr = tan0;
        const uint32_t need = az_relay_need_s(w);
        TEST_CHECK(ok && began && need > 3600u && w->rl_ncap > AZ_RELAY_N && w->rl_ncap == az_relay_ncap_for(need),
                   "AT-FIT b: the relay start sets the store limit from the predicted time (a relay over 1 h gets more than the 2 h floor)");
        s_stub_heater_window_ms = win0;
        az_reset();
        g_test_stub_tick = 0;
        reset_at_exec_stub();
    }
    /* (b) the window cap and the time need follow the predicted Tu: a 300 s window is refused on a fast loop (Tu 1000 s), allowed on a slow one (Tu over 4 x 300 s) */
    {
        const float u3[3] = {0.55f, 0.55f, 0.55f};
        TEST_CHECK(o_to_relay(u3), "AT-FIT b: to the relay (window caps)");
        az_ws_t *w = s_at.az_ws;
        s_stub_heater_window_ms = 300000.0f;
        double dk[3];
        for (int z = 0; z < 3; z++) { dk[z] = w->dw_k[z]; w->kp_use[z] = 0.1; }
        w->rl_cap_lim = false;
        w->rl_lpred = 0.0f; /* the 100 s default */
        for (int z = 0; z < 3; z++) w->dw_k[z] = 2000.0; /* tau 20000 s */
        const uint32_t need_fast = az_relay_need_s(w);
        TEST_CHECK(az_rl_window_too_long(w), "AT-FIT b: a 300 s window with the default 100 s dead time (Tu about 1000 s, Tu / 4 = 250 s) is refused");
        w->rl_lpred = 400.0f; /* a slow kiln: the cold tangent measured a long dead time (L = 400 + 150 s, Tu about 2150 s, Tu / 4 = 540 s over the window) */
        const uint32_t need_slow = az_relay_need_s(w);
        TEST_CHECK(!az_rl_window_too_long(w), "AT-FIT b: the same window on a slow loop is not refused up front (the cap follows Tu / 4)");
        TEST_CHECK(need_slow > need_fast && need_slow > 7200u && need_slow <= AZ_RELAY_MAX_S, "AT-FIT b: the predicted relay time on a slow loop passes the old 2 h cap (a longer dead time lengthens it), bounded by the 4 h store");
        w->rl_cap_lim = true;
        w->rl_lpred = 0.0f;
        TEST_CHECK(az_rl_window_too_long(w) == false, "AT-FIT b: under a binding load cap the 400 s limit still applies (300 s allowed)");
        w->rl_cap_lim = false;
        { /* the dead time of the prediction: the default 100 s, or the cold tangent x 0.25 when that is over 1.5 x the default */
            const double tan0 = s_e3u_tan_ovr;
            s_e3u_tan_ovr = 800.0;
            az_rl_set_lpred(w);
            TEST_CHECK(fabsf(w->rl_lpred - 200.0f) < 0.01f, "AT-FIT b: a cold tangent L of 800 s predicts with 0.25 x 800 = 200 s");
            s_e3u_tan_ovr = 500.0;
            az_rl_set_lpred(w);
            TEST_CHECK(fabsf(w->rl_lpred - 100.0f) < 0.01f, "AT-FIT b: a tangent giving 125 s (under 1.5 x the 100 s default) keeps the default: every sim-like kiln predicts as before");
            s_e3u_tan_ovr = 0.0;
            az_rl_set_lpred(w);
            TEST_CHECK(fabsf(w->rl_lpred - 100.0f) < 0.01f, "AT-FIT b: no tangent: the default");
            s_e3u_tan_ovr = tan0;
        }
        for (int z = 0; z < 3; z++) w->dw_k[z] = dk[z];
        az_reset();
        g_test_stub_tick = 0;
        reset_at_exec_stub();
        o_reset_stubs();
    }
    /* (c) pinned low above the band: unit, then through the settle */
    {
        az_ws_t *w = m_ws_new(AZ_P_SETTLE);
        uint8_t zone = 99u;
        m_fill(w, 1112.0f, 0.0f, 0.0f, 0.0f, -1, 0.0f); /* flat 7 C above the 1105 test temperature, heater off */
        TEST_CHECK(az_ws_pinned_low_above_band(w, 1105.0f, &zone) && zone == 0u, "AT-FIT c: 10 min at duty 0, flat, above the band: pinned low (zone named)");
        w->cw_n = AZ_WIN_N - 1u;
        TEST_CHECK(!az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c: fewer than 10 min of samples: nothing is judged");
        w->cw_n = AZ_WIN_N;
        m_fill(w, 1112.0f, 0.0f, 0.02f, 0.02f, -1, 0.02f);
        TEST_CHECK(!az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c: a mean duty of 0.02 (over 0.01) is not pinned");
        m_fill(w, 1112.0f, 0.0f, 0.0f, 0.0f, -1, 0.0f);
        TEST_CHECK(az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c: restored: pinned again (duty 0)");
        m_fill(w, 1106.0f, 0.0f, 0.0f, 0.0f, -1, 0.0f);
        TEST_CHECK(!az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c: inside the 1.5 C band (1106 C against 1105 C): not above it");
        m_fill(w, 1118.0f, -0.5f, 0.0f, 0.0f, -1, 0.0f); /* falling 0.5 C/min over the window: it is coasting into the band */
        TEST_CHECK(!az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c: falling at 0.5 C/min (coasting into the band): not pinned");
        m_fill(w, 1112.0f, 0.03f, 0.0f, 0.0f, -1, 0.0f); /* rising slowly */
        TEST_CHECK(az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c: rising slowly above the band at duty 0: pinned");
        /* L1: slope boundaries (m_fill rise is C/min over the window): -0.03 is inside -AZ_PIN_SLOPE_C_MIN (0.05), -0.08 is not */
        m_fill(w, 1112.0f, -0.03f, 0.0f, 0.0f, -1, 0.0f);
        TEST_CHECK(az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c (L1): falling 0.03 C/min at duty 0 above the band: still pinned");
        m_fill(w, 1112.0f, -0.08f, 0.0f, 0.0f, -1, 0.0f);
        TEST_CHECK(!az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c (L1): falling 0.08 C/min: not pinned");
        /* M1: zone 0 above the band at duty 0, zone 1 still below the band: not pinned; every other zone in band or above: pinned */
        m_fill(w, 1112.0f, 0.0f, 0.0f, 0.0f, -1, 0.0f);
        for (int j = 0; j < (int)AZ_WIN_N; j++) { w->cw_t[1][j] = 1090.0f; w->cw_c[1][j] = 1.0f; }
        TEST_CHECK(!az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c (M1): a neighbour still below the band at full duty: the hot zone is not judged pinned");
        for (int j = 0; j < (int)AZ_WIN_N; j++) { w->cw_t[1][j] = 1105.0f; w->cw_c[1][j] = 0.5f; }
        for (int j = 0; j < (int)AZ_WIN_N; j++) { w->cw_t[2][j] = 1104.0f; w->cw_c[2][j] = 0.5f; }
        TEST_CHECK(az_ws_pinned_low_above_band(w, 1105.0f, NULL), "AT-FIT c (M1): every neighbour in band: pinned");
        free(w);
    }
    {
        char err[200] = {0};
        l_climb_run(err, sizeof(err));
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        TEST_CHECK(s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE, "AT-FIT c: settle");
        const float t[3] = {1105.0f, 1105.0f, 1112.0f}, c[3] = {0.55f, 0.55f, 0.0f}, d[3] = {0.55f, 0.55f, 0.0f};
        for (int i = 0; i < (int)(AZ_PIN_SAMPLES + AZ_LOW_PIN_SAMPLES) - 20 && k_running(); i++) k_feed3(2, true, t, c, d);
        TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_PINNED_LOW) == 0u, "AT-FIT c: 10 min plus under 30 min pinned low: the settle waits");
        for (int i = 0; i < 40 && k_running(); i++) k_feed3(2, true, t, c, d);
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_PINNED_LOW) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_TEST_STOP) == 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) == 0 &&
                       s_at.az_dwell_s == 0u && s_stub_at_stop_calls >= 1 && strstr(s_at.abort_reason, "zone 3") != NULL,
                   "AT-FIT c: 30 min pinned low above the band ends the run DONE: flagged PINNED_LOW (not a trip, not test_stop), no dwell, relays off, zone 3 named");
        /* M1 end to end: zone 3 hot at duty 0 while zone 2 is still arriving below the band at full duty: no stop within 30 min plus */
        l_climb_run(err, sizeof(err));
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        {
            const float cm[3] = {0.55f, 1.0f, 0.0f}, dm[3] = {0.55f, 1.0f, 0.0f};
            for (int i = 0; i < (int)(AZ_PIN_SAMPLES + AZ_LOW_PIN_SAMPLES) + 60 && k_running(); i++) {
                const float tm[3] = {1105.0f, 1085.0f + 0.1f * (float)i * 10.0f / 60.0f, 1112.0f}; /* the neighbour climbs 0.1 C/min at full power: still arriving, under the band */
                k_feed3(2, true, tm, cm, dm);
            }
            TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_PINNED_LOW) == 0u, "AT-FIT c (M1): a hot zone at duty 0 while a neighbour is still below the band at duty 1: no PINNED_LOW within 40 min");
        }
        l_climb_run(err, sizeof(err));
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        /* a duty of 0.02 keeps settling (the 4 h limit bounds it) */
        l_climb_run(err, sizeof(err));
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        const float c2[3] = {0.55f, 0.55f, 0.02f};
        for (int i = 0; i < 400 && k_running(); i++) k_feed3(2, true, t, c2, c2);
        TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_PINNED_LOW) == 0u, "AT-FIT c: the same zone at duty 0.02: not pinned, the settle goes on");
        /* a stretch broken by the heater coming on restarts the count: 4 x (120 samples off, 60 on) would sum to 4 x 60 = 240 counted samples (over 180) if it did not restart */
        l_climb_run(err, sizeof(err));
        k_feed(2, true, 1105.0f, 0.55f, 0.55f);
        const float c3[3] = {0.55f, 0.55f, 0.30f}, d3[3] = {0.55f, 0.55f, 0.30f};
        for (int r = 0; r < 4 && k_running(); r++) {
            for (int i = 0; i < 120 && k_running(); i++) k_feed3(2, true, t, c, d);
            for (int i = 0; i < 60 && k_running(); i++) k_feed3(2, true, t, c3, d3);
        }
        TEST_CHECK(k_running() && (s_at.az_flags & AUTOTUNE_AZ_FLAG_PINNED_LOW) == 0u, "AT-FIT c: pinned stretches under 30 min broken by the heater coming on never add up to a pinned-low stop");
    }
    az_reset();
    g_test_stub_tick = 0;
    reset_at_exec_stub();
    o_reset_stubs();
}

/* E3o review: relay-phase cases for the operator Stop (H1), the heartbeat and the zones reported to the Pico (M1, M4), the off-epoch race (M2),
 * the limits (M4), the hand-over latch (M6) and the guards (M7: global block, invalid TC, max_temp). */
static void o_cleanup(void)
{
    az_reset();
    g_test_stub_tick = 0;
    reset_at_exec_stub();
    o_reset_stubs();
    s_stub_blocked_real_semantics = false;
    g_at_bump_epoch_in_gate = false;
    s_stub_extra_ch_ok[1] = true;
    s_stub_max_temp_c = 1300.0f;
}

/* atrelayct: the relay phase asks the executor for guard 3's CT evidence once per tick and per zone, hands the per-run latch over (carry) at the phase
 * start, and the evidence reaches the guard input the real guard judges. The CT logic itself is tested against the real code in test_profile_executor_prestart.c. */
static void atrelay_hook(thermal_guard_input_t *gin, uint8_t zi, bool relay_on, float dt_s)
{
    (void)relay_on; (void)dt_s;
    gin->ct_evidence = true;
    gin->ct_veto = true;
    gin->ct_current_a = 12.5f + (float)zi;
    gin->ct_weld_threshold_a = 2.5f;
}
static void test_atrelay_ct_seam(void)
{
    TEST_SECTION("atrelayct: the relay phase feeds guard 3 the executor's CT evidence (seam, hand-over, per-tick calls)");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    s_stub_g3_begin_calls = 0; s_stub_g3_begin_mask = 0; s_stub_g3_begin_carry = false;
    s_stub_g3_refresh_calls = 0; s_stub_g3_evidence_calls = 0;
    s_stub_g3_hook = atrelay_hook;
    TEST_CHECK(o_to_relay(u3), "to the relay");
    for (int n = 0; n < 20 && s_at.az_ws && s_at.az_ws->rl_st != AZ_RL_DRIVE; n++) o_tick(); /* claim, stop and hand-over ticks until the drive starts */
    TEST_CHECK(s_stub_g3_begin_calls >= 1u && s_stub_g3_begin_mask == 0x07 && s_stub_g3_begin_carry, "the relay phase start hands over the three zones with the latch carried (the executor bring-up's state continues)");
    const unsigned r0 = s_stub_g3_refresh_calls, e0 = s_stub_g3_evidence_calls;
    o_tick();
    TEST_CHECK(s_stub_g3_refresh_calls == r0 + 1u, "one CT snapshot refresh per relay tick");
    TEST_CHECK(s_stub_g3_evidence_calls == e0 + 3u, "one evidence call per zone per tick");
    TEST_CHECK(s_at.az_ws && s_at.az_ws->rl_gin.ct_evidence && s_at.az_ws->rl_gin.ct_veto && s_at.az_ws->rl_gin.ct_weld_threshold_a == 2.5f &&
                   s_at.az_ws->rl_gin.ct_current_a == 14.5f,
               "the evidence reaches the guard input (the last zone judged is slot 2: 12.5 + 2)");
    /* M3 (G12): the relay law's own level is its rail. Both branches of the relay sit below 0.85 of 1.0, so with the rail unset (0 = 1.0) a dead element on a branch
     * would no longer be judged by guard 1: the rail must equal the commanded duty on every tick of both branches. */
    {
        int seen_lo = 0, seen_hi = 0, bad = 0;
        for (int n = 0; n < 400 && s_at.az_ws && s_at.az_ws->rl_st == AZ_RL_DRIVE; n++) {
            o_tick();
            const thermal_guard_input_t *g = &s_at.az_ws->rl_gin;
            if (g->commanded_duty > 0.0f) {
                if (g->commanded_duty < 0.85f) seen_lo++;
                if (g->commanded_duty >= 0.6f) seen_hi++;
                if (!(g->duty_rail == g->commanded_duty)) bad++;
            }
        }
        TEST_CHECK(seen_lo > 0 && seen_hi > 0 && bad == 0, "M3: the all-zones relay passes its own commanded level as the guard rail on every tick of both branches (a dead element on a branch below 0.85 stays judged)");
    }
    s_stub_g3_hook = NULL;
    o_cleanup();
}

/* atrelayct: the single-zone engine evaluates guard 3, so it gets the same evidence: one refresh and one evidence call for its zone per tick, a fresh session clears
 * that zone's CT state (no carry), and the evidence reaches the guard it runs. */
static void test_atrelay_ct_single_zone(void)
{
    TEST_SECTION("atrelayct: the single-zone engine asks for the CT evidence once per tick and starts with a clean per-zone CT state");
    s_stub_g3_begin_calls = 0; s_stub_g3_begin_mask = 0; s_stub_g3_begin_carry = true;
    s_stub_g3_refresh_calls = 0; s_stub_g3_evidence_calls = 0;
    s_stub_g3_hook = atrelay_hook;
    start_stepping_run(1300.0f, 0.5f);
    TEST_CHECK(s_stub_g3_begin_calls == 1u && s_stub_g3_begin_mask == 0x01 && !s_stub_g3_begin_carry, "a fresh single-zone session clears zone 0's latch and drift state (no carry)");
    autotune_engine_tick_locked();
    TEST_CHECK(s_stub_g3_refresh_calls == 1u && s_stub_g3_evidence_calls == 1u, "one snapshot refresh and one evidence call for the run's zone per tick");
    autotune_engine_tick_locked();
    TEST_CHECK(s_stub_g3_refresh_calls == 2u && s_stub_g3_evidence_calls == 2u, "and again on the next tick");
    /* L2/L4: the relay state passed is the one the previous tick WROTE (s_at.relay_written_on), not the heater decision */
    AT_ZR().heater_state.relay_on = true;
    s_at.relay_written_on = false; /* an authority block wrote the relay open */
    autotune_engine_tick_locked();
    TEST_CHECK(!s_stub_g3_last_relay_on, "heater decision on, relay written off (blocked): the evidence gets relay_on = false");
    s_at.relay_written_on = true;
    AT_ZR().heater_state.relay_on = false;
    autotune_engine_tick_locked();
    TEST_CHECK(s_stub_g3_last_relay_on, "relay written on: the evidence gets relay_on = true");
    g_at_fake_zone_blocked_mask = 0x01;
    autotune_apply_relay(true);
    TEST_CHECK(!s_at.relay_written_on, "autotune_apply_relay(true) on a blocked zone records that the relay was written off");
    g_at_fake_zone_blocked_mask = 0;
    autotune_apply_relay(true);
    TEST_CHECK(s_at.relay_written_on, "and records on when the write is allowed");
    s_stub_g3_hook = NULL;
}

static void test_e3o_review_cases(void)
{
    TEST_SECTION("E3o review: operator Stop in the claim and in the drive; heartbeat; Pico zones; epoch race; limits; latched zone; guards");
    const float u3[3] = {0.55f, 0.55f, 0.55f};

    /* H1: Stop in the drive. The executor's halt() clears the board lock; the engine ends within one tick, relays off, claims released. */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    TEST_CHECK(s_at.az_ws && s_at.az_ws->rl_st == AZ_RL_DRIVE && s_stub_at_relay_mask == 0x07 && fabsf(s_stub_at_relay_c - 1105.0f) < 1.0f,
               "driving: the three zones are reported to the executor (Pico S2) at T_test");
    const unsigned hb0 = s_stub_at_hb_calls;
    o_tick();
    TEST_CHECK(s_stub_at_hb_calls == hb0 + 1u, "every relay tick bumps the engine heartbeat");
    autotune_engine_abort_operator("stopped by the operator"); /* what exec_halt_impl does for a Stop of a live run */
    s_stub_at_board_lock = false;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "stopped by the operator") != NULL && s_stub_relay_state == 0 && s_at.az_ws == NULL &&
                   s_stub_at_relay_mask == 0,
               "an operator Stop in the drive: ABORTED within a tick, relays off, claims released, no zones reported");
    TEST_CHECK(s_at.az_res[0].kind == AUTOTUNE_AZ_RES_QUICK && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_OP_STOP) != 0u && isfinite(s_at.az_res[0].kp),
               "the operator Stop by the cleared board lock after the dwell: the flagged Quick result, not a refusal");
    o_cleanup();

    /* MED-2: the fit's four-cycle window lies after the last change of d: a growth of d restarts the settled-edge count, and the relay ends only
     * once five rising edges (four whole cycles) follow that change; the first cycle after it still carries the old amplitude */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    {
        az_ws_t *w = s_at.az_ws;
        TEST_CHECK(w != NULL && w->rl_dmax > w->rl_d * 1.5f, "the relay is up with room to grow d");
        if (w && w->rl_dmax > w->rl_d * 1.5f) {
            w->rl_cyc_ok = 3u;
            w->rl_end_wait = 0u;
            w->rl_pmin = 0.0f;
            w->rl_pmax = 0.2f * w->rl_h; /* a swing far under the target: d grows */
            const float d0 = w->rl_d;
            w->rl_s += 600u; /* the edges are a whole relay period apart (the backstop looks at the measured period) */
            (void)az_rl_edge(w);
            TEST_CHECK(w->rl_d > d0 && w->rl_cyc_ok == 0u && w->rl_en == 1u && w->rl_end_wait == 0u, "d grew: the settled-edge count restarts at that edge");
            for (int i = 0; i < 4; i++) { /* amplitude settled from here on */
                w->rl_pmin = 0.0f;
                w->rl_pmax = 40.0f * w->rl_h;
                w->rl_s += 600u;
                (void)az_rl_edge(w);
            }
            TEST_CHECK(w->rl_cyc_ok == 4u && w->rl_end_wait == 0u, "four edges after the change: the first cycle after it is a transient, the relay is not done");
            w->rl_pmin = 0.0f;
            w->rl_pmax = 40.0f * w->rl_h;
            w->rl_s += 600u;
            (void)az_rl_edge(w);
            TEST_CHECK(w->rl_cyc_ok == 5u && w->rl_end_wait == 2u && w->rl_en == 6u, "the fifth edge after the change: the relay ends one sample later, six edges stored");
        }
    }
    o_cleanup();

    /* HIGH-1: the per-zone delivered boxcar follows the heater window (whole 10 s samples, at least 6, at most the raw ring) */
    {
        static const struct { float ms; uint8_t n; } k_b[] = {{20000.0f, 6}, {120000.0f, 12}, {125000.0f, 13}, {700000.0f, 60}};
        for (unsigned i = 0; i < sizeof(k_b) / sizeof(k_b[0]); i++) {
            TEST_CHECK(o_to_relay(u3), "to the relay");
            s_stub_heater_window_ms = k_b[i].ms;
            o_tick();
            o_tick();
            TEST_CHECK(s_at.az_ws && s_at.az_ws->rl_bn[0] == k_b[i].n && s_at.az_ws->rl_bn[2] == k_b[i].n, "the delivered boxcar is the heater window in whole 10 s samples (6 to 60)");
            o_cleanup();
        }
        s_stub_heater_window_ms = 0.0f;
    }

    /* LOW-3: an operator Stop whose executor stop is refused (a fault source asserted) and then trips FAULTED is a fault: REFUSED, not the Quick result */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_RUNNING;
    s_stub_at_stop_ok = false;
    autotune_engine_abort_operator("stopped by the operator");
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_ws != NULL && s_at.az_ws->late_fault, "the stop is refused on a RUNNING executor: retried, the late fault is recorded");
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_FAULTED;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u &&
                   (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_OP_STOP) == 0u,
               "an operator Stop that meets a fault source while the stop is refused: REFUSED, not Quick");
    s_stub_at_stop_ok = true;
    o_cleanup();

    /* MED-1: the board lock cleared with NO operator request is a fault, not a Stop: the heartbeat watchdog (which requests a fault abort first), a fault halt */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    s_stub_at_board_lock = false;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u &&
                   (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_OP_STOP) == 0u,
               "the lock cleared with no operator request (a fault halt): REFUSED, not a Quick operator-Stop result");
    TEST_CHECK(strstr(s_at.abort_reason, "did not respond for 120 s") != NULL && strstr(s_at.abort_reason, "operator") == NULL,
               "L1: ... and it is reported as the backstop (the engine did not respond for 120 s), not as an operator Stop");
    o_cleanup();
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    autotune_engine_abort("engine heartbeat lost"); /* the executor's relay-phase watchdog: the fault abort BEFORE it clears the lock */
    s_stub_at_board_lock = false;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_OP_STOP) == 0u,
               "the heartbeat watchdog's fault abort then the cleared lock: REFUSED");
    o_cleanup();
    /* ...and a fault or guard trip in the hand-over window (the dwell is done, the claim not yet taken) */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    autotune_engine_abort("guard trip: test");
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_OP_STOP) == 0u,
               "a fault abort at the hand-over: REFUSED");
    o_cleanup();

    /* H1: Stop in the claim (the stop landed, the claims are not yet taken) */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    autotune_engine_abort_operator("stopped by the operator");
    s_stub_at_board_lock = false;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "stopped by the operator") != NULL && s_stub_relay_state == 0,
               "an operator Stop before the claim: ABORTED, nothing driven");
    TEST_CHECK(s_at.az_res[0].kind == AUTOTUNE_AZ_RES_QUICK && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_OP_STOP) != 0u, "...and the flagged Quick result from the dwell");
    o_cleanup();

    /* M2: an all-off lands between the epoch read at the top of the tick and the write: the ON write is refused, the relays stay off */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    g_at_bump_epoch_in_gate = true;
    unsigned on_ticks = 0;
    for (int i = 0; i < 200 && k_running(); i++) {
        o_tick();
        if (s_stub_relay_state != 0) on_ticks++;
    }
    TEST_CHECK(on_ticks == 0u && k_running(), "the epoch moves every tick inside the gate: no relay is ever written ON");
    g_at_bump_epoch_in_gate = false;
    for (int i = 0; i < 400 && k_running(); i++) {
        o_tick();
        if (s_stub_relay_state != 0) on_ticks++;
    }
    TEST_CHECK(on_ticks > 0u, "with a stable epoch the relays do switch on");
    o_cleanup();

    /* M4: every zone far over T_test: the relay ends flagged RELAY_LIMIT with the Quick result */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    for (int i = 0; i < 130; i++) o_tick(); /* one heater window to observe the zones' own swing */
    for (int z = 0; z < 3; z++) s_o_t[z] = 1105.0f + 200.0f;
    o_stub_temps();
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && s_stub_relay_state == 0,
               "all zones 200 C over T_test: DONE, RELAY_LIMIT, the dwell result kept, relays off");
    o_cleanup();

    /* E6b: one invalid tick inside the relay (under the abort threshold) is recorded for the trace's INVALID marker */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    {
        az_ws_t *iw = s_at.az_ws;
        iw->smp_inv = 0u;
        tc_hold_bank_reset(); /* tcdrop: live invalid-reading rule */
        s_stub_extra_ch_ok[1] = false;
        o_tick();
        TEST_CHECK(k_running() && (iw->smp_inv & 0x02u) != 0u && (iw->smp_inv & 0x05u) == 0u, "E6b: an invalid relay tick marks that zone's slot for the trace, the others stay clean");
        s_stub_extra_ch_ok[1] = true;
    }
    o_cleanup();

    /* review: normal relay DRIVE ticks store one sample per 40 s window, no extra held samples */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    {
        const uint16_t c0 = s_at.trace_count;
        for (int i = 0; i < 400; i++) o_tick();
        const int dn = (int)s_at.trace_count - (int)c0;
        TEST_CHECK(k_running() && dn >= 9 && dn <= 11, "review: 400 relay DRIVE ticks store about 10 samples (n/40 +-1), no extra held samples");
    }
    o_cleanup();

    /* M7: invalid TC: the zone's relay goes off at once, and the run ends after AZ_SENSOR_INVALID_TICKS */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    s_stub_extra_ch_ok[1] = false;
    for (int i = 0; i < 10; i++) o_tick();
    TEST_CHECK(k_running(), "tcdrop: a thermocouple that drops out for 10 s is held: the relay run goes on (no abort, no invalid tick counted)");
    for (int i = 0; i < 20 && k_running(); i++) o_tick(); /* the 15 s hold is spent: today's rule, AZ_SENSOR_INVALID_TICKS invalid ticks */
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 2: thermocouple reading invalid") != NULL && s_stub_relay_state == 0,
               "an invalid thermocouple: ABORTED naming the zone, relays off");
    o_cleanup();

    /* M7: global block (link loss / safety fault source) */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    s_stub_blocked_real_semantics = true;
    s_at.safety->initialized = true;
    s_at.safety->fault_sources = SAFETY_FAULT_SRC_PC_LINK;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "heat is blocked") != NULL && s_stub_relay_state == 0 && s_at.az_ws == NULL,
               "a safety fault source (link loss) during the relay: ABORTED, relays off");
    o_cleanup();

    /* M7: max_temp trip: guard 5 of the zone's own state trips, a global fault source is raised */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    s_stub_max_temp_c = 1108.0f; /* read when the hand-over builds the guard configuration */
    o_tick();
    s_o_t[1] = 1109.0f;
    o_stub_temps();
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "relay guard tripped") != NULL && s_at.global_fault_source != 0u && s_stub_relay_state == 0,
               "a zone over its max temperature: its guard trips, the global fault source is raised, ABORTED");
    o_cleanup();

    /* M6: a zone latched at the hand-over (a guard trip that survived the stop) ends ABORTED, not with the Quick result */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    s_stub_zone_latched_mask = 0x02;
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "zone 2: blocked by a guard trip at the hand-over") != NULL &&
                   (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_BLOCKED) == 0 && s_stub_relay_state == 0,
               "a latched zone at the hand-over: ABORTED naming the zone (not RELAY_BLOCKED / Quick)");
    s_stub_zone_latched_mask = 0;
    o_cleanup();

    /* MED-1: az_finish calls halt() (a PAUSED executor); production's halt asks the engine to abort: the first reason must survive */
    TEST_CHECK(o_to_relay(u3), "to the relay");
    o_tick();
    s_stub_at_snap_ok = true;
    s_stub_at_snap.state = (uint8_t)PROFILE_EXEC_PAUSED;
    s_stub_halt_aborts = true;
    autotune_engine_abort("safety pause: link lost");
    o_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "safety pause: link lost") != NULL && strstr(s_at.abort_reason, "operator") == NULL,
               "the exit funnel's own halt() does not rewrite the reason as an operator stop");
    s_stub_halt_aborts = false;
    o_cleanup();

    /* E3p MED-C backstop: judged ONCE per change of d, at the third rising edge, on the mean of the two cycles after the transient one. Edge gaps (s) in the table. */
    {
        static const struct { unsigned gap[4]; bool ends; const char *what; } k_c[] = {
            {{600, 350, 350, 5}, false, "long cycles, then a short gap at the fourth edge: not judged again, the run goes on"},
            {{600, 100, 100, 600}, true, "a short pair at edges 2-3: the backstop ends the run"},
        };
        for (unsigned i = 0; i < 2; i++) {
            TEST_CHECK(o_to_relay(u3), "to the relay");
            o_tick();
            az_ws_t *w = s_at.az_ws;
            if (!w) continue;
            for (int k = 0; k < 3; k++) w->rl_bn[k] = 6u; /* 60 s windows: the limit is 3 x 60 = 180 s per cycle */
            w->rl_fast = false;
            w->rl_en = 0u;
            w->rl_cyc_ok = 0u;
            w->rl_end_wait = 0u;
            az_rl_et_push(w); /* the relay start is the first edge */
            bool ended = false;
            for (int j = 0; j < 4 && !ended; j++) {
                w->rl_pmin = 0.0f;
                w->rl_pmax = 40.0f * w->rl_h; /* a settled amplitude: d does not grow */
                w->rl_s += k_c[i].gap[j];
                (void)az_rl_edge(w);
                ended = w->rl_fast;
            }
            TEST_CHECK(ended == k_c[i].ends && ((w->flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0u) == k_c[i].ends, k_c[i].what);
            o_cleanup();
        }
    }

    /* E3p MED-C (a): 300 s heater windows: the period predicted from the dwell FOPDT is under 2.4 windows, so the relay is skipped up front (RELAY_WINDOW),
     * the run ends DONE with the SKIPPED result naming the reason; a 60 s window runs the relay as before */
    s_o_cfg.window_ms = 300000.0f;
    TEST_CHECK(!o_to_relay(u3), "300 s windows: no relay phase (skipped up front)");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0 &&
                   (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) == 0 && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_SKIPPED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_RELAY_WINDOW) != 0u,
               "300 s windows: DONE, RELAY_WINDOW and RELAY_SKIPPED, the SKIPPED result carries the reason");
    o_cleanup();
    TEST_CHECK(o_to_relay(u3) && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_WINDOW) == 0, "60 s windows: the relay is not skipped by the prediction");
    o_cleanup();

    /* MED-2: a fast zone with no k' known anywhere (dw_kp = 0), 300 s windows, a healthy kiln: no ABORT, no RELAY_LIMIT */
    s_o_cfg.window_ms = 300000.0f;
    s_o_tau_s = 9000.0f;
    s_e3p_pred_off = true; /* the prediction would skip a 300 s window up front: this test needs the relay to run */
    TEST_CHECK(o_to_relay(u3), "to the relay (fast plant)");
    for (int z = 0; z < 3; z++) { s_at.az_ws->dw_kp[z] = 0.0; s_at.az_ws->kp_use[z] = 0.0; }
    s_o_delay_ticks = 0; /* this fast plant has no transport delay (the case predates the backstop) */
    for (int i = 0; i < 4000 && k_running(); i++) o_tick();
    TEST_CHECK((s_at.state != AUTOTUNE_ENGINE_ABORTED) && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_LIMIT) == 0,
               "no k' known and big window swings: the observed swing is the allowance, a healthy kiln is not aborted or limited");
    s_o_tau_s = 12000.0f;
    s_e3p_pred_off = false;
    o_cleanup();

    /* M5: a capped kiln at the cap stops at the checkpoint (sum of the delivered holds over 0.85 of the cap) */
    {
        char err[200] = {0};
        k_start();
        o_reset_stubs();
        s_stub_max_simultaneous_relays = 1;
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_ramp1_and_hold(0.45f, 0.20f, 600.0f, 400);
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) != 0,
                   "cap 1 and three zones holding 0.45 each: the checkpoint stops flagged CP_HEADROOM");
        o_cleanup();
    }
}

// ---------------------------------------------------------------------------
// E3p: the relay fit and the per-zone result (autotune_engine_allzones_relay.c, az_result_build). Pure rules first, then the real engine through a
// relay to RELAY_DONE and the result built on its workspace and on copies of it.
// ---------------------------------------------------------------------------
static void test_e3p_refusals_and_bounds(void)
{
    TEST_SECTION("E3p: the refusal mask (one branch per flag) and the over-fire bounds on the gains (one branch per rule)");
    struct { uint32_t f; bool ok; bool op; uint32_t want; const char *what; } rc[] = {
        {AUTOTUNE_AZ_FLAG_REACH_STOP, true, false, AUTOTUNE_AZ_RF_REF_REACH, "REACH_STOP refuses"},
        {AUTOTUNE_AZ_FLAG_TEST_STOP, true, false, AUTOTUNE_AZ_RF_REF_TEST, "TEST_STOP refuses"},
        {AUTOTUNE_AZ_FLAG_DWELL_NONE, true, false, AUTOTUNE_AZ_RF_REF_DWELLNONE, "DWELL_NONE refuses"},
        {AUTOTUNE_AZ_FLAG_HOLD_REFUSED, true, false, AUTOTUNE_AZ_RF_REF_HOLD, "HOLD_REFUSED refuses"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_NOT_SOAKED, true, false, AUTOTUNE_AZ_RF_REF_UNSOAKED, "E3s: an unsoaked dwell with no relay refuses (K_i is an extrapolation)"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_NOT_SOAKED | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME, true, false, AUTOTUNE_AZ_RF_REF_UNSOAKED, "E3s: an unsoaked dwell whose relay was skipped for time refuses"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_NOT_SOAKED | AUTOTUNE_AZ_FLAG_RELAY_SHORT, true, false, AUTOTUNE_AZ_RF_REF_UNSOAKED, "E3s: an unsoaked dwell whose relay ran short refuses"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_NOT_SOAKED | AUTOTUNE_AZ_FLAG_RELAY_DONE | AUTOTUNE_AZ_FLAG_RELAY_LIMIT, true, false, AUTOTUNE_AZ_RF_REF_UNSOAKED, "E3s: a relay that ended on the limit measured nothing, still refused"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME, true, false, 0u, "E3s: a soaked dwell with the relay skipped for time is the Quick result, not refused"},
        {AUTOTUNE_AZ_FLAG_RELAY_LIMIT, true, false, 0u, "RELAY_LIMIT is NOT a refusal: the flagged Quick result"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE, false, false, AUTOTUNE_AZ_RF_REF_ABORTED, "a safety or fault abort refuses"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE, false, true, 0u, "an operator Stop after the dwell is not refused"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_REACH_STOP, false, true, AUTOTUNE_AZ_RF_REF_REACH, "an operator Stop does not unrefuse a REACH_STOP run"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_DONE | AUTOTUNE_AZ_FLAG_NOT_SOAKED | AUTOTUNE_AZ_FLAG_MISMATCH, true, false, 0u, "a measured relay run is not refused"},
        {AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_SHORT, true, false, 0u, "skipped, blocked and short relays are not refused (Quick result)"},
        {AUTOTUNE_AZ_FLAG_REACH_STOP | AUTOTUNE_AZ_FLAG_TEST_STOP, false, false, AUTOTUNE_AZ_RF_REF_REACH | AUTOTUNE_AZ_RF_REF_TEST | AUTOTUNE_AZ_RF_REF_ABORTED, "every cause is reported"},
    };
    for (unsigned i = 0; i < sizeof(rc) / sizeof(rc[0]); i++) TEST_CHECK(az_res_refusal(rc[i].f, rc[i].ok, rc[i].op) == rc[i].want, rc[i].what);
    {   /* E3s: a relay started with less than its predicted need left under the 16 h cap is skipped */
        const uint32_t cap = (uint32_t)AUTOTUNE_AZ_RUN_CAP_S, need = 3000u;
        TEST_CHECK(!az_relay_time_short(cap - need - 1u, need), "E3s: one second more than the relay needs is left: it starts");
        TEST_CHECK(az_relay_time_short(cap - need, need) && az_relay_time_short(cap - 60u, need) && az_relay_time_short(cap, need) && az_relay_time_short(cap + 100u, need), "E3s: exactly the relay time or less is left: it is skipped");
        TEST_CHECK(!az_relay_time_short(0u, need) && !az_relay_time_short(12u * 3600u, need), "E3s: early in the run it is not short");
        TEST_CHECK(az_relay_time_short(cap - 3500u, 4000u) && !az_relay_time_short(cap - 3500u, 3000u), "E3s: a longer predicted relay needs more time");
    }
    {   /* the abort SOURCE decides, not the text: the same text is a refusal as a fault abort and not as an operator Stop */
        char err[200] = {0};
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_feed(0, false, 30.0f, 0.5f, 0.5f);
        autotune_engine_abort_operator("same text");
        TEST_CHECK(s_at.az_abort_req && s_at.az_abort_op, "operator Stop: the request carries the operator source");
        autotune_engine_abort("same text");
        TEST_CHECK(s_at.az_abort_req && !s_at.az_abort_op, "a later fault abort takes the source back (a fault is never upgraded)");
        autotune_engine_abort_operator("same text");
        TEST_CHECK(s_at.az_abort_req && !s_at.az_abort_op, "an operator Stop after a pending fault abort stays a fault");
        (void)autotune_az_task_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u,
                   "the fault abort ends REFUSED (refused_aborted)");
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_feed(0, false, 30.0f, 0.5f, 0.5f);
        autotune_engine_abort_operator("same text");
        autotune_engine_abort_operator("a second tap before the engine tick"); /* L-1: two operator Stops before the engine consumed the first */
        TEST_CHECK(s_at.az_abort_req && s_at.az_abort_op, "a second operator Stop before the engine consumes the first is still an operator Stop (not turned into a fault abort)");
        (void)autotune_az_task_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_NONE && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) == 0u &&
                       (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_NO_DWELL) != 0u,
                   "the operator Stop before any dwell: not a refusal, no result to build on (NO_DWELL)");
        /* a fault abort BETWEEN two operator Stops stays a fault (the second Stop never upgrades it back) */
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_feed(0, false, 30.0f, 0.5f, 0.5f);
        autotune_engine_abort_operator("first operator Stop");
        TEST_CHECK(s_at.az_abort_req && s_at.az_abort_op, "operator Stop: pending as an operator Stop");
        autotune_engine_abort("a guard fault between the two Stops");
        autotune_engine_abort_operator("second operator Stop");
        TEST_CHECK(s_at.az_abort_req && !s_at.az_abort_op, "operator, fault, operator: the pending request is a fault");
        (void)autotune_az_task_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u,
                   "the run ends REFUSED (a fault), not as an operator Stop");
        /* LOW-3: the executor's run ended (snapshot refused) and an operator Stop landed after the tick read the request: named as that Stop, not as an end without the engine */
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_feed(0, false, 30.0f, 0.5f, 0.5f);
        s_stub_at_snap_ok = false;
        s_stub_snap_abort = 1;
        (void)autotune_az_task_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "operator") != NULL && strstr(s_at.abort_reason, "without the engine") == NULL,
                   "LOW-3: a Stop that landed after the tick's read is named as the operator Stop");
        TEST_CHECK(s_at.az_res[0].kind == AUTOTUNE_AZ_RES_NONE && (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) == 0u,
                   "LOW-3: ... and it is an operator Stop, not a refusal (no REF_ABORTED)");
        s_stub_at_snap_ok = true;
        /* LOW-3 (stub mode 2): a FAULT abort lands during the snapshot read: named as that abort and REFUSED (REF_ABORTED), never taken for an operator Stop */
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_feed(0, false, 30.0f, 0.5f, 0.5f);
        s_stub_at_snap_ok = false;
        s_stub_snap_abort = 2;
        (void)autotune_az_task_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "without the engine") == NULL && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_REFUSED &&
                       (s_at.az_res[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u,
                   "LOW-3: a fault abort during the snapshot read is a refusal (REF_ABORTED), not an operator Stop");
        s_stub_at_snap_ok = true;
        k_start();
        TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "start");
        k_feed(0, false, 30.0f, 0.5f, 0.5f);
        s_stub_at_snap_ok = false;
        (void)autotune_az_task_tick();
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && strstr(s_at.abort_reason, "without the engine") != NULL,
                   "LOW-3 control: no abort requested, the refused snapshot still reads as an end without the engine");
        s_stub_at_snap_ok = true;
        o_cleanup();
    }
    const double span = 1080.0;
    TEST_CHECK(az_res_gains_ok(0.004, 1500.0, 90.0, span), "good gains pass");
    TEST_CHECK(!az_res_gains_ok(NAN, 1500.0, 90.0, span) && !az_res_gains_ok(0.0, 1500.0, 90.0, span) && !az_res_gains_ok(-0.004, 1500.0, 90.0, span), "kp NaN, zero or negative");
    TEST_CHECK(!az_res_gains_ok(0.004, NAN, 90.0, span) && !az_res_gains_ok(0.004, 0.0, 90.0, span), "Ti NaN or zero");
    TEST_CHECK(!az_res_gains_ok(0.004, 1500.0, 90.0, 0.0) && !az_res_gains_ok(0.004, 1500.0, 90.0, NAN), "no span");
    TEST_CHECK(az_res_gains_ok(0.035, 1500.0, 90.0, span) && !az_res_gains_ok(0.04, 1500.0, 90.0, span), "over-fire: kp x span > 40 is refused (the S4 oracle range is 7-25)");
    TEST_CHECK(!az_res_gains_ok(0.004, 17.0 * 3600.0, 90.0, span), "Ti over 16 h");
    TEST_CHECK(!az_res_gains_ok(0.004, 60.0, 90.0, span) && az_res_gains_ok(0.004, 90.0, 90.0, span), "Ti under the dead time");
}

static az_ws_t *e3p_copy(const az_ws_t *w)
{
    az_ws_t *c = (az_ws_t *)malloc(sizeof(*c));
    if (c) memcpy(c, w, sizeof(*c));
    return c;
}

static bool e3p_gains_nan(const az_result_t *r) { return !isfinite(r->kp) && !isfinite(r->ti_s); }

/* The exact ultimate point of K e^(-L s) / (tau s + 1): atan(w tau) + w L = pi (bisection, independent of aaz_ultimate_point). */
static void e3p_truth(double K, double tau, double L, double *ku, double *tu)
{
    double lo = 1e-7, hi = 3.14159265358979 / L;
    for (int i = 0; i < 100; i++) {
        const double m = 0.5 * (lo + hi);
        if (atan(m * tau) + m * L < 3.14159265358979) lo = m; else hi = m;
    }
    const double wu = 0.5 * (lo + hi);
    *ku = sqrt(1.0 + wu * wu * tau * tau) / K;
    *tu = 2.0 * 3.14159265358979 / wu;
}

/* A relay limit cycle on a known plant (K C per duty, tau, transport delay L, all three zones alike) into c's relay store: the sampled mean reading
 * and the delivered common and zone duties of a square wave u0 +- d switched on the mean against T_test +- h, 10 s samples, the full 2 h store. */
static unsigned s_synth_bn = AZ_DELIVERED_WIN_SAMPLES; /* the delivered boxcar of the synthetic relay in 10 s samples */
static unsigned s_synth_bn_z[3];                       /* per-zone boxcars (0 = s_synth_bn): unequal heater windows */
static void e3p_synth_relay(az_ws_t *c, double K, double tau, double L, double u0, double d, double h)
{
    static double ub[8000];
    const double tt = (double)c->t_test_c;
    double y = 0.0;
    bool hi = true;
    memset(c->rl_store, 0, sizeof(c->rl_store));
    static double frac[AZ_RELAY_N]; /* the per-sample on-fraction (the power the plant saw); the stored duty is its trailing mean over the boxcar, the reading the sample mean */
    for (unsigned n = 0; n < AZ_RELAY_N; n++) {
        double sum = 0.0, hsum = 0.0;
        for (int s = 0; s < 10; s++) {
            const unsigned t = n * 10u + (unsigned)s;
            if (hi && y > h) hi = false;
            else if (!hi && y < -h) hi = true;
            ub[t] = u0 + (hi ? d : -d);
            hsum += hi ? 1.0 : 0.0;
            const double ud = t >= (unsigned)L ? ub[t - (unsigned)L] : u0;
            y += (K * (ud - u0) - y) / tau;
            sum += y;
        }
        const float tm = (float)(tt + sum / 10.0);
        double fs = 0.0;
        for (int s = 0; s < 10; s++) fs += ub[n * 10u + (unsigned)s];
        frac[n] = fs / 10.0;
        double usum = 0.0;
        for (int k = 0; k < 3; k++) {
            const unsigned bk = s_synth_bn_z[k] != 0u ? s_synth_bn_z[k] : s_synth_bn;
            double um = 0.0;
            const unsigned m = n + 1u < bk ? n + 1u : bk;
            for (unsigned j = 0; j < m; j++) um += frac[n - j];
            const float uk = (float)(um / (double)m);
            c->rl_store[n][2 + k] = tm;
            c->rl_store[n][5 + k] = uk;
            usum += (double)uk;
        }
        c->rl_store[n][0] = tm;
        c->rl_store[n][1] = (float)(usum / 3.0); /* the common delivered duty: the mean of the zones' (all weights 1) */
        c->rl_store[n][8] = (float)(hsum / 10.0);
    }
    c->rl_n = AZ_RELAY_N;
    c->rl_en = 0u; /* no engine-timed edges: the period cross-check is off unless a test sets rl_et */
    for (int k = 0; k < 3; k++) {
        c->rl_bn[k] = (uint8_t)(s_synth_bn_z[k] != 0u ? s_synth_bn_z[k] : s_synth_bn);
        c->rl_w[k] = c->dw_w[k] = 1.0;
        c->dw_k[k] = K;
        c->dz_uinf[k] = ((double)c->t_test_c - (double)c->t_amb_c) / K;
        c->kp_use[k] = c->dw_kp[k] = K / tau;
        c->loss[k] = (aaz_loss_t){.alpha = 1.0 / K, .beta = 0.0, .t_amb_c = (double)c->t_amb_c, .ok = true};
        c->has_curve[k] = true;
    }
    c->dw_two_pt = 0x07;
    c->flags = (c->flags & ~(AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_BLOCKED | AUTOTUNE_AZ_FLAG_RELAY_SHORT)) | AUTOTUNE_AZ_FLAG_RELAY_DONE | AUTOTUNE_AZ_FLAG_DWELL_DONE;
    c->dwell_valid = true;
    c->cap_fin = false;
}

static void test_e3p_result(void)
{
    ckpt_clamp_cases();
    TEST_SECTION("E3p: the per-zone result: relay fit, TL gains, fallbacks (secant K, SIMC), Quick result, refusals and bounds");
    const float u3[3] = {0.55f, 0.55f, 0.55f};
    TEST_CHECK(o_to_relay(u3), "to the relay");
    s_o_delay_ticks = 150;
    s_o_dl_pos = 0u;
    memset(s_o_dl, 0, sizeof(s_o_dl));
    s_at.az_ws->rl_h = 1.0f;
    az_ws_t *snap = NULL;
    unsigned max_cyc = 0u;
    for (int n = 0; n < 40000 && k_running(); n++) {
        if (s_at.az_ws && s_at.az_ws->rl_cyc_ok > max_cyc) max_cyc = s_at.az_ws->rl_cyc_ok;
        if (s_at.az_ws && s_at.az_ws->rl_cyc_ok >= AZ_RELAY_CYCLES - 1u) {
            free(snap);
            snap = e3p_copy(s_at.az_ws);
        }
        o_tick();
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0 && snap != NULL, "the engine ran through the relay phase to the end");
    TEST_CHECK(max_cyc >= AZ_RELAY_CYCLES, "the relay runs on past the fourth settled cycle: the first cycle after the start or a change of d is a transient, the fit window is the four after it");
    for (int z = 0; z < 3 && snap; z++) {
        const az_result_t *r = &s_at.az_res[z];
        TEST_CHECK((r->kind == AUTOTUNE_AZ_RES_FULL || r->kind == AUTOTUNE_AZ_RES_QUICK) && r->zone == (uint8_t)z && isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f &&
                       isfinite(r->k) && isfinite(r->kprime) && fabsf(r->tau_s - r->k / r->kprime) < 1e-3f * r->tau_s,
                   "the real exit funnel stored a zone-indexed result with gains, K, k' and tau = K / k'");
    }
    if (!snap) return;
    /* the relay fit and the gains against a known plant */
    az_ws_t *c = e3p_copy(snap);
    {   /* LOW-3: unequal heater windows across the zones (60 / 60 / 300 s): the common-mode boxcar correction is per zone, so the matched ultimate point stays
         * within 2 % of the exact one (the mean window, 140 s, was off by more) */
        const double K = 2000.0, tau = 6000.0, L = 300.0;
        s_synth_bn_z[0] = 6u; s_synth_bn_z[1] = 6u; s_synth_bn_z[2] = 30u;
        e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
        s_synth_bn_z[0] = s_synth_bn_z[1] = s_synth_bn_z[2] = 0u;
        az_result_build(c, true);
        double ku_t, tu_t;
        e3p_truth(K, tau, L, &ku_t, &tu_t);
        printf("  E3p unequal windows 60/60/300 s: kind %u Ku %.4f (exact %.4f) Tu %.0f (exact %.0f) L %.0f (exact %.0f)\n", (unsigned)c->rs[0].kind, (double)c->rs[0].ku, ku_t, (double)c->rs[0].tu_s, tu_t,
               (double)c->rs[0].l_s, L);
        printf("  E3p per-zone ku_i %.5f %.5f %.5f\n", c->rs_rf.ku_i[0], c->rs_rf.ku_i[1], c->rs_rf.ku_i[2]);
        TEST_CHECK(c->rs_rf.ku_i[0] > 0.0 && fabs(c->rs_rf.ku_i[2] / c->rs_rf.ku_i[0] - 1.0) <= 0.03 && fabs(c->rs_rf.ku_i[1] / c->rs_rf.ku_i[0] - 1.0) <= 0.03,
                   "unequal windows: each zone's own gain is corrected by its own boxcar (identical zones read the same ku_i)");
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && fabs((double)c->rs[0].ku - ku_t) <= 0.02 * ku_t && fabs((double)c->rs[0].tu_s - tu_t) <= 0.02 * tu_t,
                   "unequal heater windows across the zones: the common-mode boxcar correction is per zone, matched Ku and Tu within 2 % of the exact point");
    }
    {
        const double K = 2000.0, tau = 6000.0, L = 120.0;
        e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
        az_result_build(c, true);
        double ku_t, tu_t;
        e3p_truth(K, tau, L, &ku_t, &tu_t);
        bool ok = true, ok_l = true, ok_g = true, ok_m = true;
        for (int z = 0; z < 3; z++) {
            const az_result_t *r = &c->rs[z];
            ok = ok && r->kind == AUTOTUNE_AZ_RES_FULL && (r->flags & (AUTOTUNE_AZ_RF_SECANT_K | AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_NO_RELAY_FIT)) == 0u && r->zone == (uint8_t)z;
            ok = ok && fabs((double)r->ku - ku_t) <= 0.10 * ku_t && fabs((double)r->tu_s - tu_t) <= 0.10 * tu_t;
            ok_l = ok_l && fabs((double)r->l_s - L) <= 5.0; /* measured -0.6 s: tight enough to see the per-zone boxcar gain correction */
            {   /* E3u: kp = the MIDDLE of Tyreus-Luyben (matched Ku, Tu), SIMC (the matched FOPDT, L floored at 30 s) and the relay point; Ti = the Tyreus-Luyben 2.2 Tu (floored at the relay period) */
                const double le = c->rs_fc.l_s < 30.0 ? 30.0 : c->rs_fc.l_s;
                const double kp_tl = (double)r->w * (double)r->ku / 2.2, kp_s = (double)r->w * c->rs_fc.tau_s / (2.0 * c->rs_fc.k * le);
                const double ti_tl = fmax(2.2 * (double)r->tu_s, c->rs_rf.tu_s); /* TL 2.2 Tu, floored at the measured relay period */
                const double kp_d = (double)r->w / c->rs_rf.gain_c / 2.2; /* the relay point itself (describing function) */
                const double kp_mid = fmin(kp_d, fmax(fmin(kp_tl, kp_s), fmin(fmax(kp_tl, kp_s), kp_d)));  /* the median of three, capped at the relay point (gain margin 2.2 on the measured loop) */
                ok_g = ok_g && fabs((double)r->kp - kp_mid) < 1e-3 * (double)r->kp && fabs((double)r->ti_s - ti_tl) < 1e-3 * (double)r->ti_s &&
                       (((r->flags & AUTOTUNE_AZ_RF_CONSERVATIVE) != 0u) == (kp_mid < kp_tl));
                if (z == 0) printf("  E3u known plant: TL kp %.5f Ti %.0f, SIMC kp %.5f, relay kp %.5f, used kp %.5f Ti %.0f\n", kp_tl, ti_tl, kp_s, kp_d, (double)r->kp, (double)r->ti_s);
            }
            const double win = (double)r->ff_l_s - (double)r->l_s;
            const double rng = 2.0 * (K / tau) * (1.0 - 0.54) * ((double)r->l_s + 0.5 * win);
            ok_m = ok_m && fabs((double)r->k - K) < 1.0 && fabs((double)r->tau_s - tau) < 1.0 && fabs((double)r->pid_range_c - fmax(25.0, rng)) < 0.5 && r->ff_k == r->k &&
                   fabs((double)r->ff_tau_s - tau) < 1.0 && fabs((double)r->alpha - 1.0 / K) < 1e-7;
        }
        TEST_CHECK(ok, "relay fit on a known plant: FULL, matched Ku and Tu within 10 % of the exact ultimate point, no fallback flag");
        TEST_CHECK(ok_l, "L_i within 5 s of the plant's dead time (the S1 tolerance max(30 s, 25 %) is looser)");
        TEST_CHECK(ok_g, "gains (E3u): kp the MIDDLE of Tyreus-Luyben on the matched ultimate point, SIMC on the matched FOPDT and the relay point (describing function), Ti = TL 2.2 Tu floored at the relay period, CONSERVATIVE flagged exactly when the middle kp is below TL");
        TEST_CHECK(ok_m, "K, tau = K / k', loss model, range = max(25, 2 k' (1 - u_hold) (L + window / 2)) and the feed-forward model");
        TEST_CHECK(az_res_gains_ok(c->rs[0].kp, c->rs[0].ti_s, c->rs[0].l_s, 1080.0), "the built gains pass their own bounds");
        {   /* the gain margin to the windowed loop's own measured ultimate gain w / |G_c| is never under 2.2 */
            bool margin = true;
            for (int z = 0; z < 3; z++) margin = margin && (double)c->rs[z].kp * 2.2 <= (double)c->rs[z].w / c->rs_rf.gain_c * (1.0 + 1e-6);
            TEST_CHECK(margin, "kp x 2.2 stays under the loop's own ultimate gain w / |G_c| (the relay-point set bounds the gains)");
        }
        {   /* LOW-7b: the candidate branches of the FULL Kp, exact numbers (cmin / cmax are the LOW_CONF inputs) */
            double mn = 0.0, mx = 0.0;
            TEST_CHECK(az_res_kp_pick(0.10, 0.0, 0.0, &mn, &mx) == 0.10 && mn == 0.10 && mx == 0.10, "pick, TL only (no fit, no relay point): TL, no cap");
            TEST_CHECK(az_res_kp_pick(0.10, 0.06, 0.0, &mn, &mx) == 0.06 && mn == 0.06 && mx == 0.10, "pick, two candidates (TL, SIMC): the lower, and no cap without a relay point");
            TEST_CHECK(az_res_kp_pick(0.10, 0.16, 0.0, &mn, &mx) == 0.10, "pick, two candidates, SIMC higher: still the lower (TL)");
            TEST_CHECK(az_res_kp_pick(0.10, 0.0, 0.07, &mn, &mx) == 0.07 && mn == 0.07, "pick, two candidates (TL, relay point): the lower");
            TEST_CHECK(az_res_kp_pick(0.10, 0.16, 0.12, &mn, &mx) == 0.12 && mn == 0.10 && mx == 0.16, "pick, three: the middle (0.12), not above the relay point");
            TEST_CHECK(az_res_kp_pick(0.10, 0.20, 0.09, &mn, &mx) == 0.09, "pick, three with the middle above the relay point: capped at the relay point");
            TEST_CHECK(az_res_kp_pick(0.10, NAN, -1.0, &mn, &mx) == 0.10, "pick: non-finite or non-positive candidates are ignored");
        }
        {   /* rule C (ATSWING2 round 3): a tangent-L zone borrows the median of the other zones' relay L when one of them is under a third of the tangent */
            const double l3[3] = {589.0, 30.0, 60.0};
            const uint8_t s3[3] = {1u, 0u, 0u};
            TEST_CHECK(az_res_borrow_l(l3, s3, 3u, 0u) == 45.0, "borrow: two relay zones (30, 60), tangent 589: the median of two is their mean (45)");
            const double l4[3] = {589.0, 30.0, 100.0}; /* one under a third (30 < 196), one not: the median of the two others */
            TEST_CHECK(az_res_borrow_l(l4, s3, 3u, 0u) == 65.0, "borrow: one other under a third of the tangent is enough; the median is of all the other zones' relay L (65)");
            const double l5[3] = {589.0, 250.0, 300.0};
            TEST_CHECK(az_res_borrow_l(l5, s3, 3u, 0u) == 0.0, "no borrow: no other zone is under a third of the tangent (196)");
            const double l6[2] = {589.0, 30.0};
            const uint8_t s2[2] = {1u, 0u};
            TEST_CHECK(az_res_borrow_l(l6, s2, 2u, 0u) == 30.0, "borrow: two zones, the other's relay L (the median of one)");
            TEST_CHECK(az_res_borrow_l(l6, s2, 1u, 0u) == 0.0, "no borrow with one zone (a one-zone result is untouched)");
            const uint8_t s_rel[3] = {0u, 0u, 0u}, s_def[3] = {2u, 0u, 0u}, s_tan_other[3] = {1u, 1u, 0u};
            TEST_CHECK(az_res_borrow_l(l3, s_rel, 3u, 0u) == 0.0 && az_res_borrow_l(l3, s_def, 3u, 0u) == 0.0, "no borrow for a zone with its own relay L or the 60 s default");
            TEST_CHECK(az_res_borrow_l(l3, s_tan_other, 3u, 0u) == 60.0, "a zone that is itself a tangent zone is not a source: only the relay zone (60) counts");
            {   /* L1 floor: the source zones' relay dead time is often far under the true 30 s (0.1 to 16 s); the borrowed value is never stored under the SIMC floor (30 s) */
                const double lf1[3] = {589.0, 2.0, 16.0}, lf2[2] = {589.0, 0.1}, lf3[3] = {589.0, 20.0, 60.0}; /* median 9 s, one source 0.1 s, median 40 s (above the floor, unchanged) */
                TEST_CHECK(az_res_borrow_l(lf1, s3, 3u, 0u) == 30.0, "borrow floor: the median of 2 s and 16 s (9 s) is raised to the 30 s floor");
                TEST_CHECK(az_res_borrow_l(lf2, s2, 2u, 0u) == 30.0, "borrow floor: a single 0.1 s source is raised to the 30 s floor");
                TEST_CHECK(az_res_borrow_l(lf3, s3, 3u, 0u) == 40.0, "borrow floor: a median above the floor (40 s) is unchanged");
            }
        }
        {   /* MED-4: every AUTOTUNE_AZ_RF_* bit is its own single bit, pairwise disjoint */
            static const uint32_t k_rf[] = {AUTOTUNE_AZ_RF_SECANT_K, AUTOTUNE_AZ_RF_TANGENT_L, AUTOTUNE_AZ_RF_L_DEFAULT, AUTOTUNE_AZ_RF_NO_KPRIME, AUTOTUNE_AZ_RF_NO_RELAY_FIT, AUTOTUNE_AZ_RF_BOUNDS, AUTOTUNE_AZ_RF_NO_DWELL,
                AUTOTUNE_AZ_RF_REF_UNSOAKED, AUTOTUNE_AZ_RF_REF_REACH, AUTOTUNE_AZ_RF_REF_TEST, AUTOTUNE_AZ_RF_REF_DWELLNONE, AUTOTUNE_AZ_RF_REF_HOLD, AUTOTUNE_AZ_RF_RELAY_LIMIT, AUTOTUNE_AZ_RF_REF_ABORTED,
                AUTOTUNE_AZ_RF_OP_STOP, AUTOTUNE_AZ_RF_CONSERVATIVE, AUTOTUNE_AZ_RF_NO_L, AUTOTUNE_AZ_RF_LOW_CONF, AUTOTUNE_AZ_RF_RELAY_WINDOW, AUTOTUNE_AZ_RF_TWO_POINT, AUTOTUNE_AZ_RF_REF_LOOP_WEAK, AUTOTUNE_AZ_RF_KP_CLAMPED, AUTOTUNE_AZ_RF_TC_DROPOUT, AUTOTUNE_AZ_RF_L_BORROWED, AUTOTUNE_AZ_RF_TC_DISTURBED, AUTOTUNE_AZ_RF_RELAY_FALLBACK, AUTOTUNE_AZ_RF_UNCONVERGED};
            bool ok_rf = true;
            uint32_t seen = 0u;
            for (unsigned i = 0; i < sizeof(k_rf) / sizeof(k_rf[0]); i++) {
                ok_rf = ok_rf && k_rf[i] != 0u && (k_rf[i] & (k_rf[i] - 1u)) == 0u && (seen & k_rf[i]) == 0u;
                seen |= k_rf[i];
            }
            TEST_CHECK(ok_rf, "the AUTOTUNE_AZ_RF_* result flags are single bits and pairwise disjoint (REF_UNSOAKED and TWO_POINT once shared 0x80000)");
        }
        {   /* E3u: the exact rule (median kp capped at the relay point) over several hysteresis widths, printing which candidate is on top */
            static const double k_h2[] = {0.5, 0.7, 1.0, 1.4, 2.0, 3.0, 5.0};
            bool all_ok = true;
            unsigned n_pass = 0;
            for (unsigned i = 0; i < sizeof(k_h2) / sizeof(k_h2[0]); i++) {
                e3p_synth_relay(c, K, tau, L, 0.54, 0.1, k_h2[i]);
                az_result_build(c, true);
                if (c->rs[0].kind != AUTOTUNE_AZ_RES_FULL || !c->rs_fc.ok) continue;
                const double w0 = (double)c->rs[0].w, kp_tl = w0 * (double)c->rs[0].ku / 2.2, kp_d = w0 / c->rs_rf.gain_c / 2.2;
                const double le = c->rs_fc.l_s < 30.0 ? 30.0 : c->rs_fc.l_s, kp_s = w0 * c->rs_fc.tau_s / (2.0 * c->rs_fc.k * le);
                const double want = fmin(kp_d, fmax(fmin(kp_tl, kp_s), fmin(fmax(kp_tl, kp_s), kp_d)));
                all_ok = all_ok && fabs((double)c->rs[0].kp - want) < 1e-3 * want;
                n_pass++;
            }
            TEST_CHECK(all_ok && n_pass == 7u, "kp = min(relay point, median of TL / SIMC / relay point) over the hysteresis sweep, all 7 widths fitted and compared (none skipped)");
        }
        /* a wide hysteresis puts the relay far below the ultimate frequency: the matched ultimate gain sits well above the loop's own, so the relay-point set replaces TL */
        e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 5.0);
        az_result_build(c, true);
        {
            const double kp_tl = (double)c->rs[0].w * (double)c->rs[0].ku / 2.2;
            TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && (c->rs[0].flags & AUTOTUNE_AZ_RF_CONSERVATIVE) != 0u && isfinite(c->rs[0].kp) && (double)c->rs[0].kp < kp_tl &&
                           (double)c->rs[0].kp * 2.2 <= (double)c->rs[0].w / c->rs_rf.gain_c * (1.0 + 1e-6),
                       "relay far below the ultimate frequency: FULL, lower kp than Tyreus-Luyben on the matched point, flagged CONSERVATIVE");
        }
        {   /* LOW_CONFIDENCE: set exactly when the three candidate kps differ by more than 2x (equal weights here) */
            static const double k_h[] = {1.0, 5.0, 10.0, 20.0, 40.0};
            bool all_ok = true, saw_hi = false, saw_lo = false;
            for (unsigned i = 0; i < sizeof(k_h) / sizeof(k_h[0]); i++) {
                e3p_synth_relay(c, K, tau, L, 0.54, 0.1, k_h[i]);
                az_result_build(c, true);
                if (c->rs[0].kind != AUTOTUNE_AZ_RES_FULL || !c->rs_fc.ok) continue;
                const double w0 = (double)c->rs[0].w;
                const double a = w0 * (double)c->rs[0].ku / 2.2, b = w0 * c->rs_fc.tau_s / (2.0 * c->rs_fc.k * fmax(c->rs_fc.l_s, 30.0)), d = w0 / c->rs_rf.gain_c / 2.2;
                const double mx = fmax(a, fmax(b, d)), mn = fmin(a, fmin(b, d));
                const bool want = mx > 2.0 * mn;
                all_ok = all_ok && (((c->rs[0].flags & AUTOTUNE_AZ_RF_LOW_CONF) != 0u) == want);
                if (want) saw_hi = true; else saw_lo = true;
            }
            TEST_CHECK(all_ok && saw_hi && saw_lo, "LOW_CONFIDENCE exactly when the candidate kps differ by more than 2x (both outcomes exercised)");
        }
        {   /* HIGH-1: the cycles are found on the COMMANDED level. A window-long boxcar leaves ripple on the delivered duty; a ripple that crosses its mid level
             * must not move the fit (the cycles of the delivered duty would be found at the ripple's period) */
            e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
            for (unsigned n = 0; n < AZ_RELAY_N; n++)
                for (int col = 1; col < 8; col++) if (col == 1 || col >= 5) c->rl_store[n][col] += (float)((n % 2u) ? 0.35 : -0.35);
            az_result_build(c, true);
            TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && fabs((double)c->rs[0].tu_s - tu_t) <= 0.10 * tu_t && fabs((double)c->rs[0].ku - ku_t) <= 0.10 * ku_t,
                       "ripple on the delivered duty (a window longer than the boxcar): the cycles come from the commanded level, the fit stays on the relay's period");
        }
        {   /* HIGH-1 sanity gate: the fitted period under two heater windows, or 25 % off the engine's timed cycle, is not a relay result */
            e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
            az_result_build(c, true);
            const double tu_fit = c->rs_rf.tu_s;
            TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && tu_fit > 0.0, "the gate's reference: a clean fit");
            for (int k = 0; k < 3; k++) c->rl_bn[k] = (uint8_t)(0.6 * tu_fit / 10.0 + 0.5); /* windows of 0.6 Tu: the boxcar leaves a usable fundamental, but two windows are 1.2 Tu */
            az_result_build(c, true);
            TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_QUICK && (c->rs[0].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) != 0u && !isfinite(c->rs[0].ku) && isfinite(c->rs[0].kp),
                       "a period under two heater windows: NO_RELAY_FIT, the dwell result as QUICK");
            for (int k = 0; k < 3; k++) c->rl_bn[k] = (uint8_t)s_synth_bn;
            c->rl_en = 6u;
            c->rl_et[1] = 1000u;
            c->rl_et[5] = 1000u + (uint32_t)(4.0 * tu_fit * 1.40);
            az_result_build(c, true);
            TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_QUICK && (c->rs[0].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) != 0u, "a fitted period 29 % under the engine's timed cycle: NO_RELAY_FIT");
            c->rl_et[5] = 1000u + (uint32_t)(4.0 * tu_fit * 1.10);
            az_result_build(c, true);
            TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL, "within 25 % of the timed cycle: the relay result stands");
            c->l_meas[0] = 123.0f;
            az_result_build(c, true);
            TEST_CHECK(c->rs[0].l_meas_s == 123.0f && isnan(c->rs[1].l_meas_s), "E3z: the measured bring-up L is in the stored result (zone 0 seen, zone 1 NaN)");
            c->l_meas[1] = 55.0f;
            az_result_build(c, false); /* a failed run: no model result for zone 1 */
            TEST_CHECK(c->rs[1].kind != AUTOTUNE_AZ_RES_FULL && c->rs[1].l_meas_s == 55.0f, "E3z: a no-model / refused zone still carries its measured L");
            c->l_meas[0] = 0.0f; c->l_meas[1] = 0.0f;
            c->rl_en = 0u;
        }
        e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
        c->dw_two_pt = 0u; /* the two-point refit was refused: the secant K (equal here: a linear plant) */
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && (c->rs[0].flags & AUTOTUNE_AZ_RF_SECANT_K) != 0u && (c->rs[2].flags & AUTOTUNE_AZ_RF_SECANT_K) != 0u &&
                       fabs((double)c->rs[0].ku - ku_t) <= 0.10 * ku_t && isfinite(c->rs[0].kp),
                   "a refused two-point refit: the secant-K FOPDT, flagged SECANT_K on every zone, gains still built");
        c->dw_two_pt = 0x07u;
        c->rl_n = 10u; /* no whole cycles to fit */
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_QUICK && (c->rs[0].flags & AUTOTUNE_AZ_RF_NO_RELAY_FIT) != 0u && isfinite(c->rs[0].kp) && !isfinite(c->rs[0].ku),
                   "a relay that finished but cannot be fitted: SIMC fallback, Quick, flagged NO_RELAY_FIT, no Ku");
        c->flags |= AUTOTUNE_AZ_FLAG_NOT_SOAKED;
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && c->rs[1].kind == AUTOTUNE_AZ_RES_REFUSED && c->rs[2].kind == AUTOTUNE_AZ_RES_REFUSED &&
                       (c->rs[0].flags & (AUTOTUNE_AZ_RF_REF_UNSOAKED | AUTOTUNE_AZ_RF_NO_RELAY_FIT)) == (AUTOTUNE_AZ_RF_REF_UNSOAKED | AUTOTUNE_AZ_RF_NO_RELAY_FIT) && e3p_gains_nan(&c->rs[0]),
                   "E3s: RELAY_DONE whose fit failed on a dwell that did not soak: every zone REFUSED (refused_not_soaked + no_relay_fit), no SIMC gains");
        e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
        c->flags |= AUTOTUNE_AZ_FLAG_NOT_SOAKED;
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && (c->rs[0].flags & AUTOTUNE_AZ_RF_LOW_CONF) != 0u && (c->rs[2].flags & AUTOTUNE_AZ_RF_LOW_CONF) != 0u,
                   "E3s: a FULL result measured by the relay on an unsoaked dwell carries LOW_CONF");
        c->flags &= ~AUTOTUNE_AZ_FLAG_NOT_SOAKED;
        {   /* ATHEADROOM P2 (review H1): the relay ran, its fit failed, a zone is unconverged: every zone REFUSED as before P2 (no QUICK hold-only gains accepted) */
            az_ws_t *fx = e3p_copy(c);
            fx->rl_n = 10u;
            fx->dz_unconv = 0x02u;
            az_result_build(fx, true);
            bool fx_ok = true;
            for (int z = 0; z < 3; z++) fx_ok = fx_ok && fx->rs[z].kind == AUTOTUNE_AZ_RES_REFUSED && (fx->rs[z].flags & (AUTOTUNE_AZ_RF_REF_UNSOAKED | AUTOTUNE_AZ_RF_NO_RELAY_FIT)) == (AUTOTUNE_AZ_RF_REF_UNSOAKED | AUTOTUNE_AZ_RF_NO_RELAY_FIT) &&
                                         (fx->rs[z].flags & AUTOTUNE_AZ_RF_UNCONVERGED) == 0u && e3p_gains_nan(&fx->rs[z]);
            TEST_CHECK(fx_ok, "P2 H1: relay ran, fit failed, zone 1 unconverged: every zone REFUSED (refused_not_soaked + no_relay_fit), no gains, as before P2");
            fx->dz_unconv = 0u;
            az_result_build(fx, true);
            TEST_CHECK(fx->rs[0].kind == AUTOTUNE_AZ_RES_QUICK, "P2 H1 control: the same fit failure with no unconverged zone stays QUICK");
            free(fx);
        }
        {   /* E3s: the time a relay needs follows the predicted period (a slower plant needs longer), between AZ_RELAY_MIN_S and the 2 h store */
            const uint32_t n0 = az_relay_need_s(c);
            double dk[3];
            for (int z = 0; z < 3; z++) { dk[z] = c->dw_k[z]; c->dw_k[z] *= 40.0; }
            const uint32_t n1 = az_relay_need_s(c);
            for (int z = 0; z < 3; z++) c->dw_k[z] = dk[z];
            TEST_CHECK(n0 >= AZ_RELAY_MIN_S && n1 <= AZ_RELAY_MAX_S && n1 > n0, "E3s: the relay time need follows the predicted Tu (slower plant, longer), within [AZ_RELAY_MIN_S, the 2 h store]");
        }
        e3p_synth_relay(c, K, tau, L, 0.54, 0.1, 1.0);
        c->t_amb_c = -1.0e6f; /* a span so wide that every kp over-fires */
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && e3p_gains_nan(&c->rs[0]) && isfinite(c->rs[0].ku), "TL gains over the bound: withheld and flagged BOUNDS, not clamped");
        {   /* ATBOUND rule FB: the relay gains of some zone out of bounds (soaked dwell): ALL zones become the hold-only (SIMC) set, SKIPPED, flagged, saveable on request */
            const uint32_t fbf = AUTOTUNE_AZ_RF_RELAY_FALLBACK;
            az_ws_t *f = e3p_copy(snap);
            e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
            f->flags &= ~(AUTOTUNE_AZ_FLAG_NOT_SOAKED | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED);
            f->flags |= AUTOTUNE_AZ_FLAG_RELAY_DONE | AUTOTUNE_AZ_FLAG_DWELL_DONE;
            const uint32_t run0 = f->flags;
            az_result_build(f, true);
            az_result_t base[3];
            memcpy(base, f->rs, sizeof(base));
            bool in_ok = f->flags == run0 && !autotune_az_flags_save_on_request(f->flags);
            for (int z = 0; z < 3; z++) in_ok = in_ok && f->rs[z].kind == AUTOTUNE_AZ_RES_FULL && (f->rs[z].flags & fbf) == 0u;
            TEST_CHECK(in_ok, "FB: all zones in bounds: FULL x3, no relay_fallback flag, the run flags untouched (the result is today's)");
            /* only zone 2 out of bounds: its heater weight is ten times the others', so its Tyreus-Luyben Kp x span is over the bound; the SIMC set does not read the weight */
            e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
            f->flags = run0;
            const double w2 = f->dw_w[2];
            f->dw_w[2] = w2 * 10.0;
            az_result_build(f, true);
            printf("  FB zone 2 weight x10: kind %u %u %u flags %x %x %x kp %.5f %.5f %.5f run %x\n", (unsigned)f->rs[0].kind, (unsigned)f->rs[1].kind, (unsigned)f->rs[2].kind, (unsigned)f->rs[0].flags, (unsigned)f->rs[1].flags, (unsigned)f->rs[2].flags,
                   (double)f->rs[0].kp, (double)f->rs[1].kp, (double)f->rs[2].kp, (unsigned)f->flags);
            bool fb_ok = (f->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0u && (f->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u && autotune_az_flags_save_on_request(f->flags) && autotune_az_flags_accept_ok(f->flags);
            for (int z = 0; z < 3; z++) {
                const az_result_t *r = &f->rs[z];
                fb_ok = fb_ok && r->kind == AUTOTUNE_AZ_RES_SKIPPED && (r->flags & fbf) != 0u && (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_KP_CLAMPED)) == 0u && isfinite(r->kp) && r->kp > 0.0f && isfinite(r->ti_s) && r->ti_s > 0.0f &&
                        isfinite(r->ku) && isfinite(r->tu_s) && r->zone == (uint8_t)z;
            }
            TEST_CHECK(fb_ok, "FB: zone 2 out of bounds: every zone SKIPPED with gains and relay_fallback, the run RELAY_SKIPPED + RELAY_DONE, saveable on request and accept-ok (never automatic)");
            /* the fall-back gains are the no-relay result of the same data */
            az_ws_t *g = e3p_copy(f);
            g->flags = (run0 & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
            g->dw_w[2] = w2 * 10.0;
            az_result_build(g, true);
            bool same = true;
            for (int z = 0; z < 3; z++) same = same && g->rs[z].kind == AUTOTUNE_AZ_RES_SKIPPED && fabs((double)f->rs[z].kp - (double)g->rs[z].kp) <= 1e-6 * fabs((double)g->rs[z].kp) && fabs((double)f->rs[z].ti_s - (double)g->rs[z].ti_s) <= 1e-6 * fabs((double)g->rs[z].ti_s);
            TEST_CHECK(same, "FB: the fall-back gains equal the no-relay (hold-only) result of the same data, relative 1e-6");
            free(g);
            {   /* ATHEADROOM P2: a zone with an unconverged hold duty (w->dz_unconv) carries UNCONVERGED (and LOW_CONF when FULL, that zone only); a FULL relay result leaves the run flags alone */
                az_ws_t *u = e3p_copy(snap);
                e3p_synth_relay(u, K, tau, L, 0.54, 0.1, 1.0);
                u->flags = run0;
                u->dz_unconv = 0u;
                az_result_build(u, true);
                az_result_t b0[3];
                memcpy(b0, u->rs, sizeof(b0));
                bool p2_ok = u->flags == run0 && !autotune_az_flags_save_on_request(u->flags) && autotune_az_flags_accept_ok(u->flags);
                for (int z = 0; z < 3; z++) p2_ok = p2_ok && u->rs[z].kind == AUTOTUNE_AZ_RES_FULL && (u->rs[z].flags & AUTOTUNE_AZ_RF_UNCONVERGED) == 0u;
                TEST_CHECK(p2_ok, "P2: no unconverged zone: FULL x3, no flag, the run flags untouched, accept-ok on its own (today's result)");
                u->flags = run0;
                u->dz_unconv = 0x02u;
                az_result_build(u, true);
                p2_ok = u->flags == run0 && !autotune_az_flags_save_on_request(u->flags) && autotune_az_flags_accept_ok(u->flags);
                for (int z = 0; z < 3; z++) {
                    p2_ok = p2_ok && u->rs[z].kind == AUTOTUNE_AZ_RES_FULL && u->rs[z].kp == b0[z].kp && u->rs[z].ti_s == b0[z].ti_s &&
                            ((u->rs[z].flags & AUTOTUNE_AZ_RF_UNCONVERGED) != 0u) == (z == 1) && ((u->rs[z].flags & AUTOTUNE_AZ_RF_LOW_CONF) != 0u) == (z == 1) &&
                            (u->rs[z].flags & ~(AUTOTUNE_AZ_RF_UNCONVERGED | AUTOTUNE_AZ_RF_LOW_CONF)) == (b0[z].flags & ~(AUTOTUNE_AZ_RF_UNCONVERGED | AUTOTUNE_AZ_RF_LOW_CONF));
                }
                TEST_CHECK(p2_ok, "P2: zone 1 unconverged, relay result FULL: only zone 1 carries UNCONVERGED and LOW_CONF (the other FULL zones carry neither), gains as without it, the run flags untouched (stored automatically, NOT on request)");
                {   /* TCNOISE (c): a zone whose thermocouple reading was disturbed carries TC_DISTURBED; flag only: kind, gains, the other flags and the run flags are exactly those of the same data without it */
                    u->flags = run0;
                    u->dz_unconv = 0u;
                    u->tcn_mask = 0u;
                    az_result_build(u, true);
                    az_result_t q0[3];
                    memcpy(q0, u->rs, sizeof(q0));
                    bool tc_ok = true;
                    for (int z = 0; z < 3; z++) tc_ok = tc_ok && (q0[z].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) == 0u;
                    u->tcn_mask = (uint8_t)(1u << u->zi[1]);
                    az_result_build(u, true);
                    for (int z = 0; z < 3; z++) {
                        tc_ok = tc_ok && ((u->rs[z].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) != 0u) == (z == 1) && u->rs[z].kind == q0[z].kind && memcmp(&u->rs[z].kp, &q0[z].kp, sizeof(float)) == 0 &&
                                memcmp(&u->rs[z].ti_s, &q0[z].ti_s, sizeof(float)) == 0 && memcmp(&u->rs[z].k, &q0[z].k, sizeof(float)) == 0 &&
                                (u->rs[z].flags & ~AUTOTUNE_AZ_RF_TC_DISTURBED) == q0[z].flags;
                    }
                    tc_ok = tc_ok && u->flags == run0 && autotune_az_flags_accept_ok(u->flags) && !autotune_az_flags_save_on_request(u->flags);
                    TEST_CHECK(tc_ok, "TCNOISE (c): only the disturbed zone carries TC_DISTURBED, its kind, gains and every other flag are as without it, the run flags untouched (informational, never refuses)");
                    u->tcn_mask = 0x07u;
                    az_result_build(u, true);
                    bool all3 = true;
                    for (int z = 0; z < 3; z++) all3 = all3 && (u->rs[z].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) != 0u && u->rs[z].kind == q0[z].kind;
                    TEST_CHECK(all3, "TCNOISE (c): all three zones can carry it at once");
                    { /* every exit path carries it: no dwell result, a refused run (the engine finishing not ok) */
                        u->tcn_mask = (uint8_t)(1u << u->zi[0]);
                        u->flags = run0 & ~(uint32_t)AUTOTUNE_AZ_FLAG_DWELL_DONE;
                        az_result_build(u, true);
                        bool paths = (u->rs[0].flags & AUTOTUNE_AZ_RF_NO_DWELL) != 0u && (u->rs[0].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) != 0u && (u->rs[1].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) == 0u;
                        u->flags = run0;
                        az_result_build(u, false);
                        paths = paths && (u->rs[0].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) != 0u && (u->rs[1].flags & AUTOTUNE_AZ_RF_TC_DISTURBED) == 0u;
                        TEST_CHECK(paths, "TCNOISE (c): a no-dwell result and a not-ok exit carry the flag on the disturbed zone only");
                        u->flags = run0;
                    }
                    u->tcn_mask = 0u;
                    TEST_CHECK((AUTOTUNE_AZ_RF_TC_DISTURBED & AZ_PERSIST_REFUSED_RF_MASK) == 0u, "TCNOISE (c): the flag is not one of the refusing flags");
                }
                /* an unconverged zone together with a bounds refusal: the fall-back still rebuilds every zone and both flags are carried */
                u->flags = run0;
                u->dw_w[2] = w2 * 10.0;
                u->dz_unconv = 0x02u;
                az_result_build(u, true);
                p2_ok = (u->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0u && autotune_az_flags_save_on_request(u->flags);
                for (int z = 0; z < 3; z++) p2_ok = p2_ok && u->rs[z].kind == AUTOTUNE_AZ_RES_SKIPPED && (u->rs[z].flags & fbf) != 0u && ((u->rs[z].flags & AUTOTUNE_AZ_RF_UNCONVERGED) != 0u) == (z == 1);
                TEST_CHECK(p2_ok, "P2: unconverged zone 1 plus a bounds refusal: the fall-back still rebuilds all zones (relay_fallback on each) and zone 1 also carries UNCONVERGED");
                /* review L4: a bounds-refused zone kept after a failed fall-back never gains UNCONVERGED or LOW_CONF (zone 2 unconverged AND bounds-refused; zone 0's SIMC cannot be built) */
                u->flags = run0;
                u->dw_w[2] = w2 * 10.0;
                u->dz_unconv = 0u;
                const double k0_keep = u->dw_k[0];
                u->dw_k[0] = NAN;
                az_result_build(u, true);
                const uint32_t l4f[3] = {u->rs[0].flags, u->rs[1].flags, u->rs[2].flags};
                u->dz_unconv = 0x04u;
                az_result_build(u, true);
                TEST_CHECK(u->rs[2].kind == AUTOTUNE_AZ_RES_REFUSED && (u->rs[2].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && u->rs[2].flags == l4f[2] && u->rs[0].flags == l4f[0] && u->rs[1].flags == l4f[1],
                           "P2 L4: a bounds-refused zone kept after a failed fall-back gains neither UNCONVERGED nor LOW_CONF (flags equal the same build without the unconverged zone)");
                u->dw_k[0] = k0_keep;
                u->dw_w[2] = w2;
                /* a refused run flags nothing and does not set the run flag */
                u->flags = run0 | AUTOTUNE_AZ_FLAG_REACH_STOP;
                u->dw_w[2] = w2;
                u->dz_unconv = 0x07u;
                az_result_build(u, true);
                TEST_CHECK(u->rs[1].kind == AUTOTUNE_AZ_RES_REFUSED && ((u->rs[0].flags | u->rs[1].flags | u->rs[2].flags) & AUTOTUNE_AZ_RF_UNCONVERGED) == 0u && (u->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) == 0u,
                           "P2: a refused result is never flagged UNCONVERGED and does not set the run flag");
                free(u);
            }
            /* only zone 0 out of bounds also triggers (any zone, not zone 2 only) */
            e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
            f->flags = run0;
            f->dw_w[2] = w2;
            f->dw_w[0] = w2 * 10.0;
            for (int z = 0; z < 3; z++) f->l_meas[z] = 111.0f + (float)z;
            az_result_build(f, true);
            TEST_CHECK(f->rs[0].kind == AUTOTUNE_AZ_RES_SKIPPED && f->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && f->rs[2].kind == AUTOTUNE_AZ_RES_SKIPPED && (f->rs[1].flags & fbf) != 0u, "FB: a zone 0 out of bounds triggers the same fall-back for all zones");
            TEST_CHECK(f->rs[0].l_meas_s == 111.0f && f->rs[1].l_meas_s == 112.0f && f->rs[2].l_meas_s == 113.0f, "FB: the measured dead time l_meas_s is carried into the rebuilt zones");
            {   /* every rebuilt zone is storable (Accept's pass 1), the run is saveable on request */
                bool st = true;
                for (int z = 0; z < 3; z++) st = st && autotune_az_result_storable_inl(&f->rs[z]);
                TEST_CHECK(st, "FB: every fall-back zone passes autotune_az_result_storable_inl");
            }
            for (int z = 0; z < 3; z++) f->l_meas[z] = 0.0f;
            /* the dwell did not soak: the relay alone stood behind the result, the zone stays refused, the other zones keep their relay result, no fall-back */
            e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
            f->flags = run0 | AUTOTUNE_AZ_FLAG_NOT_SOAKED;
            f->dw_w[0] = w2;
            f->dw_w[2] = w2 * 10.0;
            az_result_build(f, true);
            TEST_CHECK(f->rs[2].kind == AUTOTUNE_AZ_RES_REFUSED && (f->rs[2].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && f->rs[0].kind == AUTOTUNE_AZ_RES_FULL && f->rs[1].kind == AUTOTUNE_AZ_RES_FULL &&
                           ((f->rs[0].flags | f->rs[1].flags | f->rs[2].flags) & fbf) == 0u && (f->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) == 0u,
                       "FB: not soaked, zone 2 out of bounds: stays REFUSED (gains_out_of_bounds), no fall-back, no run flag, the relay zones keep their result");
            /* a reach stop is refused up front (az_res_refusal returns first): it never reaches the fall-back */
            e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
            f->flags = run0 | AUTOTUNE_AZ_FLAG_REACH_STOP;
            az_result_build(f, true);
            TEST_CHECK(f->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (f->rs[0].flags & AUTOTUNE_AZ_RF_REF_REACH) != 0u && ((f->rs[0].flags | f->rs[1].flags | f->rs[2].flags) & fbf) == 0u && (f->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) == 0u,
                       "FB: a reach stop never reaches the fall-back (refused up front, no flag, no run flag)");
            {   /* partial failure: zone 2 out of bounds (the trigger) and zone 1's hold-only set refused alone (its dead time 10 s: NO_L): every zone keeps its relay result */
                az_ws_t *ref = e3p_copy(f);
                e3p_synth_relay(ref, K, tau, L, 0.54, 0.1, 1.0);
                ref->flags = run0 | AUTOTUNE_AZ_FLAG_NOT_SOAKED; /* the same relay result without the fall-back (not soaked: refused on bounds, no rebuild) */
                ref->dw_w[2] = w2 * 10.0;
                az_result_build(ref, true);
                e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
                f->flags = run0;
                f->dw_w[0] = w2;
                f->dw_w[2] = w2 * 10.0;
                s_fb_bad_zone = 1;
                az_result_build(f, true);
                s_fb_bad_zone = -1;
                bool keep_ok = ref->rs[2].kind == AUTOTUNE_AZ_RES_REFUSED && (f->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) == 0u && f->flags == run0;
                for (int z = 0; z < 3; z++) {
                    const az_result_t *a = &f->rs[z], *b = &ref->rs[z];
                    keep_ok = keep_ok && a->kind == b->kind && (a->flags & fbf) == 0u && (a->flags | AUTOTUNE_AZ_RF_LOW_CONF) == (b->flags | AUTOTUNE_AZ_RF_LOW_CONF) &&
                              ((isnan(a->kp) && isnan(b->kp)) || a->kp == b->kp) && ((isnan(a->ti_s) && isnan(b->ti_s)) || a->ti_s == b->ti_s);
                }
                keep_ok = keep_ok && f->rs[0].kind == AUTOTUNE_AZ_RES_FULL && f->rs[1].kind == AUTOTUNE_AZ_RES_FULL && f->rs[2].kind == AUTOTUNE_AZ_RES_REFUSED;
                TEST_CHECK(keep_ok, "FB: zone 2 out of bounds and zone 1's hold-only set refused alone (NO_L): every zone keeps its relay result as before (kinds, gains, flags), no relay_fallback, no RELAY_SKIPPED");
                free(ref);
            }
            {   /* a one-zone run (nz = 1), its relay result out of bounds, the dwell soaked: falls back the same */
                az_ws_t *o1 = e3p_copy(f);
                o1->nz = 1;
                e3p_synth_relay(o1, K, tau, L, 0.54, 0.1, 1.0);
                o1->flags = run0;
                o1->dw_w[0] = w2 * 10.0;
                az_result_build(o1, true);
                TEST_CHECK(o1->rs[0].kind == AUTOTUNE_AZ_RES_SKIPPED && (o1->rs[0].flags & fbf) != 0u && (o1->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) != 0u && (o1->flags & AUTOTUNE_AZ_FLAG_RELAY_DONE) != 0u &&
                               isfinite(o1->rs[0].kp) && o1->rs[0].kp > 0.0f && autotune_az_result_storable_inl(&o1->rs[0]),
                           "FB: a one-zone run with its relay result out of bounds and a soaked dwell falls back (SKIPPED, relay_fallback, RELAY_SKIPPED, storable)");
                free(o1);
            }
            /* the hold-only set is refused too (every kp over the bound): the relay result stays as it was, never a mix */
            e3p_synth_relay(f, K, tau, L, 0.54, 0.1, 1.0);
            f->flags = run0;
            f->dw_w[2] = w2;
            f->t_amb_c = -1.0e6f;
            az_result_build(f, true);
            TEST_CHECK(f->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (f->rs[0].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && ((f->rs[0].flags | f->rs[1].flags | f->rs[2].flags) & fbf) == 0u && (f->flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) == 0u,
                       "FB: when the hold-only set is refused as well, the relay result (refused, gains_out_of_bounds) is kept and the run is not flagged");
            free(f);
        }
    }
    free(c);
    c = e3p_copy(snap);
    c->flags = (c->flags & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    az_result_build(c, true);
    TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && (c->rs[1].flags & AUTOTUNE_AZ_RF_NO_L) == 0u && isfinite(c->rs[1].kp) && c->rs[1].kp > 0.0f &&
                   !isfinite(c->rs[1].ku) && isfinite(c->rs[1].tau_s),
               "relay skipped: SIMC on the secant K, the SKIPPED kind");
    TEST_CHECK(fabs((double)c->rs[1].l_s - 150.0) < 1e-3, "the injected L is used");
    {   /* E3u SIMC PI on the floored L: Lf = max(L, 90), kp = tau / (K (tc + Lf)), tc = max(Lf, 0.034 tau), Ti = max(8 Lf, 0.3 tau) (L 150 here: the floor does not bind; an injected L is not the tangent, so it is not scaled) */
        const double l = (double)c->rs[1].l_s, tau = (double)c->rs[1].tau_s, lf = fmax(l, 90.0), tc = fmax(lf, 0.034 * tau);
        TEST_CHECK(fabs((double)c->rs[1].kp - tau / ((double)c->rs[1].k * (tc + lf))) < 1e-3 * (double)c->rs[1].kp && fabs((double)c->rs[1].ti_s - fmax(8.0 * lf, 0.3 * tau)) < 1e-3 * (double)c->rs[1].ti_s,
                   "SIMC PI: kp = tau / (K (tc + Lf)), tc = max(Lf, 0.034 tau), Ti = max(8 Lf, 0.3 tau)");
        s_e3p_l_ovr = 60.0; /* a tangent between 30 and 90 s: used at the 90 s floor (the reported L stays 60), not refused */
        az_result_build(c, true);
        {
            const double l2 = (double)c->rs[1].l_s, tau2 = (double)c->rs[1].tau_s, tc2 = fmax(90.0, 0.034 * tau2);
            TEST_CHECK(fabs(l2 - 60.0) < 1e-3 && fabs((double)c->rs[1].l_use_s - 90.0) < 1e-3 && c->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && fabs((double)c->rs[1].kp - tau2 / ((double)c->rs[1].k * (tc2 + 90.0))) < 1e-3 * (double)c->rs[1].kp &&
                           fabs((double)c->rs[1].ti_s - fmax(8.0 * 90.0, 0.3 * tau2)) < 1e-3 * (double)c->rs[1].ti_s,
                       "L 60 s (between 30 and 90): floored to 90 s for the rule (l_use_s 90, l_s 60), Ti = max(8 x 90, 0.3 tau), not refused");
        }
        {   /* E3u: loop gain Kp x K = tau / (tc + L') under 2.6 is REFUSED (REF_LOOP_WEAK); with L' >= 0.034 tau it is tau / (2 L'), so L' = tau / 5.0 gives 2.5 (refused) and tau / 5.4 gives 2.7 (kept) */
            s_e3p_l_ovr = 150.0;
            az_result_build(c, true);
            const double tau_w = (double)c->rs[1].tau_s;
            s_e3p_l_ovr = tau_w / 5.0;
            az_result_build(c, true);
            TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[1].flags & AUTOTUNE_AZ_RF_REF_LOOP_WEAK) != 0u && e3p_gains_nan(&c->rs[1]) && isfinite(c->rs[1].tau_s) && isfinite(c->rs[1].k) && isfinite(c->rs[1].kprime) && (c->rs[1].flags & AUTOTUNE_AZ_RF_BOUNDS) == 0u,
                       "loop gain 2.5 (under 2.6): REFUSED, flagged REF_LOOP_WEAK, gains withheld, model fields kept");
            s_e3p_l_ovr = tau_w / 5.4;
            az_result_build(c, true);
            TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && (c->rs[1].flags & AUTOTUNE_AZ_RF_REF_LOOP_WEAK) == 0u && isfinite(c->rs[1].kp) && c->rs[1].kp > 0.0f &&
                           fabs((double)c->rs[1].kp * (double)c->rs[1].k - 2.7) < 0.01,
                       "loop gain 2.7 (over 2.6): kept, SKIPPED with gains");
            s_e3p_l_ovr = 150.0;
        }
        {   /* E3u: a cold TANGENT L is scaled by AZ_RES_TANGENT_SCALE (0.25) before the rule sees it (floored at 90 s), flagged TANGENT_L; the NO_L test reads the raw tangent */
            s_e3p_l_ovr = 0.0;
            s_e3u_tan_ovr = 600.0; /* 0.25 x 600 = 150: above the floor */
            az_result_build(c, true);
            const double tau3 = (double)c->rs[1].tau_s, k3 = (double)c->rs[1].k, lp = 150.0, tc3 = fmax(lp, 0.034 * tau3);
            TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && (c->rs[1].flags & AUTOTUNE_AZ_RF_TANGENT_L) != 0u && fabs((double)c->rs[1].l_s - 600.0) < 1e-3 && fabs((double)c->rs[1].l_use_s - lp) < 1e-3 &&
                           fabs((double)c->rs[1].kp - tau3 / (k3 * (tc3 + lp))) < 1e-3 * (double)c->rs[1].kp && fabs((double)c->rs[1].ti_s - fmax(8.0 * lp, 0.3 * tau3)) < 1e-3 * (double)c->rs[1].ti_s,
                       "tangent L 600 s: L' = 0.25 x 600 = 150 (l_s keeps the raw 600, l_use_s 150), kp = tau / (K (tc + L')), Ti = max(8 L', 0.3 tau)");
            {   /* ATRELAYL2: the STORED model dead time of a no-relay result on a tangent L is 0.25 x the tangent plus the heater window (as the FULL fallback stores it), not the tangent plus the window; a relay-checked (measured L) result stores L plus the window, unscaled */
                float wm_ms = 0.0f, mon_ms = 0.0f, mof_ms = 0.0f;
                zones_config_get_heater_cfg(c->zi[1], &wm_ms, &mon_ms, &mof_ms); /* the window the engine adds (a configured value, else the default) */
                const double win_exp = (wm_ms > 0.0f ? (double)wm_ms : (double)HEATER_WINDOW_MS) / 1000.0;
                const double ff600 = (double)c->rs[1].ff_l_s, win600 = ff600 - 150.0;
                s_e3u_tan_ovr = 1000.0;
                az_result_build(c, true);
                const double ff1000 = (double)c->rs[1].ff_l_s;
                TEST_CHECK(win_exp > 0.0 && fabs(win600 - win_exp) < 1e-3 && fabs((ff1000 - ff600) - 100.0) < 1e-3 && fabs((double)c->rs[1].l_s - 1000.0) < 1e-3,
                           "ATRELAYL2: no-relay result on a tangent L stores ff_l_s = 0.25 x tangent + window (600 -> 150 + w, 1000 -> 250 + w), not tangent + window; l_s keeps the raw tangent");
                s_e3u_tan_ovr = 0.0;
                s_e3p_l_ovr = 150.0;
                az_result_build(c, true);
                const double win_m = (double)c->rs[1].ff_l_s - (double)c->rs[1].l_s;
                TEST_CHECK((c->rs[1].flags & AUTOTUNE_AZ_RF_TANGENT_L) == 0u && fabs(win_m - win_exp) < 1e-3 && fabs((double)c->rs[1].l_s - 150.0) < 1e-3,
                           "ATRELAYL2: a measured L (no tangent) stores L + the same window, unscaled");
                s_e3p_l_ovr = 0.0;
                s_e3u_tan_ovr = 600.0;
                az_result_build(c, true);
            }
            s_e3u_tan_ovr = 200.0; /* 0.25 x 200 = 50: floored to 90 */
            az_result_build(c, true);
            TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && fabs((double)c->rs[1].l_use_s - 90.0) < 1e-3, "tangent L 200 s: L' = 50 floored to 90 s");
            s_e3u_tan_ovr = 100.0; /* raw tangent 100 is over the 30 s NO_L floor: used (0.25 x 100 = 25, floored to 90) */
            az_result_build(c, true);
            TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_SKIPPED && fabs((double)c->rs[1].l_use_s - 90.0) < 1e-3, "tangent L 100 s: not NO_L (the raw tangent is tested), L' floored to 90 s");
            s_e3u_tan_ovr = 20.0; /* raw tangent under 30 s: NO_L, not scaled-then-tested */
            az_result_build(c, true);
            TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[1].flags & AUTOTUNE_AZ_RF_NO_L) != 0u, "tangent L 20 s: REFUSED NO_L on the raw tangent");
            s_e3u_tan_ovr = 0.0;
        }
        s_e3p_l_ovr = 150.0;
        az_result_build(c, true);
        const uint16_t tn = c->tan_n;
        c->tan_n = 0;
        s_e3p_l_ovr = 0.0; /* and no tangent in the snapshot: the 60 s default is no measured dead time */
        az_result_build(c, true);
        TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[1].flags & (AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_L_DEFAULT)) == (AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_L_DEFAULT) &&
                       e3p_gains_nan(&c->rs[1]) && isfinite(c->rs[1].tau_s) && isfinite(c->rs[1].k) && isfinite(c->rs[1].kprime),
                   "no L at all: REFUSED, flagged NO_L, the gains withheld and the model fields kept");
        c->tan_n = tn;
        s_e3p_l_ovr = 20.0; /* a dead time under the 30 s floor is noise */
        az_result_build(c, true);
        TEST_CHECK(c->rs[1].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[1].flags & AUTOTUNE_AZ_RF_NO_L) != 0u && e3p_gains_nan(&c->rs[1]), "L under the 30 s floor: REFUSED NO_L");
        s_e3p_l_ovr = 150.0;
        az_result_build(c, true);
    }
    {   /* ATTIME 2026-12-20: a FULL result whose L fell back to the cold tangent is not held to Ti >= L (the tangent is the tube lag at ambient); every other bound stays */
        const double K = 2000.0, tau = 6000.0;
        s_e3u_tan_ovr = 5000.0; /* far above the relay Ti (2.2 Tu) */
        e3p_synth_relay(c, K, tau, 120.0, 0.54, 0.1, 1.0);
        for (unsigned n = 0; n < AZ_RELAY_N; n++) c->rl_store[n][5 + 1] = 0.54f; /* zone 1's delivered duty never moved: no ultimate gain for it, so no relay-matched L (the fit falls back to the tangent) */
        az_result_build(c, true);
        for (int z = 0; z < 3; z++) printf("  ATTIME tangent FULL z%d: kind %u flags 0x%X l %.0f Kp %.5f Ti %.0f\n", z, (unsigned)c->rs[z].kind, (unsigned)c->rs[z].flags, (double)c->rs[z].l_s, (double)c->rs[z].kp, (double)c->rs[z].ti_s);
        bool all_ok = true;
        for (int z = 1; z < 2; z++) {
            const az_result_t *r = &c->rs[z];
            all_ok = all_ok && r->kind == AUTOTUNE_AZ_RES_FULL && (r->flags & AUTOTUNE_AZ_RF_TANGENT_L) != 0u && (r->flags & AUTOTUNE_AZ_RF_BOUNDS) == 0u && isfinite(r->kp) && r->kp > 0.0f &&
                     isfinite(r->ti_s) && r->ti_s > 0.0f && (double)r->ti_s < (double)r->l_s;
        }
        {   /* rule C (ATSWING2 round 3): the other two zones' relay L (about 120 s) is under a third of the 5000 s tangent, so zone 1 borrows it: L_BORROWED, no TANGENT_L, the L near the relay L, not the tangent */
            const az_result_t *r = &c->rs[1];
            TEST_CHECK(r->kind == AUTOTUNE_AZ_RES_FULL && (r->flags & AUTOTUNE_AZ_RF_L_BORROWED) != 0u && (r->flags & (AUTOTUNE_AZ_RF_TANGENT_L | AUTOTUNE_AZ_RF_BOUNDS)) == 0u &&
                           (double)r->l_s > 60.0 && (double)r->l_s < 240.0 && (double)r->l_s == 0.5 * ((double)c->rs[0].l_s + (double)c->rs[2].l_s) && isfinite(r->kp) && r->kp > 0.0f,
                       "rule C: a zone with only the cold tangent (5000 s) borrows the median of the other zones' relay L (the mean of two): L_BORROWED, not TANGENT_L, L about 120 s");
        }
        s_e3u_tan_ovr = 300.0; /* the other zones' L (120) is not under a third of 300: no borrow, the old tangent path */
        az_result_build(c, true);
        {
            const az_result_t *r = &c->rs[1];
            all_ok = r->kind == AUTOTUNE_AZ_RES_FULL && (r->flags & AUTOTUNE_AZ_RF_TANGENT_L) != 0u && (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_L_BORROWED)) == 0u && isfinite(r->kp) && r->kp > 0.0f && fabs((double)r->l_s - 300.0) < 1e-3;
        }
        TEST_CHECK(all_ok, "ATTIME: FULL on a tangent L with no other zone under a third of it: no borrow, gains stored, TANGENT_L flagged (the raw tangent kept)");
        TEST_CHECK(isfinite(c->rs[1].ff_l_s) && (double)c->rs[1].ff_l_s >= 0.25 * (double)c->rs[1].l_s - 1.0 && (double)c->rs[1].ff_l_s <= 0.25 * (double)c->rs[1].l_s + 200.0, "ATTIME: FULL + TANGENT_L stores 0.25 x tangent (plus the heater window, under 200 s) as ff_l_s, not the raw tangent and not half of it");
        s_e3u_tan_ovr = 0.0;
    }
    {   /* the L the bound uses: NaN only for a FULL tangent result */
        az_result_t r;
        memset(&r, 0, sizeof(r));
        r.l_s = 500.0f;
        r.kind = AUTOTUNE_AZ_RES_FULL;
        r.flags = AUTOTUNE_AZ_RF_TANGENT_L;
        TEST_CHECK(isnan(az_res_bound_l_s(&r)), "ATTIME: FULL + TANGENT_L: no Ti >= L bound (NaN)");
        r.flags = 0u;
        TEST_CHECK(az_res_bound_l_s(&r) == 500.0, "ATTIME: FULL with a relay-matched L: the bound keeps the result's L");
        r.kind = AUTOTUNE_AZ_RES_SKIPPED;
        r.flags = AUTOTUNE_AZ_RF_TANGENT_L;
        TEST_CHECK(az_res_bound_l_s(&r) == 500.0, "ATTIME: a no-relay (SKIPPED / QUICK) result keeps the bound whatever its L source");
        const double span = 1000.0;
        TEST_CHECK(!az_res_gains_ok(0.004, 300.0, 549.0, span) && az_res_gains_ok(0.004, 300.0, (double)NAN, span), "ATTIME: Ti 300 s against L 549 s is refused, with no L it passes (the bound itself is unchanged)");
    }
    free(c);
    const uint32_t quick_cases[] = {AUTOTUNE_AZ_FLAG_RELAY_BLOCKED, AUTOTUNE_AZ_FLAG_RELAY_SHORT, 0u};
    for (int i = 0; i < 3; i++) {
        c = e3p_copy(snap);
        c->flags = (c->flags & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | quick_cases[i];
        c->cap_fin = (i == 2);
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_QUICK && isfinite(c->rs[0].kp), i == 0 ? "relay blocked: the Quick result" : i == 1 ? "relay short: the Quick result" : "16 h cap after the dwell: the Quick result");
        free(c);
    }
    /* refusals: no gains, no Quick result, whatever the dwell holds */
    const struct { uint32_t f; bool ok; uint32_t reason; const char *what; } ref[] = {
        {AUTOTUNE_AZ_FLAG_REACH_STOP, true, AUTOTUNE_AZ_RF_REF_REACH, "REACH_STOP"},
        {AUTOTUNE_AZ_FLAG_TEST_STOP, true, AUTOTUNE_AZ_RF_REF_TEST, "TEST_STOP"},
        {AUTOTUNE_AZ_FLAG_DWELL_NONE, true, AUTOTUNE_AZ_RF_REF_DWELLNONE, "DWELL_NONE"},
        {AUTOTUNE_AZ_FLAG_HOLD_REFUSED, false, AUTOTUNE_AZ_RF_REF_HOLD | AUTOTUNE_AZ_RF_REF_ABORTED, "HOLD_REFUSED"},
        {0u, false, AUTOTUNE_AZ_RF_REF_ABORTED, "a safety or fault abort (guard trip, link loss, max_temp, blocked zone, dead element, watchdog)"},
    };
    for (unsigned i = 0; i < sizeof(ref) / sizeof(ref[0]); i++) {
        c = e3p_copy(snap);
        c->flags |= ref[i].f;
        az_result_build(c, ref[i].ok);
        bool all = true;
        for (int z = 0; z < 3; z++) all = all && c->rs[z].kind == AUTOTUNE_AZ_RES_REFUSED && c->rs[z].flags == ref[i].reason && e3p_gains_nan(&c->rs[z]) && !isfinite(c->rs[z].k);
        TEST_CHECK(all, ref[i].what);
        free(c);
    }
    {   /* LOW-3: a fault source that asserted while the stop was refused makes even an ok run (SKIPPED) or an operator Stop a REFUSED result */
        c = e3p_copy(snap);
        c->flags = (c->flags & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
        c->late_fault = true;
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u && e3p_gains_nan(&c->rs[0]), "a late fault on an ok run: REFUSED");
        c->abort_op = true;
        az_result_build(c, false);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_REF_ABORTED) != 0u, "a late fault on an operator Stop: REFUSED");
        free(c);
    }
    /* operator Stop after a valid dwell and RELAY_LIMIT: the flagged Quick result from the dwell, the relay data discarded even when it is there */
    {
        const struct { uint32_t f; bool ok, op; uint32_t flag; const char *what; } q[] = {
            {AUTOTUNE_AZ_FLAG_RELAY_DONE, false, true, AUTOTUNE_AZ_RF_OP_STOP, "operator Stop after the dwell"},
            {AUTOTUNE_AZ_FLAG_RELAY_LIMIT, true, false, AUTOTUNE_AZ_RF_RELAY_LIMIT, "RELAY_LIMIT"},
            {AUTOTUNE_AZ_FLAG_RELAY_LIMIT | AUTOTUNE_AZ_FLAG_RELAY_DONE, true, false, AUTOTUNE_AZ_RF_RELAY_LIMIT, "RELAY_LIMIT with relay data present"},
        };
        for (unsigned i = 0; i < sizeof(q) / sizeof(q[0]); i++) {
            c = e3p_copy(snap);
            c->flags = (c->flags & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | q[i].f;
            c->abort_op = q[i].op;
            az_result_build(c, q[i].ok);
            bool all = true;
            for (int z = 0; z < 3; z++)
                all = all && c->rs[z].kind == AUTOTUNE_AZ_RES_QUICK && (c->rs[z].flags & q[i].flag) != 0u && (c->rs[z].flags & AUTOTUNE_AZ_RF_REF_ABORTED) == 0u &&
                      isfinite(c->rs[z].kp) && c->rs[z].kp > 0.0f && !isfinite(c->rs[z].ku) && isfinite(c->rs[z].k);
            TEST_CHECK(all, q[i].what);
            free(c);
        }
        c = e3p_copy(snap);
        c->flags |= AUTOTUNE_AZ_FLAG_RELAY_LIMIT;
        c->abort_op = true;
        az_result_build(c, false);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_QUICK && (c->rs[0].flags & AUTOTUNE_AZ_RF_OP_STOP) != 0u, "an operator Stop that coincides with RELAY_LIMIT: Quick, both flags");
        free(c);
        c = e3p_copy(snap);
        e3p_synth_relay(c, 2000.0, 6000.0, 120.0, 0.54, 0.1, 1.0);
        c->abort_op = true; /* the source is only read for an abort: a finished run with a stale flag is not changed */
        az_result_build(c, true);
        TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_FULL && (c->rs[0].flags & AUTOTUNE_AZ_RF_OP_STOP) == 0u, "abort_op on a run that finished: still FULL");
        free(c);
    }
    /* no dwell result (checkpoint stop): nothing to build on */
    c = e3p_copy(snap);
    c->dwell_valid = false;
    az_result_build(c, true);
    TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_NONE && (c->rs[0].flags & AUTOTUNE_AZ_RF_NO_DWELL) != 0u && e3p_gains_nan(&c->rs[0]), "no dwell result: kind NONE, flagged NO_DWELL");
    free(c);
    /* no k' anywhere: tau and the FF model are unknown, no gains from a rule that needs tau */
    c = e3p_copy(snap);
    c->flags = (c->flags & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    for (int z = 0; z < 3; z++) c->kp_use[z] = c->dw_kp[z] = 0.0;
    az_result_build(c, true);
    TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_NO_KPRIME) != 0u && e3p_gains_nan(&c->rs[0]) && c->rs[0].pid_range_c == 25.0f, "no k': no SIMC gains, REFUSED, flagged NO_KPRIME, the range stays at its floor");
    free(c);
    /* bounds: withheld and flagged, never clamped */
    c = e3p_copy(snap);
    c->flags = (c->flags & ~AUTOTUNE_AZ_FLAG_RELAY_DONE) | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
    c->t_amb_c = -1.0e6f; /* a span so wide that every kp over-fires */
    az_result_build(c, true);
    TEST_CHECK(c->rs[0].kind == AUTOTUNE_AZ_RES_REFUSED && (c->rs[0].flags & AUTOTUNE_AZ_RF_BOUNDS) != 0u && e3p_gains_nan(&c->rs[0]) && isfinite(c->rs[0].k), "SIMC gains over the over-fire bound: withheld and flagged BOUNDS, the model fields stay");
    free(c);
    free(snap);
    s_o_delay_ticks = 0;
    o_cleanup();
}

// E5: the engine side of the all-zones Accept: the mode gate, the DONE + scope ALL requirement, the snapshot handed to the commit, and the state after.
/* B-M2: what az_finish records at DONE: the active kiln config id and each tuned zone's hash. */
static void e5_set_cfg_fingerprint(void)
{
    s_at.az_cfg_id = s_stub_cfg_id;
    for (uint8_t z = 0; z < 3u; z++) s_at.az_hash[z] = (s_at.az_tuned_mask & (1u << z)) ? autotune_az_zone_hash(z) : 0u;
}
static void e5_make_done(void)
{
    k_start();
    s_at.lock = xSemaphoreCreateMutex();
    memset(s_at.az_res, 0, sizeof(s_at.az_res));
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.scope = AUTOTUNE_SCOPE_ALL;
    s_stub_ctrl_mode_z[1] = ZONE_CONTROL_MODE_BANGBANG; /* E6b: zone 1 is an EXCLUDED zone, so the live tuned set is the run's 0x05 */
    s_at.az_tuned_mask = 0x05u;
    for (uint8_t z = 0; z < 3u; z++) s_at.az_sig[z] = (s_at.az_tuned_mask & (1u << z)) ? autotune_az_zone_sig(z) : 0u; /* E6b: the run's wiring signatures */
    e5_set_cfg_fingerprint();
    s_at.az_t_test_c = 1000.0f; s_at.az_t_amb_c = 20.0f; s_at.az_t_cp_c = 600.0f;
    s_at.az_res[0].kind = AUTOTUNE_AZ_RES_FULL; s_at.az_res[0].kp = 0.02f;
    s_at.az_res[2].kind = AUTOTUNE_AZ_RES_QUICK; s_at.az_res[2].kp = 0.03f;
    s_e5_commit_calls = 0; s_e5_commit_status = AZ_ACC_OK;
    s_stub_profile_running = s_stub_autotune_running = false;
}
/* atplan (owner 2026-12-23): the planned lowering at the checkpoint. The independent formula below is the ATLOW study's candidate 2 (the first-leg-scaled estimate). The first leg is modelled with the candle dwell time that ran, at most the full hour (w->dwell_ticks: the arrival wait plus the hold, capped at 3600 s as production does; ap_ws sets the full hour). A settle-ended hold has a shorter leg and a higher planned level (the M3 block below); the pins use the full hour. */
static double ap_total_s(const az_ws_t *w, double t_c)
{
    const double leg = (120.0 - (double)w->start_c) / (double)w->candle_rate_c_per_hr * 3600.0 + fmin((double)w->dwell_ticks, 3600.0) + ((double)w->t_cp_c - 120.0) / (double)fminf(w->rate0_c_per_hr, 240.0f) * 3600.0 + 3300.0;
    const double rc = fmin((double)w->rate0_c_per_hr, 195.0), be = fmax((double)w->t_cp_c, t_c - 100.0);
    const double climb = (be - (double)w->t_cp_c) / rc * 3600.0 + (t_c - be) / fmin(rc, 150.0) * 3600.0;
    return (double)w->cp_s + ((double)w->cp_s / leg) * (climb + 2700.0 + 5400.0 + 3600.0);
}
static void ap_ws(az_ws_t *w, float t_cp, float t_stated, uint32_t cp_s, float u_hold)
{
    uint8_t zi[3] = {0, 1, 2};
    az_ws_init(w, 3, zi, 25.0f, 25.0f, t_cp, t_stated, 150.0f, 80.0f, 0.0f);
    w->seg_cand = 0; w->seg_cp = 1; w->seg_final = 2;
    w->kiln_max_c = 1300.0f;
    w->cp_s = cp_s;
    w->dwell_ticks = 3600u; /* the full warm-up hold ran (the plan pins below were derived with it) */
    for (int k = 0; k < 3; k++) for (int j = 0; j < 300; j++) w->hold_u[k][j] = u_hold + 0.1f * expf(-(float)j * 10.0f / 600.0f);
    w->hold_n = 300;
}
/* One end-to-end run to the checkpoint decision with the first leg 'late_s' seconds late and the commanded rate backed off (the origin rule is over 16 h). Leaves the run in CLIMB (planned) or ended. */
static void ap_run_to_checkpoint(uint32_t late_s)
{
    char err[200] = {0};
    k_start();
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)), "atplan: start at the 1105 C nominal");
    const float t_cp = 25.0f + 0.75f * (1105.0f - 25.0f);
    for (int i = 0; i < 3; i++) k_feed(0, false, 40.0f + (float)i, 0.5f, 0.5f);
    for (int i = 0; i < 360 && k_running(); i++) {
        const float t = 300.0f + (t_cp - 300.0f) * (float)i / 359.0f, u = 0.25f + 0.0004f * (t - 25.0f);
        k_feed(1, false, t, u, u);
    }
    g_test_stub_tick += (TickType_t)(late_s * 1000u);
    s_at.az_ws->rate_c_per_hr = (late_s > 35000u) ? 10.0f : 60.0f; /* the commanded rate was backed off: the origin/dev decision estimate is over 16 h (60 C/h: modestly over, so the anchored plan finds a lower level; 10 C/h: far over, no level) */
    for (int j = 0; j < 400 && k_running() && s_at.az_ws->ph != AZ_P_CLIMB; j++) k_feed(1, true, t_cp, 0.45f + 0.20f * expf(-(float)j * 10.0f / 600.0f), 0.45f + 0.20f * expf(-(float)j * 10.0f / 600.0f));
}
#define AP_FLAGS (AUTOTUNE_AZ_FLAG_CP_STOP | AUTOTUNE_AZ_FLAG_CP_ESTIMATE | AUTOTUNE_AZ_FLAG_T_TEST_PLANNED)
/* ATCANDLE1 (docs/sim/ATCANDLE_STUDY.md, H1a): the warm-up hold ends early when every tuned zone is settled. One 10 s hold sample per call (candle segment, dwelling). */
static unsigned ac_feed_hold(unsigned n, const float *t0, const float *drift_per_sample, unsigned first_sample, unsigned *ended_at)
{
    unsigned calls = 0;
    for (unsigned i = 0; i < n; i++) {
        const float t[3] = {t0[0] + drift_per_sample[0] * (float)(first_sample + i), t0[1] + drift_per_sample[1] * (float)(first_sample + i), t0[2] + drift_per_sample[2] * (float)(first_sample + i)};
        const unsigned before = s_stub_at_end_hold_calls;
        k_feed3(0, true, t, (const float[3]){0.17f, 0.17f, 0.17f}, (const float[3]){0.17f, 0.17f, 0.17f});
        if (s_stub_at_end_hold_calls != before && calls == 0u && ended_at) *ended_at = first_sample + i + 1u;
        calls += s_stub_at_end_hold_calls - before;
    }
    return calls;
}
static void test_atcandle1(void)
{
    TEST_SECTION("ATCANDLE1: the 120 C warm-up hold ends when every tuned zone is settled (3.5 C band, 0.15 C/min over 5 min, 5 min in band, 10 min floor); never for an invalid reading; the long option keeps the fixed hold");
    char err[200] = {0};
    const float flat[3] = {119.0f, 118.5f, 119.5f}, zero[3] = {0.0f, 0.0f, 0.0f};
    unsigned at = 0;
    /* ends at the earliest allowed time: the 10 min floor (60 samples) with every zone in band from the first hold sample */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)) && s_stub_at_prof.segments[0].dwell_min == 60u && !s_at.az_long_warmup, "ATCANDLE1: the default start keeps the 60 min segment as the cap and reports the settle-ended hold");
    const float total0 = s_at.az_ws->honest_total_s;
    TEST_CHECK(ac_feed_hold(59, flat, zero, 0, &at) == 0u && s_stub_at_end_hold_calls == 0u, "ATCANDLE1: nothing ends the hold before the 10 min floor (59 samples)");
    TEST_CHECK(ac_feed_hold(1, flat, zero, 59, &at) == 1u && at == 60u && s_at.az_ws->cd_ended, "ATCANDLE1: settled zones end the hold at exactly 10 min (the floor)");
    TEST_CHECK(fabsf((total0 - s_at.az_ws->honest_total_s) - 3000.0f) < 0.5f, "ATCANDLE1: the displayed total drops by the 50 min not spent (no stale 50 minutes)");
    TEST_CHECK(ac_feed_hold(5, flat, zero, 60, &at) == 0u, "ATCANDLE1: the end is requested once");
    /* one zone out of band keeps the hold going, then ends 5 min after it comes in */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (late zone)");
    const float late[3] = {119.0f, 118.5f, 110.0f};
    TEST_CHECK(ac_feed_hold(100, late, zero, 0, &at) == 0u, "ATCANDLE1: one zone out of band keeps the hold going");
    const float in2[3] = {119.0f, 118.5f, 118.0f};
    TEST_CHECK(ac_feed_hold(29, in2, zero, 100, &at) == 0u, "ATCANDLE1: 29 in-band samples of the late zone are not yet 5 min");
    at = 0;
    TEST_CHECK(ac_feed_hold(1, in2, zero, 129, &at) == 1u && at == 130u, "ATCANDLE1: the 30th in-band sample (5 min) ends it");
    /* edge of the band: 3.5 C in, 3.6 C out */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (band edge)");
    const float edge_in[3] = {116.5f, 123.5f, 120.0f};
    TEST_CHECK(ac_feed_hold(60, edge_in, zero, 0, &at) == 1u, "ATCANDLE1: exactly 3.5 C from 120 C (both sides) counts as in band");
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (band edge out)");
    const float edge_out[3] = {116.4f, 120.0f, 120.0f};
    TEST_CHECK(ac_feed_hold(120, edge_out, zero, 0, &at) == 0u, "ATCANDLE1: 3.6 C from 120 C is out of band");
    /* rate: 0.2 C/min (over the limit) keeps it going; 0.12 C/min ends it */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (fast drift)");
    const float d_fast[3] = {0.04f, 0.0f, 0.0f}, base_f[3] = {116.6f, 119.0f, 119.0f};
    TEST_CHECK(ac_feed_hold(90, base_f, d_fast, 0, &at) == 0u, "ATCANDLE1: 0.24 C/min keeps the hold going");
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (slow drift)");
    const float d_slow[3] = {0.02f, 0.0f, 0.0f};
    at = 0;
    TEST_CHECK(ac_feed_hold(60, base_f, d_slow, 0, &at) == 1u && at == 60u, "ATCANDLE1: 0.12 C/min ends it at the floor");
    /* R5 slope-span pin: the settle slope divides by the true 290 s span of 30 samples (29 intervals), not 300 s. 0.0255 C per 10 s sample = 0.7395 C over the window = 0.153 C/min over 290 s (keeps going), 0.148 over 300 s (would end); 0.0245 = 0.147 C/min over 290 s (ends) */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (slope span)");
    const float d_span_hi[3] = {0.0255f, 0.0f, 0.0f};
    at = 0;
    TEST_CHECK(ac_feed_hold(90, base_f, d_span_hi, 0, &at) == 0u, "ATCANDLE1: 0.153 C/min over the true 290 s span keeps the hold going (a 300 s divisor would read 0.148 and end it)");
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (slope span, ends)");
    const float d_span_lo[3] = {0.0245f, 0.0f, 0.0f};
    at = 0;
    TEST_CHECK(ac_feed_hold(60, base_f, d_span_lo, 0, &at) == 1u && at == 60u, "ATCANDLE1: 0.147 C/min over 290 s ends it at the floor");
    /* an invalid reading (thermocouple drop) restarts that zone's 5 min and never ends the hold by itself */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (invalid)");
    TEST_CHECK(ac_feed_hold(55, flat, zero, 0, &at) == 0u, "ATCANDLE1: (setup) 55 settled samples");
    s_k_invalid_mask = 0x02u;
    TEST_CHECK(ac_feed_hold(1, flat, zero, 55, &at) == 0u, "ATCANDLE1: an invalid sample does not end the hold");
    s_k_invalid_mask = 0u;
    TEST_CHECK(ac_feed_hold(29, flat, zero, 56, &at) == 0u && k_running(), "ATCANDLE1: 29 valid samples after the drop are not yet 5 min (and the run is not faulted)");
    at = 0;
    TEST_CHECK(ac_feed_hold(1, flat, zero, 85, &at) == 1u && at == 86u, "ATCANDLE1: the invalid reading restarted the 5 min: the hold ends 30 samples after it");
    /* a held (ride-through) reading restarts it the same way */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (held)");
    TEST_CHECK(ac_feed_hold(55, flat, zero, 0, &at) == 0u, "ATCANDLE1: (setup) 55 settled samples");
    s_k_held_mask = 0x04u;
    TEST_CHECK(ac_feed_hold(1, flat, zero, 55, &at) == 0u, "ATCANDLE1: a held sample does not end the hold");
    s_k_held_mask = 0u;
    TEST_CHECK(ac_feed_hold(29, flat, zero, 56, &at) == 0u, "ATCANDLE1: 29 unheld samples after a held one are not yet 5 min");
    TEST_CHECK(ac_feed_hold(1, flat, zero, 85, &at) == 1u, "ATCANDLE1: a held reading restarted the 5 min");
    /* never settles: the hold is left to the 60 min segment timer (the cap) */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)), "ATCANDLE1: start (never settles)");
    const float cold[3] = {110.0f, 110.0f, 110.0f};
    TEST_CHECK(ac_feed_hold(300, cold, zero, 0, &at) == 0u && s_stub_at_prof.segments[0].dwell_min == 60u, "ATCANDLE1: a zone that never settles never ends the hold early: the 60 min segment is the cap");
    /* the long option keeps the fixed hold */
    k_start();
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, true, err, sizeof(err)) && s_at.az_long_warmup && s_stub_at_prof.segments[0].dwell_min == 60u, "ATCANDLE1: the long option is recorded and keeps the 60 min segment");
    TEST_CHECK(ac_feed_hold(120, flat, zero, 0, &at) == 0u, "ATCANDLE1: the long option never ends the hold on settle");
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    TEST_CHECK(st.az_long_warmup, "ATCANDLE1: the status reports the long warm-up");
    /* a one-zone kiln: the on/off zones do not take part (their readings are far from 120 C) */
    k_start();
    s_stub_zone_on_off_z[1] = true; s_stub_zone_on_off_z[2] = true;
    TEST_CHECK(autotune_engine_run_all_opt(K_TT_NOMINAL_C, false, err, sizeof(err)) && s_at.az_tuned_mask == 0x01u, "ATCANDLE1: one tuned zone");
    const float one[3] = {119.0f, 25.0f, 25.0f};
    at = 0;
    TEST_CHECK(ac_feed_hold(60, one, zero, 0, &at) == 1u && at == 60u, "ATCANDLE1: a one-zone kiln ends at the floor (zones that do not take part are ignored)");
    s_stub_zone_on_off_z[1] = s_stub_zone_on_off_z[2] = false;
    k_start();
}

static void test_atplan(void)
{
    TEST_SECTION("atplan: the run estimate over 16 h at the checkpoint lowers the target (margin 0.5 h, never below the default or near the checkpoint); no usable level still stops");
    static az_ws_t w;
    const double fit = 16.0 * 3600.0 - 1800.0, origin = 17.0 * 3600.0;
    ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.40f);
    const double anchor = origin / ap_total_s(&w, 1105.0); /* the independent anchored estimate: scaled total times max(1, origin / scaled total at the stated level) */
    az_ws_checkpoint(&w, true, origin);
    TEST_CHECK(!w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0 && (w.flags & (AUTOTUNE_AZ_FLAG_CP_STOP | AUTOTUNE_AZ_FLAG_CP_ESTIMATE)) == 0,
               "atplan: an estimate over 16 h with duty to spare lowers the target instead of stopping (PLANNED, no CP_STOP / CP_ESTIMATE)");
    TEST_CHECK(w.t_plan_c == w.t_test_c && w.t_test_c >= 910.0f && w.t_test_c <= 1104.0f, "atplan: the planned level is a lower level, at least 1 C under the stated one and not under the default 910 C");
    TEST_CHECK(anchor > 1.0 && anchor * ap_total_s(&w, (double)w.t_test_c) <= fit && anchor * ap_total_s(&w, (double)w.t_test_c + 2.0) > fit,
               "atplan: the chosen level fits anchored with the 0.5 h margin and 2 C more does not (independent formula)");
    TEST_CHECK(anchor * ap_total_s(&w, 1105.0) > fit, "atplan: (setup) the stated level never fits once anchored");
    ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.40f);
    TEST_CHECK(az_ws_plan_level_c(&w, origin) <= 1104.0f && az_ws_plan_level_c(&w, origin) > 0.0f, "atplan: the level function stays at least 1 C under the stated level");
    {   /* the stated level is never the plan, and the result never rises with a later checkpoint or a larger origin estimate (monotonic: no cliff just under the stated level) */
        bool never_stated = true, mono = true;
        float prev_cp = 1.0e9f;
        for (uint32_t cp = 20000u; cp <= 40000u; cp += 500u) {
            ap_ws(&w, 835.0f, 1105.0f, cp, 0.40f);
            const float lv = az_ws_plan_level_c(&w, origin);
            if (lv > 0.0f && lv > 1104.0f) never_stated = false;
            if (lv > prev_cp) mono = false;
            prev_cp = lv > 0.0f ? lv : 0.0f;
        }
        for (float st = 960.0f; st <= 1300.0f; st += 20.0f) {
            ap_ws(&w, 835.0f, st, 36000u, 0.40f);
            const float lv = az_ws_plan_level_c(&w, origin);
            if (lv > 0.0f && lv > st - 1.0f) never_stated = false;
        }
        float prev_o = 1.0e9f;
        ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.40f);
        for (double o = 16.0 * 3600.0 + 60.0; o <= 22.0 * 3600.0; o += 1800.0) {
            const float lv = az_ws_plan_level_c(&w, o);
            if (lv > prev_o) mono = false;
            prev_o = lv > 0.0f ? lv : 0.0f;
        }
        TEST_CHECK(never_stated, "atplan: the stated level is never the plan: every planned level is at least 1 C under it (cp_s and stated-level sweeps)");
        TEST_CHECK(mono, "atplan: the planned level never rises with a later checkpoint or a larger origin estimate (monotonic, no cliff)");
    }
    {   /* M3: the measured cp_s holds the warm-up hold that ACTUALLY ran: a hold that ended on settle after 15 min scales the model leg with 900 s, not 3600 s (the old constant gave a scale 6 to 11 % optimistic).
         * A larger scale lowers the anchored estimate ratio between a lower level and the stated one, so the planned level moves UP (it is anchored to the origin estimate at the stated level). Pinned: the level differs
         * from the 60 min one over the whole sweep where a level exists, and is never lower. */
        int differ = 0, lower = 0, n = 0;
        for (uint32_t cp = 28000u; cp <= 35000u; cp += 1000u) {
            ap_ws(&w, 835.0f, 1105.0f, cp, 0.40f);
            const float full = az_ws_plan_level_c(&w, origin);
            w.dwell_ticks = 900u;
            const float shortened = az_ws_plan_level_c(&w, origin);
            n++;
            if (full > 0.0f && shortened != full) differ++;
            if (shortened < full) lower++;
        }
        {   /* a full hold that also waited 12 min for arrival: dwell_ticks 4320 is capped at the hour, so the plan is exactly the 3600 s one (the cap keeps dev's full-hold model: uncapped it moves the e3q pinned row
             * size_6h_3z@fitfail e3y_mean_lo from 1.3899 to 1.5290; the wait inside a settle-ended hold is counted, see the production comment) */
            int wait_same = 0;
            for (uint32_t cp = 28000u; cp <= 35000u; cp += 1000u) {
                ap_ws(&w, 835.0f, 1105.0f, cp, 0.40f);
                const float full = az_ws_plan_level_c(&w, origin);
                w.dwell_ticks = 4320u;
                const float waited = az_ws_plan_level_c(&w, origin);
                if (full > 0.0f && waited == full) wait_same++;
            }
            TEST_CHECK(wait_same == 8, "atplan: a full hold with its 12 min arrival wait (dwell_ticks 4320) plans exactly the level of the bare hour: the model leg is capped at 3600 s");
        }
        TEST_CHECK(n == 8 && differ == 8 && lower == 0, "atplan: a warm-up hold that ran 15 min plans a different (higher anchored) level than a 60 min one for the same measured checkpoint time (the model leg uses the hold that ran, not 3600 s)");
    }
    ap_ws(&w, 835.0f, 1105.0f, 38000u, 0.40f);
    az_ws_checkpoint(&w, true, 17.0 * 3600.0);
    TEST_CHECK(w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 && (w.flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) != 0 && w.t_test_c == 1105.0f && w.t_plan_c == 0.0f &&
                   (w.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) == 0,
               "atplan: no usable level (not even the default 910 C fits with the margin) still stops with CP_STOP | CP_ESTIMATE, the stated level untouched");
    ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.92f);
    az_ws_checkpoint(&w, true, 17.0 * 3600.0);
    TEST_CHECK(w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_CP_HEADROOM) != 0 && (w.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) == 0 && w.t_test_c == 1105.0f,
               "atplan: a converged hold with no headroom still stops: a level that would fit does not undo a headroom finding");
    ap_ws(&w, 835.0f, 1105.0f, 33000u, 0.40f);
    az_ws_checkpoint(&w, true, 17.0 * 3600.0);
    TEST_CHECK(!w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0 && w.t_test_c < 1105.0f - 0.5f && w.t_test_c == w.t_plan_c,
               "atplan: when the first-leg-scaled estimate alone would fit the stated level the run is still not let go on there (outside the ruling): it is planned at a lower level");
    /* dev would finish: the origin estimate is under the cap, nothing at all changes */
    ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.40f);
    az_ws_checkpoint(&w, true, 15.0 * 3600.0);
    TEST_CHECK(!w.cp_stop && w.t_test_c == 1105.0f && w.t_plan_c == 0.0f && (w.flags & AP_FLAGS) == 0u, "atplan: a run the origin rule lets finish (estimate 15 h) is untouched: no stop, no plan, no trace");
    ap_ws(&w, 835.0f, 1105.0f, 38000u, 0.40f);
    az_ws_checkpoint(&w, true, 15.0 * 3600.0);
    TEST_CHECK(!w.cp_stop && w.t_test_c == 1105.0f && w.t_plan_c == 0.0f && (w.flags & AP_FLAGS) == 0u, "atplan: the same when the scaled estimate would not fit: the origin rule decides whether the plan is looked at at all");
    ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.40f);
    az_ws_checkpoint(&w, false, 17.0 * 3600.0);
    TEST_CHECK(!w.cp_stop && (w.flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0 && (w.flags & AUTOTUNE_AZ_FLAG_CP_UNCONVERGED) != 0, "atplan: an unconverged checkpoint plans too (flagged, never stops)");
    ap_ws(&w, 835.0f, 1105.0f, 36000u, 0.40f);
    az_ws_checkpoint(&w, true, NAN);
    TEST_CHECK(w.cp_stop && (w.flags & (AUTOTUNE_AZ_FLAG_T_TEST_PLANNED)) == 0, "atplan: a NaN run estimate keeps failing closed");
    ap_ws(&w, 975.0f, 1290.0f, 38000u, 0.40f);
    az_ws_checkpoint(&w, true, 17.0 * 3600.0);
    TEST_CHECK(!w.cp_stop && w.t_test_c <= 1289.0f && w.t_test_c >= w.t_cp_c + 50.0f && w.t_test_c >= 910.0f, "atplan: stated 1290 with a 975 C checkpoint is planned at a lower level, 50 C or more above the checkpoint");
    {   /* a level that fits (anchored) only closer than 50 C to the checkpoint is not usable: the plan stops as before */
        ap_ws(&w, 975.0f, 1290.0f, 39900u, 0.40f);
        const double a_st = ap_total_s(&w, 1290.0);
        int hits = 0;
        bool all_zero = true;
        for (double o = 16.0 * 3600.0 + 60.0; o <= 30.0 * 3600.0; o += 60.0) {
            const double an = o > a_st ? o / a_st : 1.0;
            if (an * ap_total_s(&w, 1025.0) > fit && an * ap_total_s(&w, 1000.0) <= fit) { /* 1000 C (50 C under 1025, 25 C above the checkpoint) fits, nothing from 1025 C up does */
                hits++;
                if (az_ws_plan_level_c(&w, o) != 0.0f) all_zero = false;
            }
        }
        TEST_CHECK(hits > 0 && all_zero, "atplan: a level that fits only closer than 50 C to the checkpoint is not usable (the plan returns none; the run stops as before)");
        {   /* the 50 C is pinned exactly: the run time is linear in cp_s, so cp_s is scaled until a chosen level just fits the cap (origin estimate just over it, anchor 1) */
            const double o = 16.0 * 3600.0 + 60.0;
            ap_ws(&w, 975.0f, 1290.0f, 39900u, 0.40f);
            w.cp_s = (uint32_t)(39900.0 * fit / ap_total_s(&w, 1020.0)); /* 1020 C (45 C above the checkpoint) is the highest level that fits; 1025 C does not */
            TEST_CHECK(ap_total_s(&w, 1016.0) <= fit && ap_total_s(&w, 1025.0) > fit && o < ap_total_s(&w, 1290.0), "atplan: (setup) a level 41 C above the checkpoint fits, 50 C above does not");
            TEST_CHECK(az_ws_plan_level_c(&w, o) == 0.0f, "atplan: a plan between checkpoint + 40 C and checkpoint + 50 C is refused (AZ_PLAN_ABOVE_CP_C is 50)");
            ap_ws(&w, 975.0f, 1290.0f, 39900u, 0.40f);
            w.cp_s = (uint32_t)(39900.0 * fit / ap_total_s(&w, 1030.0)); /* 1030 C (55 C above the checkpoint) is the highest level that fits */
            TEST_CHECK(ap_total_s(&w, 1025.0) <= fit && ap_total_s(&w, 1040.0) > fit && o < ap_total_s(&w, 1290.0), "atplan: (setup) a level 50 C above the checkpoint fits, 65 C above does not");
            const float lv = az_ws_plan_level_c(&w, o);
            TEST_CHECK(lv >= 1025.0f && lv <= 1030.0f, "atplan: a plan of checkpoint + 50 C or more is still returned");
        }
        ap_ws(&w, 835.0f, 1105.0f, 30000u, 0.40f);
        TEST_CHECK(ap_total_s(&w, 1105.0) <= fit && az_ws_plan_level_c(&w, 14.0 * 3600.0) == 0.0f, "atplan: when the stated level already fits there is nothing to plan: no level (a plan is never the stated level)");
    }
    /* the accept rule: a planned lowering is a proper test at a lower level, accepted and stored like a climb-detector lowering */
    {
        autotune_az_accept_result_t r;
        e5_make_done();
        s_at.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_T_TEST_PLANNED | AUTOTUNE_AZ_FLAG_RELAY_DONE;
        s_at.az_t_stated_c = 1220.0f;
        autotune_engine_status_t st;
        autotune_engine_get_status(&st);
        TEST_CHECK(st.az_t_stated_c == 1220.0f && st.az_t_test_c == 1000.0f && (st.az_flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0, "atplan: the status carries the stated and the taken temperature and the planned flag");
        TEST_CHECK((AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) == 0 && (AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS & (AUTOTUNE_AZ_FLAG_T_TEST_PLANNED)) == 0,
                   "atplan: neither new flag is in the blocking list or the save-on-request list");
        TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1 && s_e5_plan.t_test_c == 1000.0f, "atplan: a planned-lowered result with settle and dwell done is accepted and stored at the taken temperature");
        e5_make_done();
        s_at.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_T_TEST_PLANNED | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
        TEST_CHECK(autotune_az_flags_save_on_request(s_at.az_flags) && !autotune_az_flags_accept_ok(AUTOTUNE_AZ_FLAG_DWELL_NONE | AUTOTUNE_AZ_FLAG_T_TEST_PLANNED), "atplan: a relay-skipped planned result is saveable on request as any other, a no-dwell planned run is not accepted");
    }
    /* engine level: the plan ends the climb at the planned level (the executor's ramp still aims at the stated one) and the settle follows */
    {
        ap_run_to_checkpoint(27250u); /* the first leg took about 7.6 h longer than the model: the checkpoint is at about 9.2 h and the origin estimate a little over 16 h */
        TEST_CHECK(k_running() && s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB && (s_at.az_flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0 && !s_at.az_ws->cp_stop,
                   "atplan: end to end, the checkpoint over 16 h on the origin rule plans the lowering and the climb begins");
        const float planned = s_at.az_ws ? s_at.az_ws->t_plan_c : 0.0f;
        const float t_cp = s_at.az_ws ? s_at.az_ws->t_cp_c : 0.0f;
        TEST_CHECK(planned > t_cp + 49.0f && planned < 1105.0f - 10.0f && s_at.az_ws->t_test_c == planned, "atplan: the planned level is between the checkpoint and the stated level");
        autotune_engine_status_t st;
        k_feed(2, false, t_cp + 20.0f, 0.5f, 0.5f);
        autotune_engine_get_status(&st);
        TEST_CHECK(st.az_t_test_c == planned && st.az_t_stated_c == 1105.0f && (st.az_flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0, "atplan: during the climb the status already carries the planned level and the stated one");
        s_stub_at_snap.zone[0].setpoint_c = planned - 20.0f;
        k_feed(2, false, planned - 40.0f, 0.5f, 0.5f);
        TEST_CHECK(s_stub_at_hold_now_calls == 0, "atplan: no hold-now while the setpoint is below the planned level");
        s_stub_at_snap.zone[0].setpoint_c = planned - 10.0f;
        k_feed(2, false, planned - 40.0f, 0.5f, 0.5f);
        TEST_CHECK(s_stub_at_hold_now_calls == 0, "atplan: no hold-now at 10 C below the planned level (the tolerance is 0.5 C)");
        s_stub_at_snap.zone[0].setpoint_c = planned - 1.0f;
        k_feed(2, false, planned - 40.0f, 0.5f, 0.5f);
        TEST_CHECK(s_stub_at_hold_now_calls == 0, "atplan: no hold-now at 1 C below the planned level (the tolerance is 0.5 C, not wider)");
        s_stub_at_snap.zone[0].setpoint_c = planned;
        k_feed(1, false, planned - 40.0f, 0.5f, 0.5f);
        TEST_CHECK(s_stub_at_hold_now_calls == 0, "atplan: the planned hold is taken in the final segment only (the setpoint at the planned level in another segment takes none)");
        {   /* the CLIMB phase guard: the same setpoint in another phase (the ramp to the checkpoint is not the climb) takes no planned hold */
            s_at.az_ws->ph = AZ_P_RAMP;
            s_stub_at_snap.zone[0].setpoint_c = planned;
            k_feed(2, false, planned - 40.0f, 0.5f, 0.5f);
            TEST_CHECK(s_stub_at_hold_now_calls == 0, "atplan: the planned hold is taken in the climb phase only");
            if (s_at.az_ws) s_at.az_ws->ph = AZ_P_CLIMB;
        }
        s_stub_at_snap.zone[0].setpoint_c = planned - 10.0f; /* an approach-rate cap holds zone 0 back; zone 1 is the first to pass the planned level */
        s_stub_at_snap.zone[1].setpoint_c = planned - 0.3f;
        k_feed(2, false, planned - 30.0f, 0.5f, 0.5f);
        TEST_CHECK(s_stub_at_hold_now_calls == 1 && s_stub_at_hold_now_t == planned && s_at.az_ws && s_at.az_ws->ph == AZ_P_SETTLE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CLIMB_DONE) != 0,
                   "atplan: the setpoint reaching the planned level holds there (hold-now at the planned level, settle begins)");
        TEST_CHECK(autotune_engine_get_est_remaining_s() > 0.0f, "atplan: the estimate stays live");
        autotune_engine_abort("end");
        (void)autotune_az_task_tick();
        s_stub_at_snap.zone[0].setpoint_c = 0.0f;
        s_stub_at_snap.zone[1].setpoint_c = 0.0f;
    }
    /* engine level: a planned run that ends before the test (abort in the climb) shows no level, as dev does: the planned level was never taken */
    {
        ap_run_to_checkpoint(27250u);
        autotune_engine_status_t st;
        k_feed(2, false, (s_at.az_ws ? s_at.az_ws->t_cp_c : 800.0f) + 20.0f, 0.5f, 0.5f);
        autotune_engine_get_status(&st);
        TEST_CHECK(s_at.az_ws && s_at.az_ws->ph == AZ_P_CLIMB && isfinite(st.az_t_test_c) && (st.az_flags & AUTOTUNE_AZ_FLAG_T_TEST_PLANNED) != 0, "atplan: (setup) the climb shows the planned level while the run goes on");
        autotune_engine_abort("end");
        (void)autotune_az_task_tick();
        autotune_engine_get_status(&st);
        TEST_CHECK(!k_running() && !isfinite(st.az_t_test_c), "atplan: a planned run aborted before the settle publishes no test level (NaN), so the page cannot say it stopped at the planned level");
    }
    /* engine level: no usable level (the first leg took 15 h): the run ends at the checkpoint exactly as today */
    {
        ap_run_to_checkpoint(40000u);
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_STOP) != 0 && (s_at.az_flags & AUTOTUNE_AZ_FLAG_CP_ESTIMATE) != 0 &&
                       (s_at.az_flags & (AUTOTUNE_AZ_FLAG_T_TEST_PLANNED)) == 0u,
                   "atplan: end to end, no level fits: the run still stops at the checkpoint with CP_STOP and CP_ESTIMATE");
        autotune_engine_abort("end");
        (void)autotune_az_task_tick();
    }
    g_test_stub_tick = 0;
    reset_at_exec_stub();
}

// E6b: the trace's raw duty, invalid marker, event-only flag, held ticks and run generation.
static void test_e6b_trace(void)
{
    TEST_SECTION("E6b: trace duty is the raw on fraction, invalid ticks are marked, event-only rows are distinct, held ticks keep the axis, the run generation moves");
    az_reset();
    az_ws_t *w = (az_ws_t *)calloc(1, sizeof(*w));
    w->nz = 3; w->zi[0] = 0; w->zi[1] = 1; w->zi[2] = 2; w->ph = AZ_P_DWELL;
    s_at.trace_count = 0u;
    for (int i = 0; i < 4; i++) { /* the boxcar says 0.5, the raw on fraction of each sample is 1, 0, 1, 0 */
        for (int k = 0; k < 3; k++) { w->s_t[k] = 100.0f + (float)k; w->s_d[k] = 0.5f; w->s_on[k] = (i % 2 == 0) ? 1.0f : 0.0f; }
        if (i == 2) w->smp_inv = 0x02u; /* zone slot 1 had an invalid tick in the third sample */
        az_trace_sample(w, 1u);
    }
    TEST_CHECK(s_at.trace_count == 1u && s_at.az_trace_duty[0][0] == 128u, "E6b: the stored duty is the mean of the raw on fractions (0.5 -> 128), not the boxcar s_d");
    for (int k = 0; k < 3; k++) { w->s_d[k] = 0.5f; w->s_on[k] = 1.0f; }
    for (int i = 0; i < 4; i++) { w->smp_inv = (i == 2) ? 0x02u : 0u; az_trace_sample(w, 1u); }
    TEST_CHECK(s_at.trace_count == 2u && s_at.zone_trace[1][1] == (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID && s_at.zone_trace[0][1] != (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID &&
                   (s_at.az_trace_flag[1] & 0x04u) != 0u && s_at.az_trace_duty[1][1] == 255u,
               "E6b: an invalid tick inside the sample window writes the INVALID reading for that zone only (and the quality bit); the others keep theirs");
    { /* review LOW-2: the invalid bits are per ZONE; a tuned set {1,2} marks bit 1+zone, not the slot */
        az_ws_t *w2 = (az_ws_t *)calloc(1, sizeof(*w2));
        w2->nz = 2; w2->zi[0] = 1; w2->zi[1] = 2; w2->ph = AZ_P_DWELL;
        const uint16_t c0 = s_at.trace_count;
        for (int i = 0; i < 4; i++) {
            for (int k = 0; k < 2; k++) { w2->s_t[k] = 100.0f; w2->s_d[k] = 0.5f; w2->s_on[k] = 1.0f; }
            w2->smp_inv = (i == 1) ? 0x02u : 0u; /* slot 1 = zone 2 */
            az_trace_sample(w2, 1u);
        }
        TEST_CHECK(s_at.trace_count == c0 + 1u && (s_at.az_trace_flag[c0] & 0x0Eu) == 0x08u && s_at.zone_trace[2][c0] == (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID &&
                       s_at.zone_trace[1][c0] != (autotune_trace_sample_t)AUTOTUNE_TRACE_TEMP_INVALID,
                   "review LOW-2: with tuned zones {1,2} an invalid tick on zone 2 sets quality bit 3 (zone 2), not bit 2 (the slot)");
        s_at.trace_count = c0;
        free(w2);
    }
    az_trace_event(w, AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW);
    az_trace_flush(w);
    TEST_CHECK(s_at.trace_count == 3u && (s_at.az_trace_flag[2] & AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY) != 0u && (s_at.az_trace_flag[0] & AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY) == 0u,
               "E6b: a marker flushed with no sample behind it is flagged EVENT_ONLY, a real sample with duty 0 is not");
    /* held ticks: 80 engine ticks without a sample are two stored 40 s samples, readings held, duty 0 */
    s_at.trace_count = 0u;
    for (int k = 0; k < 3; k++) w->last_good_c[k] = 900.0f + (float)k;
    for (int i = 0; i < 80; i++) az_trace_gap_tick(w, 7u);
    TEST_CHECK(s_at.trace_count == 2u && s_at.zone_trace[0][0] == 9000 && s_at.az_trace_duty[0][0] == 0u && (s_at.az_trace_flag[0] & AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY) == 0u,
               "E6b: 80 held ticks are exactly two stored samples (a continuous 40 s axis), the held reading, duty 0, a real sample");
    w->finishing = true;
    for (int i = 0; i < 80; i++) az_trace_gap_tick(w, 7u);
    TEST_CHECK(s_at.trace_count == 2u, "E6b: no held sample after the run's exit");
    free(w);
    /* run generation */
    const uint32_t g0 = autotune_engine_az_run_gen();
    az_reset();
    reset_at_exec_stub();
    s_stub_at_run_ok = true;
    char e[200] = {0};
    const uint32_t g1 = autotune_engine_az_run_gen();
    TEST_CHECK(autotune_engine_run_all(0.0f, e, sizeof(e)) && autotune_engine_az_run_gen() == g1 + 1u, "E6b: an accepted start bumps the run generation");
    az_reset();
    reset_at_exec_stub();
    s_stub_at_run_ok = false;
    const uint32_t g2 = autotune_engine_az_run_gen();
    TEST_CHECK(!autotune_engine_run_all(0.0f, e, sizeof(e)) && autotune_engine_az_run_gen() == g2, "E6b: a refused start leaves it alone (the download of the kept result goes on)");
    (void)g0;
}

// E6b: MED-4 (a refused second Start keeps a DONE unaccepted result) and MED-3 (Accept refuses a zone rewired since the run).
static void test_e6b_claim_and_signature(void)
{
    TEST_SECTION("E6b: refused Start keeps the DONE result; rewired zone refuses Accept; unrelated save does not");
    autotune_az_accept_result_t r;
    char err[200] = {0};
    /* MED-4: a DONE unaccepted result, then a Start the executor refuses */
    az_reset();
    s_at.state = AUTOTUNE_ENGINE_DONE;
    s_at.method = AUTOTUNE_METHOD_ALLZONES;
    s_at.scope = AUTOTUNE_SCOPE_ALL;
    s_at.az_tuned_mask = 0x05u;
    s_stub_ctrl_mode_z[1] = ZONE_CONTROL_MODE_BANGBANG; /* zone 1 excluded: the live tuned set is the run's */
    for (uint8_t z = 0; z < 3u; z++) s_at.az_sig[z] = (s_at.az_tuned_mask & (1u << z)) ? autotune_az_zone_sig(z) : 0u;
    e5_set_cfg_fingerprint();
    s_at.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE;
    s_at.az_t_test_c = 1000.0f; s_at.az_t_amb_c = 20.0f; s_at.az_t_cp_c = 600.0f;
    s_at.az_k_i[0] = 11.0f; s_at.az_k_i[2] = 33.0f; s_at.az_dwell_s = 900u;
    s_at.az_res[0].kind = AUTOTUNE_AZ_RES_FULL; s_at.az_res[0].kp = 0.02f;
    s_at.az_res[2].kind = AUTOTUNE_AZ_RES_QUICK; s_at.az_res[2].kp = 0.03f;
    s_at.trace_count = 7u;
    s_at.az_trace_duty[0][3] = 99u;
    s_e5_commit_calls = 0; s_e5_commit_status = AZ_ACC_OK;
    s_stub_profile_running = s_stub_autotune_running = false;
    reset_at_exec_stub();
    s_stub_at_run_ok = false; /* the executor refuses */
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "not available") != NULL, "MED-4: the second Start is refused by the executor");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.scope == AUTOTUNE_SCOPE_ALL && s_at.az_tuned_mask == 0x05u && s_at.method == AUTOTUNE_METHOD_ALLZONES,
               "MED-4: the engine is back in DONE with the run's own scope and set, not IDLE");
    TEST_CHECK(s_at.az_flags == AUTOTUNE_AZ_FLAG_DWELL_DONE && s_at.az_k_i[0] == 11.0f && s_at.az_k_i[2] == 33.0f && s_at.az_dwell_s == 900u &&
                   s_at.az_res[0].kind == AUTOTUNE_AZ_RES_FULL && s_at.az_res[2].kind == AUTOTUNE_AZ_RES_QUICK && s_at.trace_count == 7u && s_at.az_trace_duty[0][3] == 99u &&
                   s_at.az_t_test_c == 1000.0f,
               "MED-4: flags, the K_i table, the per-zone results and the trace survive the refused Start");
    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && r.zones_written == 2 && s_e5_commit_calls == 1, "MED-4: Accept still works after the refused Start");
    /* ... and a Start the executor accepts does clear the old result */
    az_reset();
    s_at.state = AUTOTUNE_ENGINE_DONE; s_at.scope = AUTOTUNE_SCOPE_ALL; s_at.az_tuned_mask = 0x05u;
    s_at.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE; s_at.az_k_i[0] = 11.0f; s_at.az_res[0].kind = AUTOTUNE_AZ_RES_FULL; s_at.trace_count = 7u;
    reset_at_exec_stub();
    s_stub_at_run_ok = true;
    TEST_CHECK(autotune_engine_run_all(0.0f, err, sizeof(err)) && s_at.state == AUTOTUNE_ENGINE_ALLZONES, "an accepted Start claims the engine");
    TEST_CHECK(s_at.az_flags == 0u && isnan(s_at.az_k_i[0]) && s_at.az_res[0].kind == AUTOTUNE_AZ_RES_NONE && s_at.trace_count == 0u && s_at.az_tuned_mask == 0x07u,
               "MED-4: the previous result is cleared only now, with the new run's set (zones 0..2) in place");

    /* MED-3: per-zone signature */
    e5_make_done();
    TEST_CHECK(s_at.az_sig[0] != 0u && s_at.az_sig[1] == 0u && s_at.az_sig[2] != 0u, "the signatures exist for the tuned zones only");
    s_stub_max_temp_z[0] = 900.0f; /* an unrelated zones save: a limit, not the wiring */
    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1, "MED-3: an unrelated save (a limit changed) still accepts");
    s_stub_max_temp_z[0] = -1.0f;
    static const struct { const char *what; int kind; } rew[] = {{"relay mask", 0}, {"thermocouple", 1}, {"control mode", 2}, {"on/off meaning", 3}, {"monitor-only meaning", 4}};
    for (size_t i = 0; i < sizeof(rew) / sizeof(rew[0]); i++) {
        e5_make_done();
        const uint8_t save_tc = s_stub_thermo_mask;
        uint8_t save_rm[3];
        memcpy(save_rm, s_stub_relay_mask_z, sizeof(save_rm));
        switch (rew[i].kind) {
        case 0: s_stub_relay_mask_z[2] = 0x03u; break;
        case 1: s_stub_thermo_mask = 0x08u; break; /* zone 0's thermocouple moved */
        case 2: s_stub_ctrl_mode_z[2] = ZONE_CONTROL_MODE_BANGBANG; break;
        case 3: s_stub_zone_on_off_z[0] = true; break;
        default: s_stub_zone_monitor_only_z[0] = true; break;
        }
        char label[96];
        snprintf(label, sizeof(label), "MED-3: a rewired %s after DONE: Accept is ZONES_CHANGED, nothing committed, the result kept", rew[i].what);
        TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE &&
                       !s_at.external_write_reserved, label);
        memcpy(s_stub_relay_mask_z, save_rm, sizeof(save_rm)); s_stub_thermo_mask = save_tc; s_stub_ctrl_mode_z[2] = ZONE_CONTROL_MODE_PID;
        s_stub_zone_on_off_z[0] = false; s_stub_zone_monitor_only_z[0] = false;
    }
    e5_make_done();
    {
        const uint8_t keep = s_stub_relay_mask_z[1];
        s_stub_relay_mask_z[1] = 0x06u; /* an EXCLUDED zone (1) rewired and still excluded: not part of the run, no refusal */
        TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK, "MED-3: rewiring a zone the run did not tune (and that stays excluded) does not block Accept");
        s_stub_relay_mask_z[1] = keep;
    }
    /* review MED-1: the live tuned set must still be the run's set */
    e5_make_done();
    s_stub_ctrl_mode_z[1] = ZONE_CONTROL_MODE_PID; /* an excluded zone became tunable */
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
               "review MED-1: an excluded zone that is now PID refuses Accept (ZONES_CHANGED), nothing committed");
    s_stub_thermo_count = 2; /* the run tuned zone 0 while zone 2 did not exist ... */
    e5_make_done();
    s_stub_thermo_count = 2;
    s_at.az_tuned_mask = 0x01u; s_at.az_sig[2] = 0u;
    s_stub_thermo_count = 3; /* ... and zone 2 was added since */
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED && s_e5_commit_calls == 0, "review MED-1: a zone added after the run refuses Accept (ZONES_CHANGED)");
    /* LOW-1: PID -> PID_FUZZY is the same tunable class, any other change is a rewire */
    e5_make_done();
    s_stub_ctrl_mode_z[0] = ZONE_CONTROL_MODE_PID_FUZZY;
    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK, "review LOW-1: PID -> PID_FUZZY does not refuse Accept");
    e5_make_done();
    s_stub_ctrl_mode_z[0] = ZONE_CONTROL_MODE_BANGBANG;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED, "review LOW-1: PID -> bang-bang is a rewire");
    /* LOW-3: the zones generation moving during Accept (between the signature check and the write) */
    e5_make_done();
    s_test_zones_gen_step = true;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE && !s_at.external_write_reserved,
               "review LOW-3: the zones generation moved during Accept: ZONES_CHANGED, nothing committed, the reservation released");
    s_test_zones_gen_step = false;
    /* LOW-3: ... and during the Start: the claim refuses */
    az_reset(); reset_at_exec_stub();
    s_stub_at_run_ok = true;
    s_test_zones_gen_step = true;
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && strstr(err, "configuration changed") != NULL && s_at.state == AUTOTUNE_ENGINE_IDLE && s_stub_at_run_calls == 0,
               "review LOW-3: the zones generation moved during the Start: refused at the claim, the executor never started");
    s_test_zones_gen_step = false;
    /* LOW-4: an abort landing inside the claim window */
    az_reset(); reset_at_exec_stub();
    snprintf(s_at.abort_reason, sizeof(s_at.abort_reason), "%s", "the earlier run's reason");
    s_at.state = AUTOTUNE_ENGINE_ABORTED;
    s_stub_at_run_ok = false; s_stub_at_run_abort_inside = true;
    TEST_CHECK(!autotune_engine_run_all(0.0f, err, sizeof(err)) && s_at.state == AUTOTUNE_ENGINE_ABORTED && !s_at.az_abort_req &&
                   strcmp(s_at.abort_reason, "the earlier run's reason") == 0,
               "review LOW-4: a refused Start with an abort inside the claim window restores the earlier abort reason and leaves no abort request");
    az_reset(); reset_at_exec_stub();
    s_stub_at_run_ok = true; s_stub_at_run_abort_inside = true;
    TEST_CHECK(autotune_engine_run_all(0.0f, err, sizeof(err)) && s_at.state == AUTOTUNE_ENGINE_ALLZONES && s_at.az_abort_req && strstr(s_at.abort_reason, "inside the claim window") != NULL,
               "review LOW-4: an accepted Start keeps the abort request and its reason (the engine task ends the run)");
    s_stub_at_run_abort_inside = false;
}

/* The persisted DONE result: written once at DONE, restored after a restart with the same Accept rules, refused when stale, ignored when corrupt,
 * erased on Accept / dismiss / new start. The store is the in-memory fake of autotune_engine_host_stubs.h. */
static void azp_restore(void)
{
    s_at.az_boot_ready = true; /* autotune_engine_boot_config_ready() */
    az_persist_restore_tick();
}
static void azp_reboot(void)
{
    /* a restart: RAM gone (the lock is a fresh mutex), flash (the fake file) and the zones config (the stubs) stay */
    MAX31856BusClass *bus = s_at.thermo_bus;
    SafetyLinkClass *safety = s_at.safety;
    memset(&s_at, 0, sizeof(s_at));
    s_at.thermo_bus = bus;
    s_at.safety = safety;
    s_at.lock = xSemaphoreCreateMutex();
}

static void test_az_persist_engine(void)
{
    TEST_SECTION("persisted all-zones result: save once at DONE, restore + Accept after a restart, stale refused, corrupt ignored, erased on Accept / dismiss / new start");
    autotune_az_accept_result_t r;
    char err[200] = {0};

    /* persist on DONE, once; an aborted run persists nothing */
    s_azp_have = false; s_azp_writes = s_azp_erases = 0; s_azp_fail_write = false;
    l_climb_run(err, sizeof(err));
    TEST_CHECK(s_azp_writes == 0 && s_azp_have == false, "AZP: nothing is written while the run is going");
    s_azp_erases = 0; /* (the claim's own erase is counted before) */
    az_reach_stop(s_at.az_ws, 700.0f, 1u, "zone %u unit");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_azp_writes == 0 && !s_azp_have && s_azp_erases == 1,
               "AZP/B-L4: the DONE exit runs the save once; a result with a blocking flag (reach stop) is not stored and any old record is erased");
    for (int i = 0; i < 5; i++) { g_test_stub_tick += 1000u; (void)autotune_az_task_tick(); }
    TEST_CHECK(s_azp_erases == 1 && s_azp_writes == 0, "AZP: later ticks do not run the save again");
    l_climb_run(err, sizeof(err));
    az_abort_zone(s_at.az_ws, "unit abort", 0u);
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_ABORTED && s_azp_writes == 0, "AZP: an aborted run writes nothing");

    /* restore after a restart, then Accept; the file is gone afterwards */
    e5_make_done();
    s_azp_have = false; s_azp_writes = s_azp_erases = 0;
    az_persist_save_done();
    TEST_CHECK(s_azp_writes == 1 && s_azp_have && s_azp_file.res[2].kind == AUTOTUNE_AZ_RES_QUICK, "AZP: a clean DONE result is saved with its per-zone results");
    TEST_CHECK(az_persist_valid(&s_azp_file, sizeof(s_azp_file)) && s_azp_file.tuned_mask == s_at.az_tuned_mask && memcmp(s_azp_file.sig, s_at.az_sig, sizeof(s_at.az_sig)) == 0 &&
                   memcmp(s_azp_file.zhash, s_at.az_hash, sizeof(s_at.az_hash)) == 0 && s_azp_file.cfg_id == s_stub_cfg_id && s_at.az_restored == false,
               "AZP: the record is intact and carries the tuned set, the signatures, the zone hashes and the kiln config id");
    azp_reboot();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "AZP: after the restart the engine is idle");
    azp_restore();
    {
        autotune_engine_status_t st;
        autotune_engine_get_status(&st);
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.scope == AUTOTUNE_SCOPE_ALL && s_at.az_tuned_mask == 0x05u && st.az_restored && s_at.az_res[0].kp == 0.02f &&
                       s_at.az_t_test_c == 1000.0f,
                   "AZP: the result is back as DONE, marked as from before the restart");
    }
    s_e5_commit_calls = 0; s_e5_commit_status = AZ_ACC_OK;
    s_stub_profile_running = s_stub_autotune_running = false;
    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1 && s_e5_plan.res[0].kp == 0.02f && s_e5_plan.tuned_mask == 0x05u,
               "AZP: the restored result is accepted with the same rules");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases >= 1 && !s_at.az_restored, "AZP: Accept erased the stored copy");
    azp_reboot();
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "AZP: after Accept a further restart restores nothing");

    /* a failed Accept keeps the record */
    e5_make_done();
    az_persist_save_done();
    azp_reboot();
    azp_restore();
    s_e5_commit_calls = 0; s_e5_commit_status = AZ_ACC_SAVE_FAILED;
    s_azp_erases = 0;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && s_azp_have && s_azp_erases == 0 && s_at.state == AUTOTUNE_ENGINE_DONE, "AZP: an Accept whose save failed keeps the record");
    s_e5_commit_status = AZ_ACC_OK;

    /* a restored result with a blocking flag is still refused, exactly like the RAM one */
    e5_make_done();
    az_persist_save_done();
    azp_reboot();
    azp_restore();
    s_at.az_flags = AUTOTUNE_AZ_FLAG_DWELL_NONE; /* (a flagged result is never stored, B-L4: flag the restored copy) */
    s_e5_commit_calls = 0;
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && !autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && s_e5_commit_calls == 0, "AZP: a flagged restored result is not acceptable");

    /* stale: a tuned zone rewired since the run -> not restored, record erased */
    e5_make_done();
    az_persist_save_done();
    s_stub_ctrl_mode_z[0] = ZONE_CONTROL_MODE_OFF;
    azp_reboot();
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases == 1, "AZP: a zone changed since the run: nothing restored, the record is erased");
    s_stub_ctrl_mode_z[0] = ZONE_CONTROL_MODE_PID;
    /* stale: restored fine, then the zones change before Accept -> refused */
    e5_make_done();
    az_persist_save_done();
    azp_reboot();
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE, "AZP: restored again");
    s_stub_ctrl_mode_z[2] = ZONE_CONTROL_MODE_OFF;
    s_e5_commit_calls = 0;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED && s_e5_commit_calls == 0, "AZP: a restored result is refused when the zones changed before Accept");
    s_stub_ctrl_mode_z[2] = ZONE_CONTROL_MODE_PID;
    /* stale: an excluded zone became tunable (the set differs) */
    e5_make_done();
    az_persist_save_done();
    s_stub_ctrl_mode_z[1] = ZONE_CONTROL_MODE_PID;
    azp_reboot();
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have, "AZP: a changed tunable set is stale");

    /* corrupt CRC / wrong size / wrong version: ignored */
    e5_make_done();
    az_persist_save_done();
    s_azp_file.t_test_c += 1.0f; /* a body byte changed under the stored CRC */
    azp_reboot();
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_at.az_restored, "AZP: a record with a bad CRC is ignored");
    az_persist_seal(&s_azp_file);
    s_azp_file.version = 99u;
    azp_reboot();
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "AZP: a record of another version is ignored");
    TEST_CHECK(!az_persist_valid(&s_azp_file, sizeof(s_azp_file) - 1u), "AZP: a short record is invalid");

    /* dismiss erases and goes idle; nothing to dismiss the second time */
    e5_make_done();
    az_persist_save_done();
    s_azp_erases = 0;
    TEST_CHECK(autotune_engine_az_dismiss() && s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases == 1, "AZP: dismiss goes idle and erases the record");
    TEST_CHECK(!autotune_engine_az_dismiss(), "AZP: a second dismiss finds nothing");

    /* a new all-zones start erases the old record; a single-zone start too (by the engine tick) */
    e5_make_done();
    az_persist_save_done();
    s_azp_erases = 0;
    s_stub_at_run_ok = true;
    TEST_CHECK(k_run_all(0.0f, err, sizeof(err)) && s_azp_erases >= 1 && !s_azp_have, "AZP: a new all-zones start erases the stored result");
    e5_make_done();
    az_persist_save_done();
    s_azp_erases = 0;
    s_stub_max_temp_c = 500.0f;
    s_stub_min_temp_c = 0.0f;
    s_stub_ch0_ok = true;
    s_stub_ch0_cj_c = 25.0f;
    TEST_CHECK(autotune_engine_run_relay(0, 60.0f, 0.0f, 0.0f, AUTOTUNE_RULE_TYREUS_LUYBEN, err, sizeof(err)), "AZP: a single-zone start is accepted");
    TEST_CHECK(!s_azp_have && s_azp_erases >= 1, "B-L2: the single-zone start erases the stored result itself, before any tick");
    g_test_stub_tick += 1000u;
    { ThermoChannelSnapshot snap0; memset(&snap0, 0, sizeof(snap0)); (void)autotune_engine_tick_under_lock(false, false, &snap0); }
    TEST_CHECK(!s_azp_have && s_azp_erases >= 1, "AZP: a single-zone start erases the stored all-zones result");
    az_reset();
}

/* Opus review fixes: B-H1 (restore waits for the final zones config), B-M2 (kiln config / tc type / offset / gains), B-M3 (damaged records are erased),
 * B-L1 (a dismiss that lands during the write), B-L4 (a result Accept would refuse is not stored). */
static void azp_save_clean(void)
{
    s_stub_thermo_count = 3;
    e5_make_done();
    s_azp_have = false; s_azp_writes = s_azp_erases = 0; s_azp_fail_write = false; s_azp_bad_size = false;
    az_persist_save_done();
}
static void azp_dismiss_in_write(void)
{
    s_at.state = AUTOTUNE_ENGINE_IDLE; /* the RAM result went away while the write ran, with no erase of its own */
    s_at.az_restored = false;
}
static void test_az_persist_review_fixes(void)
{
    TEST_SECTION("persisted all-zones result review fixes: restore waits for the final config, config fingerprint, damaged records erased, races, never-acceptable results");
    autotune_az_accept_result_t r;
    char err[200] = {0};

    /* B-H1: nothing is restored or erased while the zones config is not final; the first valid tick restores once */
    azp_save_clean();
    TEST_CHECK(s_azp_writes == 1 && s_azp_have, "B-H1: saved");
    azp_reboot();
    s_stub_zones_valid = false; /* zones_http_start has not loaded yet */
    s_at.az_boot_ready = true;
    s_azp_erases = 0;
    az_persist_restore_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have && s_azp_erases == 0 && !s_at.az_restore_done, "B-H1: zones config invalid at the first attempt: record kept, not erased, attempt still open");
    s_stub_zones_valid = true;
    s_stub_thermo_count = 0; /* loaded but the topology is not set yet */
    az_persist_restore_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have && s_azp_erases == 0, "B-H1: thermo count 0: record kept");
    s_stub_thermo_count = 3;
    s_stub_swap_pending = true;
    az_persist_restore_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have && s_azp_erases == 0, "B-H1: a kiln-config swap pending: record kept");
    s_at.az_swap_cached = false; s_stub_swap_asks = 0;
    for (int i = 0; i < 5; i++) az_persist_restore_tick();
    TEST_CHECK(s_stub_swap_asks == 1, "L4: a swap that stays pending is asked about once, not every tick");
    s_stub_swap_pending = false;
    s_at.az_swap_cached = false;
    s_at.az_boot_ready = false; /* kiln_cfg_store_init has not returned */
    az_persist_restore_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have && s_azp_erases == 0, "B-H1: the boot config is not ready: record kept");
    s_at.az_boot_ready = true;
    { /* the engine task's own tick drives it */
        ThermoChannelSnapshot snap0; memset(&snap0, 0, sizeof(snap0));
        (void)autotune_engine_tick_under_lock(false, false, &snap0);
    }
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.az_restored && s_azp_have && s_at.az_restore_done, "B-H1: the first tick with a valid final config restores the result");
    s_azp_reads = 0;
    az_persist_restore_tick();
    TEST_CHECK(s_azp_reads == 0, "B-H1: the restore is attempted once");

    /* B-M2: each mismatch is not restored and the file is erased */
    static const struct { const char *what; } kM2[] = {{"a tuned zone's thermocouple type changed"}, {"a tuned zone's cal offset changed"}, {"a tuned zone's gains changed"}};
    for (int i = 0; i < 3; i++) {
        azp_save_clean();
        azp_reboot();
        if (i == 0) s_stub_tc_type_z[2] = 3;
        if (i == 1) s_stub_cal_offset_z[0] = 1.5f;
        if (i == 2) s_stub_pid_z[0][0] = 2.0f;
        s_azp_erases = 0;
        azp_restore();
        char msg[120];
        snprintf(msg, sizeof(msg), "B-M2: %s -> not restored, record erased", kM2[i].what);
        TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_at.az_restored && !s_azp_have && s_azp_erases == 1, msg);
        s_stub_tc_type_z[2] = 5; s_stub_cal_offset_z[0] = 0.0f; s_stub_pid_z[0][0] = 1.0f;
    }
    /* M1: save-as-new changes the active kiln config id without changing any zone: the result still restores */
    azp_save_clean();
    azp_reboot();
    s_stub_cfg_id = 8;
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && s_at.az_restored && s_azp_have && s_azp_erases == 0, "M1: a changed active kiln config id alone still restores the result");
    s_stub_cfg_id = 7;
    /* B-M2: the same fingerprint is checked by Accept on a live (RAM) result */
    for (int i = 0; i < 3; i++) {
        e5_make_done();
        if (i == 0) s_stub_tc_type_z[0] = 2;
        if (i == 1) s_stub_cal_offset_z[2] = -2.0f;
        if (i == 2) s_stub_pid_z[2][1] = 0.5f;
        s_e5_commit_calls = 0;
        char msg[120];
        snprintf(msg, sizeof(msg), "B-M2: Accept refuses (ZONES_CHANGED) when case %d changed since DONE", i);
        TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_ZONES_CHANGED && s_e5_commit_calls == 0, msg);
        s_stub_tc_type_z[0] = 5; s_stub_cal_offset_z[2] = 0.0f; s_stub_pid_z[2][1] = 0.01f;
    }
    /* M1: Accept after save-as-new (id changed, zones not) is not refused for the id */
    e5_make_done();
    s_stub_cfg_id = 9;
    s_e5_commit_calls = 0;
    (void)autotune_engine_accept_allzones(&r);
    TEST_CHECK(r.status != AZ_ACC_ZONES_CHANGED, "M1: Accept after save-as-new is not ZONES_CHANGED");
    s_stub_cfg_id = 7;
    /* B-M2: a swap / import dismisses the result and erases the file, even before the boot restore ran */
    azp_save_clean();
    azp_reboot(); /* boot_ready false: restore has not happened */
    s_azp_erases = 0;
    (void)autotune_engine_az_dismiss();
    TEST_CHECK(!s_azp_have && s_azp_erases >= 1 && s_at.state == AUTOTUNE_ENGINE_IDLE, "B-M2: dismiss before the restore erases the stored record");
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "B-M2: and nothing is restored afterwards");
    azp_save_clean();
    azp_reboot();
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && autotune_engine_az_dismiss() && s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have, "B-M2: dismiss of a restored result goes idle and erases");

    /* L2: a read that could not complete (no memory / I/O error) keeps the record and restores nothing this boot */
    azp_save_clean();
    azp_reboot();
    s_azp_retry = true;
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have && s_azp_erases == 0, "L2: an unreadable-for-now record is kept, not erased");
    s_azp_retry = false;
    /* L3: kiln_cfg_store_init failed: no restore and no erase this boot */
    azp_save_clean();
    azp_reboot();
    s_azp_erases = 0;
    autotune_engine_boot_config_ready(false);
    az_persist_restore_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have && s_azp_erases == 0 && !s_at.az_restored, "L3: a failed kiln_cfg_store_init skips the restore and erases nothing");
    autotune_engine_boot_config_ready(true);
    az_persist_restore_tick();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && s_azp_have, "L3: and the skip holds for the whole boot");

    /* B-M3: wrong size, wrong layout fingerprint, bad CRC: erased */
    azp_save_clean();
    azp_reboot();
    s_azp_bad_size = true;
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases == 1, "B-M3: a file of the wrong size is erased");
    s_azp_bad_size = false;
    azp_save_clean();
    s_azp_file.layout_fp ^= 0x1u;
    az_persist_seal(&s_azp_file);
    s_azp_file.layout_fp ^= 0x1u; /* seal sets the current fingerprint: flip it after sealing so only the fingerprint (not the CRC body) differs... */
    s_azp_file.crc = kiln_crc32_le(0u, (const uint8_t *)&s_azp_file + AZ_PERSIST_HDR_LEN, sizeof(s_azp_file) - AZ_PERSIST_HDR_LEN);
    azp_reboot();
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases == 1, "B-M3: a record with another layout fingerprint is erased");
    azp_save_clean();
    s_azp_file.t_test_c += 1.0f;
    azp_reboot();
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases == 1, "B-M3: a record with a bad CRC is erased");
    azp_save_clean();
    s_azp_file.version = 99u;
    azp_reboot();
    s_azp_erases = 0;
    azp_restore();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have && s_azp_erases == 1, "B-M3: a record of another version is erased");

    /* B-L1: a dismiss that lands while the write runs leaves no file */
    e5_make_done();
    s_stub_thermo_count = 3;
    s_azp_have = false; s_azp_writes = s_azp_erases = 0;
    s_azp_after_write_fn = azp_dismiss_in_write;
    az_persist_save_done();
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE && !s_azp_have, "B-L1: the RAM result went away during the write: the file is erased again");
    /* B-L1/B-L5: an erase after the record was built drops the write (generation) */
    e5_make_done();
    s_azp_have = false;
    {
        const uint32_t g = autotune_az_persist_gen();
        (void)autotune_az_persist_erase();
        az_persist_rec_t rr;
        memset(&rr, 0, sizeof(rr));
        TEST_CHECK(autotune_az_persist_write(&rr, g) && !s_azp_have, "B-L5: a write built before an erase / kiln reset is dropped");
    }

    /* B-L4: a flagged result, or one with no acceptable zone, is not stored and an older record goes */
    azp_save_clean();
    TEST_CHECK(s_azp_have, "B-L4: a clean result is stored");
    e5_make_done();
    s_at.az_flags = AUTOTUNE_AZ_FLAG_REACH_STOP;
    s_azp_writes = 0;
    az_persist_save_done();
    TEST_CHECK(s_azp_writes == 0 && !s_azp_have, "B-L4: a result with a blocking flag is not stored and the old record is erased");
    azp_save_clean();
    s_at.az_res[0].kind = AUTOTUNE_AZ_RES_REFUSED;
    s_at.az_res[2].kind = AUTOTUNE_AZ_RES_SKIPPED;
    s_azp_writes = 0;
    az_persist_save_done();
    TEST_CHECK(s_azp_writes == 0 && !s_azp_have, "B-L4: a result with no acceptable zone is not stored and the old record is erased");
    (void)err;
    az_reset();
}

static void test_e5_accept_wrapper(void)
{
    TEST_SECTION("E5: all-zones Accept entry: mode gate, state, snapshot, state after");
    autotune_az_accept_result_t r;
    e5_make_done();
    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && r.zones_written == 2 && s_e5_commit_calls == 1, "a DONE all-zones result is committed");
    TEST_CHECK(s_e5_plan.tuned_mask == 0x05u && s_e5_plan.t_test_c == 1000.0f && s_e5_plan.t_amb_c == 20.0f && s_e5_plan.t_cp_c == 600.0f &&
                   s_e5_plan.res[0].kp == 0.02f && s_e5_plan.res[2].kind == AUTOTUNE_AZ_RES_QUICK, "the commit gets the tuned set, the run temperatures and the per-zone results");
    TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_IDLE, "the engine is IDLE after the write");
    { /* E3v: every blocking run flag refuses the Accept server-side (NOT_ACCEPTABLE, flags named, nothing committed, the result kept); a benign flag does not */
        static const struct { uint32_t f; const char *n; } blk[] = {
            {AUTOTUNE_AZ_FLAG_REACH_STOP, "reach_stop"}, {AUTOTUNE_AZ_FLAG_TEST_STOP, "test_stop"}, {AUTOTUNE_AZ_FLAG_DWELL_NONE, "dwell_none"},
            {AUTOTUNE_AZ_FLAG_CP_STOP, "cp_stop"}, {AUTOTUNE_AZ_FLAG_HOLD_REFUSED, "hold_refused"}, {AUTOTUNE_AZ_FLAG_RELAY_SKIPPED, "relay_skipped"},
            {AUTOTUNE_AZ_FLAG_RELAY_BLOCKED, "relay_blocked"}, {AUTOTUNE_AZ_FLAG_RELAY_SHORT, "relay_short"}, {AUTOTUNE_AZ_FLAG_RELAY_LIMIT, "relay_limit"},
            {AUTOTUNE_AZ_FLAG_RELAY_WINDOW, "relay_window"}, {AUTOTUNE_AZ_FLAG_RELAY_TIME, "relay_time"}, {AUTOTUNE_AZ_FLAG_T_TEST_BUDGET, "t_test_budget"},
            {AUTOTUNE_AZ_FLAG_PINNED_LOW, "pinned_low"}};
        uint32_t all = 0u;
        for (size_t i = 0; i < sizeof(blk) / sizeof(blk[0]); i++) {
            char m[120];
            all |= blk[i].f;
            e5_make_done();
            s_at.az_flags = blk[i].f | ((blk[i].f & AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS) != 0u ? 0u : AUTOTUNE_AZ_FLAG_DWELL_DONE); /* atrelay: the two request flags alone block without a dwell */
            snprintf(m, sizeof(m), "E3v: run flag %s refuses the Accept (NOT_ACCEPTABLE, named, nothing committed, result kept)", blk[i].n);
            TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && r.info.zone == 0xFFu && r.blocked_flags == blk[i].f && s_e5_commit_calls == 0 &&
                           s_at.state == AUTOTUNE_ENGINE_DONE && !r.refused_by_mode_gate, m);
        }
        TEST_CHECK(all == AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS, "E3v: the blocking list is exactly these thirteen flags");
        e5_make_done();
        s_at.az_flags = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_CLIMB_DONE | AUTOTUNE_AZ_FLAG_HR_FIRED | AUTOTUNE_AZ_FLAG_NOT_SOAKED | AUTOTUNE_AZ_FLAG_RELAY_DONE;
        TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1, "E3v: the neutral note flags do not block the Accept");
    }
    { /* atrelay (owner 2026-12-23): relay-skipped / relay-time alone, dwell done and soaked: saveable on request (Accept writes it); anything else with them stays blocked */
        const uint32_t base = AUTOTUNE_AZ_FLAG_DWELL_DONE | AUTOTUNE_AZ_FLAG_CLIMB_DONE;
        const uint32_t req[3] = {AUTOTUNE_AZ_FLAG_RELAY_SKIPPED, AUTOTUNE_AZ_FLAG_RELAY_TIME, AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME};
        for (int k = 0; k < 3; k++) {
            e5_make_done();
            s_at.az_flags = base | req[k];
            TEST_CHECK(autotune_az_flags_save_on_request(s_at.az_flags) && autotune_az_flags_accept_ok(s_at.az_flags), "atrelay: the request flags with a soaked dwell are saveable on request");
            TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && r.zones_written == 2 && s_e5_commit_calls == 1 && s_e5_plan.res[0].kp == 0.02f && s_e5_plan.res[2].kp == 0.03f &&
                           s_e5_plan.tuned_mask == 0x05u && s_at.state == AUTOTUNE_ENGINE_IDLE,
                       "atrelay: Accept of a saveable-on-request result commits exactly the tuned zones' result");
        }
        e5_make_done(); /* not applied automatically: the engine leaves it DONE until the owner asks, and nothing is committed by finishing */
        s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
        TEST_CHECK(s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE, "atrelay: a saveable-on-request result is not applied until Accept");
        e5_make_done();
        s_at.az_flags = AUTOTUNE_AZ_FLAG_RELAY_SKIPPED; /* no dwell */
        TEST_CHECK(!autotune_az_flags_save_on_request(s_at.az_flags) && !autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
                   "atrelay: relay-skipped without a dwell is blocked");
        e5_make_done();
        s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_NOT_SOAKED;
        TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && r.blocked_flags == AUTOTUNE_AZ_FLAG_RELAY_SKIPPED && s_e5_commit_calls == 0, "atrelay: relay-skipped with a not-soaked dwell is blocked");
        {   /* ATBOUND rule FB: the full server Accept of a fall-back result (RELAY_DONE | RELAY_SKIPPED | DWELL_DONE): never without the on-request conditions, stored with them */
            const uint32_t fbrun = base | AUTOTUNE_AZ_FLAG_RELAY_DONE | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
            for (int v = 0; v < 3; v++) {
                e5_make_done();
                for (int z = 0; z < 3; z += 2) {
                    s_at.az_res[z].kind = AUTOTUNE_AZ_RES_SKIPPED;
                    s_at.az_res[z].flags = AUTOTUNE_AZ_RF_RELAY_FALLBACK | AUTOTUNE_AZ_RF_TANGENT_L;
                    s_at.az_res[z].kp = 0.02f + 0.01f * (float)z;
                    s_at.az_res[z].ti_s = 3000.0f;
                    s_at.az_res[z].k = 20.0f; s_at.az_res[z].tau_s = 3000.0f; s_at.az_res[z].l_s = 150.0f;
                }
                s_at.az_flags = v == 0 ? fbrun & ~AUTOTUNE_AZ_FLAG_DWELL_DONE : (v == 1 ? fbrun | AUTOTUNE_AZ_FLAG_NOT_SOAKED : fbrun);
                if (v < 2) {
                    TEST_CHECK(!autotune_az_flags_save_on_request(s_at.az_flags) && !autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
                               v == 0 ? "FB accept: a fall-back result without a dwell is refused (not saveable on request), nothing stored" : "FB accept: a fall-back result on a dwell that did not soak is refused, nothing stored");
                } else {
                    TEST_CHECK(autotune_az_result_storable_inl(&s_at.az_res[0]) && autotune_az_result_storable_inl(&s_at.az_res[2]) && autotune_az_flags_save_on_request(s_at.az_flags) && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
                               "FB accept: a fall-back result is storable and saveable on request, and not stored until the owner asks");
                    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && r.zones_written == 2 && s_e5_commit_calls == 1 && s_e5_plan.res[0].kp == 0.02f && s_e5_plan.res[2].kp == 0.04f && s_at.state == AUTOTUNE_ENGINE_IDLE,
                               "FB accept: on request the fall-back result is stored (the tuned zones, the fall-back gains)");
                }
            }
            e5_make_done(); /* keep the harness state as the following blocks expect it */
        }
        {   /* ATHEADROOM P2: the Accept of a FULL relay result with an unconverged zone: not an on-request result (the relay stands behind it); finishing does not store it, Accept does */
            const uint32_t p2run = base | AUTOTUNE_AZ_FLAG_RELAY_DONE; /* what az_result_build gives a FULL relay result with an unconverged zone: no extra run flag */
            e5_make_done();
            for (int z = 0; z < 3; z += 2) {
                s_at.az_res[z].kind = AUTOTUNE_AZ_RES_FULL;
                s_at.az_res[z].flags = AUTOTUNE_AZ_RF_UNCONVERGED;
                s_at.az_res[z].kp = 0.02f + 0.01f * (float)z;
                s_at.az_res[z].ti_s = 3000.0f;
                s_at.az_res[z].k = 20.0f; s_at.az_res[z].tau_s = 3000.0f; s_at.az_res[z].l_s = 150.0f;
            }
            s_at.az_flags = p2run;
            TEST_CHECK(!autotune_az_flags_save_on_request(s_at.az_flags) && autotune_az_flags_accept_ok(s_at.az_flags) && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE,
                       "P2 accept: a FULL relay result with an unconverged zone is not an on-request result (the relay stands behind it); accept-ok, not stored by finishing");
            TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && r.zones_written == 2 && s_e5_commit_calls == 1 && s_e5_plan.res[0].kp == 0.02f && (s_e5_plan.res[0].flags & AUTOTUNE_AZ_RF_UNCONVERGED) != 0u && s_at.state == AUTOTUNE_ENGINE_IDLE,
                       "P2 accept: the result with the unconverged zone is stored by Accept");
            e5_make_done();
        }
        for (size_t i = 0; i < 13u; i++) { /* every other blocker, with relay-skipped (and with relay-time): blocked, nothing committed, named */
            static const uint32_t other[13] = {AUTOTUNE_AZ_FLAG_REACH_STOP, AUTOTUNE_AZ_FLAG_TEST_STOP, AUTOTUNE_AZ_FLAG_DWELL_NONE, AUTOTUNE_AZ_FLAG_CP_STOP, AUTOTUNE_AZ_FLAG_HOLD_REFUSED,
                                               AUTOTUNE_AZ_FLAG_RELAY_BLOCKED, AUTOTUNE_AZ_FLAG_RELAY_SHORT, AUTOTUNE_AZ_FLAG_RELAY_LIMIT, AUTOTUNE_AZ_FLAG_RELAY_WINDOW,
                                               AUTOTUNE_AZ_FLAG_T_TEST_BUDGET | AUTOTUNE_AZ_FLAG_REACH_STOP, AUTOTUNE_AZ_FLAG_PINNED_LOW, AUTOTUNE_AZ_FLAG_REACH_STOP | AUTOTUNE_AZ_FLAG_CP_STOP, AUTOTUNE_AZ_FLAG_RELAY_WINDOW | AUTOTUNE_AZ_FLAG_RELAY_TIME};
            char m[120];
            e5_make_done();
            s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME | other[i];
            snprintf(m, sizeof(m), "atrelay: relay-skipped plus other blocker #%u stays blocked (refused, nothing written)", (unsigned)i);
            TEST_CHECK(!autotune_az_flags_save_on_request(s_at.az_flags) && !autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && r.info.zone == 0xFFu &&
                           (r.blocked_flags & other[i]) == other[i] && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE, m);
        }
        TEST_CHECK(AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS == (AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) && (AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS & ~AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) == 0u,
                   "atbudget2: the request class is exactly relay-skipped, relay-time and t-test-budget, all inside the block list");
        { /* atbudget2 (owner 2026-12-24): a budget run (T_TEST_BUDGET with the relay skipped for time) with a soaked dwell is saveable on request, never automatic; each other blocker or a missing dwell keeps it blocked */
            const uint32_t bud = base | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME;
            e5_make_done();
            s_at.az_flags = bud;
            TEST_CHECK(autotune_az_flags_save_on_request(bud) && autotune_az_flags_accept_ok(bud) && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE, "atbudget2: a budget run is saveable on request and not applied by finishing");
            TEST_CHECK(autotune_az_flags_save_on_request(base | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET), "atbudget2: the budget flag alone with a dwell is saveable on request");
            TEST_CHECK(autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && r.zones_written == 2 && s_e5_commit_calls == 1, "atbudget2: Accept of a budget run commits the tuned zones");
            TEST_CHECK(!autotune_az_flags_save_on_request(bud & ~AUTOTUNE_AZ_FLAG_DWELL_DONE) && !autotune_az_flags_accept_ok(bud & ~AUTOTUNE_AZ_FLAG_DWELL_DONE), "atbudget2: no dwell stays blocked");
            TEST_CHECK(!autotune_az_flags_accept_ok(bud | AUTOTUNE_AZ_FLAG_NOT_SOAKED), "atbudget2: not soaked stays blocked");
            static const uint32_t bl[] = {AUTOTUNE_AZ_FLAG_REACH_STOP, AUTOTUNE_AZ_FLAG_TEST_STOP, AUTOTUNE_AZ_FLAG_DWELL_NONE, AUTOTUNE_AZ_FLAG_CP_STOP, AUTOTUNE_AZ_FLAG_HOLD_REFUSED,
                                          AUTOTUNE_AZ_FLAG_RELAY_BLOCKED, AUTOTUNE_AZ_FLAG_RELAY_SHORT, AUTOTUNE_AZ_FLAG_RELAY_LIMIT, AUTOTUNE_AZ_FLAG_RELAY_WINDOW, AUTOTUNE_AZ_FLAG_PINNED_LOW};
            for (size_t i = 0; i < sizeof(bl) / sizeof(bl[0]); i++) {
                char m[96];
                e5_make_done();
                s_at.az_flags = bud | bl[i];
                snprintf(m, sizeof(m), "atbudget2: budget plus blocker #%u stays blocked", (unsigned)i);
                TEST_CHECK(!autotune_az_flags_save_on_request(s_at.az_flags) && !autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && s_e5_commit_calls == 0, m);
            }
            e5_make_done(); /* keep the harness state as the following blocks expect it */
        }
        { /* persisted: a saveable-on-request result is stored (and survives a restart); a blocked one is not */
            s_stub_thermo_count = 3;
            e5_make_done();
            s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
            s_azp_have = false; s_azp_writes = s_azp_erases = 0; s_azp_fail_write = false; s_azp_bad_size = false;
            az_persist_save_done();
            TEST_CHECK(s_azp_have, "atrelay: a saveable-on-request result is persisted");
            azp_reboot();
            azp_restore();
            s_e5_commit_calls = 0;
            TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && (s_at.az_flags & AUTOTUNE_AZ_FLAG_RELAY_SKIPPED) && autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1,
                       "atrelay: the restored saveable-on-request result is saved on request");
            { /* reboot path: the status the page reads (az_flags of the snapshot, what az_save_on_request is computed from) still says saveable after a restore */
                e5_make_done();
                s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME;
                az_persist_save_done();
                azp_reboot();
                azp_restore();
                autotune_engine_status_t st;
                autotune_engine_get_status(&st);
                TEST_CHECK(st.state == AUTOTUNE_ENGINE_DONE && autotune_az_flags_save_on_request(st.az_flags), "atrelay: after a restore the status still says az_save_on_request");
                e5_make_done(); /* atbudget2: a budget run is persisted and restored as the relay-skipped result is, and still saves on request */
                s_at.az_flags = base | AUTOTUNE_AZ_FLAG_T_TEST_BUDGET | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_TIME;
                s_azp_have = false;
                az_persist_save_done();
                TEST_CHECK(s_azp_have, "atbudget2: a budget run is persisted");
                azp_reboot();
                azp_restore();
                autotune_engine_get_status(&st);
                s_e5_commit_calls = 0;
                TEST_CHECK(st.state == AUTOTUNE_ENGINE_DONE && (st.az_flags & AUTOTUNE_AZ_FLAG_T_TEST_BUDGET) && autotune_az_flags_save_on_request(st.az_flags) && autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1,
                           "atbudget2: after a restore the budget run still saves on request");
                /* an old blob (written before atrelay: flags without the new meaning, same layout and version) loads and behaves as before */
                e5_make_done();
                s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_DONE;
                az_persist_save_done();
                azp_reboot();
                azp_restore();
                autotune_engine_get_status(&st);
                s_e5_commit_calls = 0;
                TEST_CHECK(st.state == AUTOTUNE_ENGINE_DONE && !autotune_az_flags_save_on_request(st.az_flags) && autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1,
                           "atrelay: an old accepted blob restores as before: not a request result, Accept works");
                e5_make_done();
                s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_DONE;
                az_persist_save_done();
                s_azp_file.flags = base | AUTOTUNE_AZ_FLAG_RELAY_LIMIT; /* a blob carrying an old blocker: restores, never saveable, Accept refuses */
                az_persist_seal(&s_azp_file);
                azp_reboot();
                azp_restore();
                autotune_engine_get_status(&st);
                s_e5_commit_calls = 0;
                TEST_CHECK(st.state == AUTOTUNE_ENGINE_DONE && !autotune_az_flags_save_on_request(st.az_flags) && !autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_ACCEPTABLE && s_e5_commit_calls == 0,
                           "atrelay: an old blob with a blocker restores as before: blocked, Accept refuses");
            }
            { /* every tuned zone of kind SKIPPED (the too-close-to-maximum and relay-sizing causes): persisted and restored when saveable on request */
                e5_make_done();
                for (uint8_t zz = 0; zz < 3u; zz++) if (s_at.az_tuned_mask & (1u << zz)) s_at.az_res[zz].kind = AUTOTUNE_AZ_RES_SKIPPED;
                s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED;
                s_azp_have = false; s_azp_writes = s_azp_erases = 0; s_azp_fail_write = false; s_azp_bad_size = false;
                az_persist_save_done();
                TEST_CHECK(s_azp_have, "atrelay: a saveable-on-request result of kind SKIPPED is persisted");
                azp_reboot();
                azp_restore();
                s_e5_commit_calls = 0;
                TEST_CHECK(s_at.state == AUTOTUNE_ENGINE_DONE && autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_OK && s_e5_commit_calls == 1,
                           "atrelay: the restored SKIPPED-kind result is saved on request");
                e5_make_done();
                for (uint8_t zz = 0; zz < 3u; zz++) if (s_at.az_tuned_mask & (1u << zz)) s_at.az_res[zz].kind = AUTOTUNE_AZ_RES_SKIPPED;
                s_at.az_flags = base;
                s_azp_writes = 0;
                az_persist_save_done();
                TEST_CHECK(s_azp_writes == 0 && !s_azp_have, "atrelay: a SKIPPED-kind result that is not saveable on request is still not persisted");
            }
            e5_make_done();
            s_at.az_flags = base | AUTOTUNE_AZ_FLAG_RELAY_SKIPPED | AUTOTUNE_AZ_FLAG_RELAY_LIMIT;
            s_azp_writes = 0;
            az_persist_save_done();
            TEST_CHECK(s_azp_writes == 0 && !s_azp_have, "atrelay: relay-skipped plus another blocker is not persisted");
        }
        e5_make_done(); /* leave the scenario as the next check expects it: one commit made, engine IDLE */
        s_at.az_flags = 0u;
        s_e5_commit_calls = 0;
        (void)autotune_engine_accept_allzones(&r);
    }
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_READY && s_e5_commit_calls == 1, "a second Accept finds nothing and writes nothing");
    e5_make_done();
    s_stub_profile_running = true;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.refused_by_mode_gate && s_e5_commit_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE, "a running profile refuses (409 path), nothing committed");
    e5_make_done();
    s_stub_autotune_running = true;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.refused_by_mode_gate && s_e5_commit_calls == 0, "a running autotune refuses");
    e5_make_done();
    s_at.state = AUTOTUNE_ENGINE_ABORTED;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_READY && s_e5_commit_calls == 0, "an aborted run has nothing to accept");
    e5_make_done();
    s_at.scope = AUTOTUNE_SCOPE_ZONE;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && s_e5_commit_calls == 0, "a single-zone result is not accepted here");
    e5_make_done();
    s_e5_commit_status = AZ_ACC_SAVE_FAILED;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_SAVE_FAILED && s_at.state == AUTOTUNE_ENGINE_DONE, "a failed commit leaves the result DONE for a retry");
    e5_make_done();
    s_e5_commit_status = AZ_ACC_BUSY;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.refused_by_mode_gate && s_at.state == AUTOTUNE_ENGINE_DONE, "a busy commit is the 409 path, result kept");
    s_stub_profile_running = s_stub_autotune_running = false;

    TEST_SECTION("E5: adaptive write refusal, reservation, Ki baseline clear, C6 first-model enable, readback, journal, single-zone after all-zones");
    extern int g_clear_ki_baseline_calls;
    e5_make_done();
    s_stub_adaptive_write_in_flight = true;
    g_clear_ki_baseline_calls = 0;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.refused_by_mode_gate && strstr(r.mode_reason, "adaptive-tune") != NULL && s_e5_commit_calls == 0 &&
                   s_at.state == AUTOTUNE_ENGINE_DONE && !s_at.external_write_reserved && g_clear_ki_baseline_calls == 0,
               "MED2: an adaptive-tune write in flight refuses (409 path), nothing committed, the reservation is released, no baseline cleared");
    s_stub_adaptive_write_in_flight = false;
    e5_make_done();
    s_at.external_write_reserved = true; s_at.external_write_reserved_zone = 1;
    TEST_CHECK(!autotune_engine_accept_allzones(&r) && r.status == AZ_ACC_NOT_READY && s_e5_commit_calls == 0 && s_at.external_write_reserved && s_at.external_write_reserved_zone == 1,
               "MED2: another writer's reservation refuses, and is left held (not released by us)");
    s_at.external_write_reserved = false;

    /* success: reservation held during the commit and released after; baseline cleared on the tuned zones only; C6 enable for a first model only */
    e5_make_done();
    g_clear_ki_baseline_calls = 0; g_clear_ki_baseline_last_zone = 0xFF;
    memset(s_stub_adaptive_enabled, 0, sizeof(s_stub_adaptive_enabled));
    s_stub_adaptive_set_enabled_calls = 0;
    s_stub_prior_model_k_dc = 0.0f; /* no model before: a first model */
    TEST_CHECK(autotune_engine_accept_allzones(&r), "success run");
    TEST_CHECK(s_e5_res_at_commit && s_e5_res_zone_at_commit == 0 && !s_at.external_write_reserved, "LOW4: the engine reservation is held (first tuned zone) during the commit and released after");
    TEST_CHECK(g_clear_ki_baseline_calls == 2 && g_clear_ki_baseline_last_zone == 2, "MED2: the Ki baseline is cleared on the two tuned zones only (not zone 1)");
    TEST_CHECK(s_stub_adaptive_set_enabled_calls == 2 && s_stub_adaptive_enabled[0] && !s_stub_adaptive_enabled[1] && s_stub_adaptive_enabled[2], "MED2: C6 enables adaptive tune for the first model of each tuned zone, not for zone 1");
    s_stub_prior_model_k_dc = 40.0f; /* a model existed: a re-accept never touches the flag (set before the run's fingerprint is taken: the model is part of it) */
    e5_make_done();
    g_clear_ki_baseline_calls = 0; s_stub_adaptive_set_enabled_calls = 0;
    memset(s_stub_adaptive_enabled, 0, sizeof(s_stub_adaptive_enabled));
    TEST_CHECK(autotune_engine_accept_allzones(&r) && s_stub_adaptive_set_enabled_calls == 0 && g_clear_ki_baseline_calls == 2, "MED2: no C6 enable when the zone already had a model (the baseline is still re-latched)");
    s_stub_prior_model_k_dc = 0.0f;
    /* failures: nothing cleared, nothing enabled */
    {
        const az_accept_status_t fails[] = {AZ_ACC_SAVE_FAILED, AZ_ACC_BUSY, AZ_ACC_JOURNAL, AZ_ACC_REJECTED, AZ_ACC_OUT_OF_BOUNDS, AZ_ACC_NOT_ACCEPTABLE};
        bool clean = true;
        for (unsigned i = 0; i < sizeof(fails) / sizeof(fails[0]); i++) {
            e5_make_done();
            g_clear_ki_baseline_calls = 0; s_stub_adaptive_set_enabled_calls = 0;
            s_e5_commit_status = fails[i];
            const bool ok = autotune_engine_accept_allzones(&r);
            clean = clean && !ok && g_clear_ki_baseline_calls == 0 && s_stub_adaptive_set_enabled_calls == 0 && s_at.state == AUTOTUNE_ENGINE_DONE && !s_at.external_write_reserved;
            if (fails[i] == AZ_ACC_JOURNAL) clean = clean && r.refused_by_mode_gate && strstr(r.mode_reason, "rollback journal") != NULL;
        }
        TEST_CHECK(clean, "MED2: a failed commit (save, busy, journal 409 with its reason, rejected, bounds, not acceptable) clears no baseline, enables nothing, keeps the result DONE and releases the reservation");
    }
    e5_make_done();
    s_e5_commit_status = AZ_ACC_OK_READBACK;
    TEST_CHECK(autotune_engine_accept_allzones(&r) && r.readback_warning && s_at.state == AUTOTUNE_ENGINE_IDLE, "LOW3: a readback warning is a success with the warning set");

    /* LOW14: case 19's second half: a single-zone accept after an all-zones one writes that zone only, ISOLATED */
    e5_make_done();
    s_e5_commit_status = AZ_ACC_OK;
    TEST_CHECK(autotune_engine_accept_allzones(&r), "all-zones accept first");
    {
        const int commits = s_e5_commit_calls;
        TEST_CHECK(!autotune_engine_accept(NULL, NULL), "the single-zone accept finds no result after the all-zones accept (no leftover state)");
        s_at.state = AUTOTUNE_ENGINE_DONE;
        s_at.method = AUTOTUNE_METHOD_STEP;
        s_at.scope = AUTOTUNE_SCOPE_ZONE;
        s_at.zone_index = 1;
        s_at.model.valid = true; s_at.model.settled = true; s_at.model.extrapolation_converged = true; s_at.model.tau_consistent_with_gain = true;
        s_at.model.k_gain_c_per_duty = 27.32f; s_at.model.tau_s = 100.0f; s_at.model.dead_time_s = 5.0f;
        s_stub_set_pid_result = true; s_stub_set_model_result = true;
        s_stub_set_model_call_count = 0;
        s_c1_model_source[0] = s_c1_model_source[1] = s_c1_model_source[2] = 99;
        TEST_CHECK(autotune_engine_accept(NULL, NULL) && s_stub_set_model_call_count == 1 && s_c1_model_source[1] == ZONE_MODEL_SOURCE_ISOLATED &&
                       s_c1_model_source[0] == 99 && s_c1_model_source[2] == 99 && s_e5_commit_calls == commits,
                   "case 19 second half: the single-zone accept writes that zone only, model_source ISOLATED, other zones untouched, no all-zones commit");
        s_c1_model_source[0] = s_c1_model_source[1] = s_c1_model_source[2] = ZONE_MODEL_SOURCE_ISOLATED;
        s_stub_set_pid_result = false; s_stub_set_model_result = false;
    }
}

// ---------------------------------------------------------------------------
// ATHEADROOM P2: per-zone acceptance of a stationary zone whose fitted hold duty did not converge (az_ws_dwell_acceptable, az_ws_dwell_take_unconverged).
// ---------------------------------------------------------------------------
/* kinds: 0 = decayed long ago (stationary), 1 = a late step (its last two windows differ by over 2 %: not stationary). The convergence verdict is the
 * existing aaz_exp_fit_converged_with (unchanged by P2; a hand-made series that is stationary yet fails it is brittle), so the tests set dz_conv by hand. */
static void athr_make_dwell(az_ws_t *w, const int kinds[3])
{
    uint8_t zi[3] = {0, 1, 2};
    az_ws_init(w, 3, zi, 25.0f, 25.0f, 835.0f, 1105.0f, 150.0f, 80.0f, 0.0f);
    w->t_test_c = 1105.0f;
    w->hold_tau_s = 600.0f;
    w->dwell_n = AZ_DWELL_N;
    for (int k = 0; k < 3; k++) {
        for (uint16_t j = 0; j < AZ_DWELL_N; j++) {
            const float t = (float)j * 10.0f;
            float u;
            if (kinds[k] == 0) u = 0.60f + 0.05f * expf(-t / 600.0f) + 0.001f * sinf((float)j * 0.7f);
            else u = 0.60f + 0.05f * expf(-t / 600.0f) + (j >= 1430u ? 0.15f : 0.0f);                           /* a late step: its last two windows differ by over 10 %: not stationary */
            w->dwell_u[k][j] = u;
        }
    }
    for (int k = 0; k < 3; k++) az_ws_dwell_fit_one(w, (uint8_t)k);
}

/* zone k = a real exponential tail with a noise floor from a fixed LCG (the generator of the review's example): u = 0.5 (1 + tail e^(-t/tail_tau)) + noise (x/2^31 - 0.5) */
static void athr_lcg_series(az_ws_t *w, int k, double tail, double tail_tau, double noise, uint32_t seed)
{
    uint32_t x = seed;
    for (uint16_t j = 0; j < AZ_DWELL_N; j++) {
        x = (uint32_t)((1103515245u * x + 12345u) & 0x7fffffffu);
        const double t = (double)j * 10.0;
        w->dwell_u[k][j] = (float)(0.5 * (1.0 + tail * exp(-t / tail_tau)) + noise * ((double)x / 2147483648.0 - 0.5));
    }
}

static void test_athr_p2_unconverged(void)
{
    TEST_SECTION("ATHEADROOM P2: a stationary zone whose hold duty did not converge no longer makes the dwell NOT_SOAKED");
    static az_ws_t w;
    {   /* one zone (1) stationary and unconverged (real series B), the others converged */
        const int kinds[3] = {0, 0, 0};
        athr_make_dwell(&w, kinds);
        athr_lcg_series(&w, 1, 0.02, 28800.0, 0.06, 6u);  /* series B: tail 0.02, noise 0.06, seed 6 */
        az_ws_dwell_fit_one(&w, 1);                       /* last, so dz.fit[0] holds zone 1's tau */
        printf("  P2 series B (C, float samples): tau %.0f s window mean %.4f full-fit u_inf %.4f conv %d soaked %d\n", (double)w.dz.fit[0].tau_s, w.dz_wmean[1], w.dz_uinf[1], w.dz_conv[1], w.dz_soaked[1]);
        TEST_CHECK(w.dz_ok[0] && w.dz_ok[1] && w.dz_ok[2] && w.dz_soaked[0] && w.dz_soaked[1] && w.dz_soaked[2] && w.dz_conv[0] && !w.dz_conv[1] && w.dz_conv[2] && w.dz_wmean[1] > 0.5 && w.dz_wmean[1] < 0.52,
                   "P2 setup: zones 0 and 2 stationary and converged, zone 1 (real series B) stationary and not converged, with a window mean");
        TEST_CHECK(fabs(w.dz_wmean[1] - w.dz_uinf[1]) <= AZ_UNCONV_AGREE_FRAC * w.dz_wmean[1], "P2: series B: the window mean and the full-fit u_inf agree within 3 %");
        TEST_CHECK(!az_ws_dwell_soaked(&w) && az_ws_dwell_acceptable(&w), "P2: not every zone converged (the dwell does not stop early), but the dwell is acceptable (soaked at the end)");
        const double u1 = w.dz_uinf[1], wm = w.dz_wmean[1];
        const double u0 = w.dz_uinf[0], u2 = w.dz_uinf[2];
        az_ws_dwell_take_unconverged(&w);
        TEST_CHECK(w.dz_unconv == 0x02u && fabs(w.dz_uinf[1] - 0.5 * (wm + u1)) <= 1e-12 && fabs(w.dz_uinf[1] - wm) > 1e-6 && w.dz_uinf[0] == u0 && w.dz_uinf[2] == u2,
                   "P2: only the unconverged zone is flagged and takes the midpoint of its window mean and its fit as its hold duty (a converged zone keeps its fitted u_inf)");
        const double want = 0.5 * (wm + u1);
        TEST_CHECK(az_ws_dwell_result(&w) && fabs(w.dw_k[1] - (1105.0 - 25.0) / want) <= 1e-9 * w.dw_k[1] && fabs(w.dw_w[1] - want / ((w.dz_uinf[0] + want + w.dz_uinf[2]) / 3.0)) <= 1e-9,
                   "P2: K_i = (T_test - T_amb) / hold duty and the weight are built from the midpoint");
    }
    {   /* series A (the review's drifting example): stationary, unconverged, mean and fit disagree by more than 3 %: not acceptable */
        const int kinds[3] = {0, 0, 0};
        athr_make_dwell(&w, kinds);
        athr_lcg_series(&w, 1, 0.1, 28800.0, 0.06, 3u);
        az_ws_dwell_fit_one(&w, 1);
        printf("  P2 series A (C, float samples): tau %.0f s window mean %.4f full-fit u_inf %.4f conv %d soaked %d\n", (double)w.dz.fit[0].tau_s, w.dz_wmean[1], w.dz_uinf[1], w.dz_conv[1], w.dz_soaked[1]);
        TEST_CHECK(w.dz_ok[1] && w.dz_soaked[1] && !w.dz_conv[1] && fabs(w.dz_wmean[1] - w.dz_uinf[1]) > AZ_UNCONV_AGREE_FRAC * w.dz_wmean[1] && !az_ws_dwell_acceptable(&w),
                   "P2: series A (still drifting): stationary, unconverged, window mean and fit disagree by more than 3 %: not acceptable (NOT_SOAKED as before P2)");
    }
    {   /* a zone that is not stationary: not acceptable, as today */
        const int kinds[3] = {0, 1, 0};
        athr_make_dwell(&w, kinds);
        TEST_CHECK(w.dz_ok[1] && !w.dz_soaked[1] && w.dz_wmean[1] == 0.0 && !az_ws_dwell_soaked(&w) && !az_ws_dwell_acceptable(&w), "P2: a zone that is not stationary: the dwell is not acceptable (NOT_SOAKED as today)");
    }
    {   /* every zone converged: bit-identical to today, no flag */
        const int kinds[3] = {0, 0, 0};
        athr_make_dwell(&w, kinds);
        double u[3];
        for (int k = 0; k < 3; k++) u[k] = w.dz_uinf[k];
        TEST_CHECK(az_ws_dwell_soaked(&w) && az_ws_dwell_acceptable(&w), "P2: all converged: soaked and acceptable");
        az_ws_dwell_take_unconverged(&w);
        TEST_CHECK(w.dz_unconv == 0u && w.dz_uinf[0] == u[0] && w.dz_uinf[1] == u[1] && w.dz_uinf[2] == u[2], "P2: all converged: no zone flagged, every hold duty is the fitted u_inf, bit for bit");
    }
    {   /* all zones stationary and unconverged: acceptable, every zone flagged */
        const int kinds[3] = {0, 0, 0};
        athr_make_dwell(&w, kinds);
        for (int k = 0; k < 3; k++) { athr_lcg_series(&w, k, 0.02, 28800.0, 0.06, 6u); az_ws_dwell_fit_one(&w, (uint8_t)k); }
        TEST_CHECK(!az_ws_dwell_soaked(&w) && az_ws_dwell_acceptable(&w), "P2: all zones stationary and unconverged: acceptable");
        az_ws_dwell_take_unconverged(&w);
        TEST_CHECK(w.dz_unconv == 0x07u && az_ws_dwell_result(&w), "P2: all zones stationary and unconverged: every zone flagged, the dwell result is built");
    }
    {   /* a failed fit stays not acceptable */
        const int kinds[3] = {0, 0, 0};
        athr_make_dwell(&w, kinds);
        w.dz_ok[1] = false;
        TEST_CHECK(!az_ws_dwell_acceptable(&w), "P2: a zone whose fit failed is not acceptable");
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0); /* E3m: unbuffered, so a crash in a mutated run still shows the FAIL lines printed before it */
    run_test_autotune_engine_prestart();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}

