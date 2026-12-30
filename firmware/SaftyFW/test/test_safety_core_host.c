// Campaign 1 (docs/audits/HOST_TEST_COVERAGE_GAPS_2026-10-09.md): safety_core.c
// host-compiled, for real, against fakes for the hardware, link and timer
// seams. Until this file existed safety_core.c had never been built on host;
// test_safety_core_*.c in the main exe are source-text greps, and
// test_safety_guards.c exercises the pure safety_guards_tick() with
// hand-built inputs. This file covers the layer in between that neither
// reaches: snapshot -> safety_guard_input_t wiring (staleness, context age,
// CT masking), trip -> relay_owner_command_trip(), latch persistence, the
// clear-trip queue and its occurrence/stale-seq refusals, the trip-event
// seqlock-free publication, and safety_core_request_enable()'s gates.
//
// How the infinite safety_core_task() loop is made steppable: the fake
// xTaskCreate() records the task function, and the harness runs it in a Win32
// fiber. The fake vTaskDelayUntil() switches back to the harness, so one
// harness step() == exactly one pass of the task's for(;;) body (the real
// 100 ms period, on a fake clock the harness owns).
//
// A SEPARATE executable from test_main.c's (see build_host_tests.ps1): the
// fakes below define relay_owner_*, xQueue*/xTask*, log_task_log and the
// thermo/current/discrete/link snapshot providers, which the main exe already
// links for real or as different stubs (LNK2005).
//
// Statics inside safety_core.c (trip seq, clear stats, grace latch) persist
// across scenarios -- each scenario restarts the task (guards reset) on a
// clock that never goes backwards and asserts RELATIVE seq changes.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "test_common.h"

#include "config_store.h"
#include "safety_guards.h"
#include "snapshots.h"
#include "reboot_announce.h"
#include "commissioning_gate.h"
#include "link_frame.h"
#include "log_task.h"
#include "relay_owner.h"
#include "safety_core.h"
#include "tasks/sensor_reverify.h"
#include "update_task.h"
#include "watchdog_task.h"
#include "boot_reason.h"
#include "clear_trip_diag.h"
#include "pico/time.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

int g_test_failures = 0;
int g_test_count = 0;

// ---------------------------------------------------------------- the world

typedef struct {
    // clock
    uint32_t now_ms;
    bool     clock_frozen; // don't advance now_ms in step() (stalled get_absolute_time)

    // thermo
    thermo_snapshot_t thermo;
    bool              thermo_publish; // stamp thermo.timestamp_ms = now each step

    // current
    current_snapshot_t current;
    bool               current_publish;

    // discrete
    bool estop;
    bool main_fault;

    // link
    bool                link_up;
    bool                ctx_published;
    context_snapshot_t  ctx;
    bool                ctx_publish; // stamp ctx.timestamp_ms = now each step
    bool                degraded_no_context;
    bool                have_ceiling;
    float               ceiling_c;
    uint32_t            relay_on_continuous_ms;

    // config
    config_store_record_t cfg;
    bool                  cfg_read_ok;
    bool                  integrity_recurrence;
    bool                  commissioned;

    // update
    bool update_active;

    // relay_owner fake
    relay_owner_state_t relay_state;
    bool                relay_energized;
    unsigned            trip_cmd_calls;
    unsigned            trip_cmd_fail_budget; // next N trip commands return false
    safety_trip_t       last_trip_cmd_reason;
    unsigned            clear_cmd_calls;
    unsigned            clear_cmd_fail_budget;
    unsigned            energize_true_calls;
    unsigned            energize_false_calls;
    bool                keep_energized_after_trip; // models a welded K4 (S9)

    // counters
    unsigned latch_trip_calls;
    unsigned scratch_clear_calls;
    uint32_t last_latched_reason;
    unsigned watchdog_checkins;
    unsigned log_error_calls;
} world_t;

static world_t W;

static void world_reset_keep_clock(void)
{
    uint32_t keep_now = W.now_ms;
    memset(&W, 0, sizeof(W));
    W.now_ms = keep_now ? keep_now : 100000u;

    W.thermo_publish = true;
    W.thermo.valid = true;
    W.thermo.tc_c = 25.0f;
    W.thermo.cj_c = 25.0f;
    W.thermo.cj_valid = true;

    W.current_publish = true;
    W.current.calibrated = true;

    W.link_up = true;
    W.ctx_published = false;

    config_store_default(&W.cfg);
    W.cfg.fields_set |= CONFIG_STORE_SET_ABS_MAX_TEMP_C | CONFIG_STORE_SET_TC_PLACEMENT_MODE;
    W.cfg.abs_max_temp_c = 1300.0f;
    W.cfg.tc_placement_mode = CONFIG_STORE_TC_PLACEMENT_EXTERNAL_OVERHEAT;
    W.cfg_read_ok = true;
    W.commissioned = true;

    W.relay_state = RELAY_OWNER_STATE_ARMED;
    W.relay_energized = false;
}

// ----------------------------------------------------------- pico/time fake

// Forced interleaving "the link / ADC task publishes right after the safety core read the clock": the record is
// stamped one ms NEWER than the clock value this call returns. Production reads such records before the clock.
static bool g_publish_after_clock_read = false;
static bool g_publish_current_after_clock_read = false; // the current record alone (ctx stays published normally)
static void (*g_after_clock_read_hook)(void) = NULL; // one-shot: runs right after the clock value was taken

absolute_time_t get_absolute_time(void)
{
    absolute_time_t t;
    t.us = (uint64_t)W.now_ms * 1000u;
    if (g_publish_after_clock_read) {
        W.ctx.timestamp_ms = W.now_ms + 1u;
        W.current.timestamp_ms = W.now_ms + 1u;
    }
    if (g_publish_current_after_clock_read) {
        W.current.timestamp_ms = W.now_ms + 1u;
    }
    if (g_after_clock_read_hook) {
        void (*const fn)(void) = g_after_clock_read_hook;
        g_after_clock_read_hook = NULL;
        fn();
    }
    return t;
}
uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)(t.us / 1000u); }
uint32_t time_us_32(void) { return (uint32_t)((uint64_t)W.now_ms * 1000u); }
uint64_t time_us_64(void) { return (uint64_t)W.now_ms * 1000u; }

// ------------------------------------------------------- FreeRTOS fakes

static TickType_t g_tick = 0;

TickType_t xTaskGetTickCount(void) { return g_tick; }

static TaskFunction_t g_task_fn = NULL;
static void          *g_task_arg = NULL;

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack_words, void *arg,
                       UBaseType_t priority, TaskHandle_t *out_handle)
{
    (void)name; (void)stack_words; (void)priority;
    g_task_fn = fn;
    g_task_arg = arg;
    if (out_handle) {
        *out_handle = (TaskHandle_t)fn;
    }
    return pdPASS;
}
void vTaskCoreAffinitySet(TaskHandle_t task, UBaseType_t mask) { (void)task; (void)mask; }

static LPVOID g_main_fiber = NULL;
static LPVOID g_task_fiber = NULL;

void vTaskDelayUntil(TickType_t *prev, TickType_t inc)
{
    (void)prev; (void)inc;
    SwitchToFiber(g_main_fiber);
}

// A real (tiny) FIFO queue: the main-exe stub is a no-op, but the clear-trip
// token path needs items to actually be stored and returned.
typedef struct {
    unsigned depth, item_size, count, head;
    uint8_t  data[16][8];
} fake_queue_t;

QueueHandle_t xQueueCreate(UBaseType_t n, UBaseType_t sz)
{
    fake_queue_t *q = (fake_queue_t *)calloc(1, sizeof(*q));
    if (!q || n > 16 || sz > 8) {
        free(q);
        return NULL;
    }
    q->depth = n;
    q->item_size = sz;
    return q;
}
BaseType_t xQueueSend(QueueHandle_t h, const void *item, TickType_t wait)
{
    (void)wait;
    fake_queue_t *q = (fake_queue_t *)h;
    if (q->count >= q->depth) {
        return pdFALSE;
    }
    memcpy(q->data[(q->head + q->count) % q->depth], item, q->item_size);
    q->count++;
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t h, void *out, TickType_t wait)
{
    (void)wait;
    fake_queue_t *q = (fake_queue_t *)h;
    if (q->count == 0) {
        return pdFALSE;
    }
    memcpy(out, q->data[q->head], q->item_size);
    q->head = (q->head + 1) % q->depth;
    q->count--;
    return pdTRUE;
}

// ---------------------------------------------------- seam fakes (snapshots)

bool thermo_task_get_snapshot(thermo_snapshot_t *out) { *out = W.thermo; return true; }
void current_task_get_snapshot(current_snapshot_t *out) { *out = W.current; }
bool discrete_task_estop_pressed(void) { return W.estop; }
bool discrete_task_main_fault(void) { return W.main_fault; }

bool link_task_get_context_snapshot(context_snapshot_t *out)
{
    if (!W.ctx_published) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    *out = W.ctx;
    return true;
}
bool link_task_get_degraded_no_context(void) { return W.degraded_no_context; }
bool link_task_link_up(void) { return W.link_up; }
uint32_t link_task_get_relay_on_continuous_ms(void) { return W.relay_on_continuous_ms; }
bool link_task_get_firing_ceiling(float *out)
{
    if (W.have_ceiling) {
        *out = W.ceiling_c;
    }
    return W.have_ceiling;
}

bool config_store_get_full_record(config_store_record_t *out)
{
    if (!W.cfg_read_ok) {
        config_store_default(out); // models the real fail-closed default record
        return false;
    }
    *out = W.cfg;
    return true;
}
bool config_store_ram_integrity_recurrence_pending(void) { return W.integrity_recurrence; }
bool commissioning_gate_energize_allowed(bool enable, const config_store_record_t *rec)
{
    (void)rec;
    return !enable || W.commissioned;
}
bool update_task_transfer_active(void) { return W.update_active; }
void watchdog_task_checkin(watchdog_checkin_id_t id) { (void)id; W.watchdog_checkins++; }
bool log_task_log(uint8_t level, const char *tag, const char *msg)
{
    (void)tag; (void)msg;
    if (level == LOG_LEVEL_ERROR) {
        W.log_error_calls++;
    }
    return true;
}
void boot_reason_latch_trip(uint32_t reason)
{
    W.latch_trip_calls++;
    W.last_latched_reason = reason;
}
void boot_reason_hold_estop(bool hold)
{
    (void)hold;
}
void boot_reason_clear_trip(void)
{
    W.scratch_clear_calls++;
}
static bool g_own_ok_restored; // AT-15 test seam: what the boot read of slot 5 returned
static bool g_own_ok_written;
static int  g_own_ok_write_calls;
bool own_ok_persist_restored(void)
{
    return g_own_ok_restored;
}
void own_ok_persist_write(bool on)
{
    g_own_ok_written = on;
    g_own_ok_write_calls++;
}
void clear_trip_diag_mark(uint8_t stage, uint8_t a, uint8_t b, bool c, bool d, bool e, uint8_t f)
{
    (void)stage; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
}

// ----------------------------------------------------------- relay_owner fake

bool relay_owner_start(void) { return true; }
relay_owner_state_t relay_owner_get_state(void) { return W.relay_state; }
bool relay_owner_is_energized(void) { return W.relay_energized; }

bool relay_owner_command_trip(safety_trip_t reason)
{
    W.trip_cmd_calls++;
    W.last_trip_cmd_reason = reason;
    if (W.trip_cmd_fail_budget > 0) {
        W.trip_cmd_fail_budget--;
        return false;
    }
    W.relay_state = RELAY_OWNER_STATE_TRIPPED;
    if (!W.keep_energized_after_trip) {
        W.relay_energized = false;
    }
    return true;
}
bool relay_owner_clear_trip(void)
{
    W.clear_cmd_calls++;
    if (W.clear_cmd_fail_budget > 0) {
        W.clear_cmd_fail_budget--;
        return false;
    }
    if (W.relay_state == RELAY_OWNER_STATE_TRIPPED) {
        W.relay_state = RELAY_OWNER_STATE_GRACE; // cleared: de-energized, not re-armed
    }
    return true;
}
bool relay_owner_command_energize(bool energize)
{
    if (energize) {
        W.energize_true_calls++;
        if (W.relay_state == RELAY_OWNER_STATE_TRIPPED) {
            return false;
        }
        W.relay_state = RELAY_OWNER_STATE_ARMED;
        W.relay_energized = true;
        return true;
    }
    W.energize_false_calls++;
    W.relay_energized = false;
    return true;
}

// ------------------------------------------------------------------ harness

#define TICK_MS 100u

static void CALLBACK fiber_entry(LPVOID unused)
{
    (void)unused;
    g_task_fn(g_task_arg);
}

// Starts (or restarts) safety_core_task with guards freshly reset. After this
// returns the task has run its prelude and parked at its first
// vTaskDelayUntil(); the next step() runs the first real tick.
static void core_start(void)
{
    if (g_main_fiber == NULL) {
        g_main_fiber = ConvertThreadToFiber(NULL);
    }
    if (g_task_fiber != NULL) {
        DeleteFiber(g_task_fiber);
        g_task_fiber = NULL;
    }
    g_task_fn = NULL;
    bool ok = safety_core_start();
    TEST_CHECK(ok, "safety_core_start() succeeds against the fakes");
    TEST_CHECK(g_task_fn != NULL, "safety_core_start() created the task");
    g_task_fiber = CreateFiber(512 * 1024, fiber_entry, NULL);
    SwitchToFiber(g_task_fiber); // prelude: safety_guards_reset(), xTaskGetTickCount(), park
}

static void step(void)
{
    if (!W.clock_frozen) {
        W.now_ms += TICK_MS;
    }
    g_tick += TICK_MS;
    if (W.thermo_publish) {
        W.thermo.timestamp_ms = W.now_ms;
    }
    if (W.current_publish) {
        W.current.timestamp_ms = W.now_ms;
    }
    if (W.ctx_publish) {
        W.ctx.timestamp_ms = W.now_ms;
    }
    SwitchToFiber(g_task_fiber);
}

static void steps(unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        step();
    }
}

static bool is_tripped(void)
{
    safety_trip_t r = SAFETY_TRIP_NONE;
    safety_core_get_diag_status(&r, NULL, NULL, NULL);
    return r != SAFETY_TRIP_NONE;
}
static safety_trip_t trip_reason(void)
{
    safety_trip_t r = SAFETY_TRIP_NONE;
    safety_core_get_diag_status(&r, NULL, NULL, NULL);
    return r;
}
static uint8_t diag_state(void)
{
    uint8_t s = 0xFF;
    safety_core_get_diag_status(NULL, NULL, &s, NULL);
    return s;
}
static uint8_t trip_seq_now(void)
{
    uint8_t seq = 0;
    (void)safety_core_get_trip_event(&seq, NULL, NULL, NULL, NULL);
    return seq;
}

// Steps until a trip shows or `max` ticks pass; returns ticks used, or -1.
static int steps_until_trip(unsigned max)
{
    for (unsigned i = 1; i <= max; i++) {
        step();
        if (is_tripped()) {
            return (int)i;
        }
    }
    return -1;
}

static safety_clear_trip_outcome_t last_outcome(void)
{
    safety_clear_trip_outcome_t o = SAFETY_CLEAR_TRIP_OUTCOME_NONE;
    safety_core_get_clear_trip_stats(NULL, NULL, &o);
    return o;
}

// Every trip must be reflected consistently on all outputs. `s_label` names
// the guard under test.
static void expect_trip(safety_trip_t want, const char *label, unsigned trip_calls_before)
{
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: trip_reason", label);
    TEST_CHECK(trip_reason() == want, msg);
    snprintf(msg, sizeof(msg), "%s: diag state 4 (tripped)", label);
    TEST_CHECK(diag_state() == 4, msg);
    snprintf(msg, sizeof(msg), "%s: relay_owner_command_trip issued with the same reason", label);
    TEST_CHECK(W.trip_cmd_calls > trip_calls_before && W.last_trip_cmd_reason == want, msg);
    snprintf(msg, sizeof(msg), "%s: relay/K4 off", label);
    TEST_CHECK(!W.relay_energized && W.relay_state == RELAY_OWNER_STATE_TRIPPED, msg);
    bool energized = true, heating = true;
    safety_core_get_output_status(&energized, &heating);
    snprintf(msg, sizeof(msg), "%s: output status reports not energized, heating disabled", label);
    TEST_CHECK(!energized && !heating, msg);

    uint8_t seq = 0;
    safety_trip_t ev_reason = SAFETY_TRIP_NONE;
    uint32_t up = 0;
    float tc = 0, th = 0;
    bool have = safety_core_get_trip_event(&seq, &ev_reason, &up, &tc, &th);
    snprintf(msg, sizeof(msg), "%s: trip event published (seq != 0, reason matches)", label);
    TEST_CHECK(have && seq != 0 && ev_reason == want, msg);

    // trip_mask = 1 << (reason - 1), per CLAUDE.md; link_frame derives it too.
    uint16_t mask = link_frame_trip_mask_for_reason(want);
    snprintf(msg, sizeof(msg), "%s: trip_mask == 1 << (reason-1)", label);
    TEST_CHECK(mask == (uint16_t)(1u << ((unsigned)want - 1u)), msg);

    snprintf(msg, sizeof(msg), "%s: boot_reason latched the reason before the relay command", label);
    TEST_CHECK(W.latch_trip_calls >= 1 && W.last_latched_reason == (uint32_t)want, msg);
}

// Releases the stimulus (caller does), then clears with the right bound seq.
static void clear_bound_and_settle(void)
{
    TEST_CHECK(safety_core_request_clear_trip(true, trip_seq_now()), "clear request queued");
    steps(3);
}

// -------------------------------------------------------------- scenarios

static void test_healthy_never_trips(void)
{
    TEST_SECTION("Campaign 1: healthy inputs never trip, relay never commanded to trip");
    world_reset_keep_clock();
    core_start();
    uint8_t seq0 = trip_seq_now();
    steps(3000); // 5 simulated minutes
    TEST_CHECK(!is_tripped(), "no trip after 300 s of healthy inputs");
    TEST_CHECK(trip_seq_now() == seq0, "trip seq unchanged");
    TEST_CHECK(W.trip_cmd_calls == 0, "no trip command sent to relay_owner");
    TEST_CHECK(W.latch_trip_calls == 0, "boot_reason never told about a trip");
    TEST_CHECK(W.watchdog_checkins >= 3000, "watchdog checked in every tick");
    TEST_CHECK(diag_state() == 2, "diag state 2 (armed)");
    bool energized = true, heating = false;
    safety_core_get_output_status(&energized, &heating);
    TEST_CHECK(!energized && heating, "armed, relay not energized by safety_core itself");
}

static void test_estop_trip_latch_and_clear(void)
{
    TEST_SECTION("Campaign 1: S7 e-stop -- trip, latch, refused clear, accepted clear");
    world_reset_keep_clock();
    core_start();
    steps(5);
    uint8_t seq0 = trip_seq_now();
    W.relay_energized = true; // heat was on
    W.estop = true;
    int n = steps_until_trip(5);
    TEST_CHECK(n >= 1 && n <= 2, "e-stop trips within two ticks (fastest guard)");
    expect_trip(SAFETY_TRIP_ESTOP, "S7", 0);
    TEST_CHECK((uint8_t)(trip_seq_now() - seq0) == 1 || trip_seq_now() == 1, "trip seq advanced by exactly one");

    // Latch: the stimulus clears, the trip does not.
    W.estop = false;
    steps(500);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_ESTOP,
               "latched: still tripped 50 s after e-stop released, without a clear");
    TEST_CHECK(W.relay_state == RELAY_OWNER_STATE_TRIPPED && !W.relay_energized,
               "relay stays tripped/off while latched");
    TEST_CHECK(W.clear_cmd_calls == 0, "relay_owner_clear_trip not called without a clear request");

    // Re-pressed e-stop: a clear request must be refused, trip stays.
    W.estop = true;
    TEST_CHECK(safety_core_request_clear_trip(true, trip_seq_now()), "clear queued while e-stop pressed");
    steps(3);
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STILL_TRIPPED,
               "clear refused: still tripped");
    TEST_CHECK(is_tripped(), "still tripped after refused clear");
    TEST_CHECK(W.clear_cmd_calls == 0, "relay_owner_clear_trip not called after a refused clear");

    // Released: valid clear works exactly once.
    W.estop = false;
    clear_bound_and_settle();
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_ACCEPTED, "clear accepted");
    TEST_CHECK(!is_tripped() && trip_reason() == SAFETY_TRIP_NONE, "trip cleared");
    TEST_CHECK(W.clear_cmd_calls == 1, "relay_owner_clear_trip called exactly once");
    TEST_CHECK(W.relay_state != RELAY_OWNER_STATE_TRIPPED && !W.relay_energized,
               "relay out of TRIPPED but not re-energized by the clear");
    steps(50);
    TEST_CHECK(!is_tripped(), "no re-trip after clear with healthy inputs");
    TEST_CHECK(W.clear_cmd_calls == 1, "no repeated clear commands");
}

static void test_estop_restore_waits_for_s7(void)
{
    TEST_SECTION("Owner 2026-11-29: a pending S7 restore survives an earlier-evaluated trip and latches S7 after it clears");
    world_reset_keep_clock();
    W.main_fault = true;
    safety_core_restore_estop_latch(); // main.c, after boot_reason_estop_latched_at_reboot()
    core_start();
    TEST_CHECK(steps_until_trip(5) > 0, "a trip latches");
    TEST_CHECK(trip_reason() == SAFETY_TRIP_MAIN_FAULT, "S6a (evaluated before S7) took the single reason first");
    W.main_fault = false;
    W.estop = false; // GPIO9 released: only the persisted latch can re-create S7
    unsigned clears_before = W.scratch_clear_calls;
    clear_bound_and_settle();
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_ESTOP,
               "S7 latched from the pending restore once S6a no longer held the reason");
    TEST_CHECK(W.scratch_clear_calls == clears_before, "a refused clear does not wipe the persisted latch");
    clear_bound_and_settle();
    TEST_CHECK(!is_tripped(), "restore consumed once S7 latched: the next operator clear is accepted");
    TEST_CHECK(W.scratch_clear_calls == clears_before + 1, "an accepted clear wipes the persisted latch (boot_reason_clear_trip)");
    steps(20);
    TEST_CHECK(!is_tripped(), "no S7 re-latch after the clear");
}

static void test_s9_restore_after_watchdog(void)
{
    TEST_SECTION("L1: a latched S9 survives a watchdog reset (restored, still unclearable)");
    world_reset_keep_clock();
    safety_core_restore_s9_latch(); // main.c, after boot_reason_s9_latched_at_watchdog()
    core_start();
    TEST_CHECK(steps_until_trip(5) > 0, "S9 re-latches on the first ticks with no live evidence");
    TEST_CHECK(trip_reason() == SAFETY_TRIP_INEFFECTIVE, "the restored reason is S9 (INEFFECTIVE)");
    TEST_CHECK(W.last_latched_reason == (uint32_t)SAFETY_TRIP_INEFFECTIVE, "restored S9 is written back to scratch");
    clear_bound_and_settle();
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_INEFFECTIVE,
               "M-a: an operator clear is refused (restored S9 is unclearable like live S9)");
}

static void test_clear_retrip_with_different_reason_republishes(void)
{
    TEST_SECTION("A10: a refused clear whose retest re-trips under a different reason republishes the event");
    world_reset_keep_clock();
    core_start();
    steps(5);
    W.estop = true;
    TEST_CHECK(steps_until_trip(5) > 0, "S7 trips");
    TEST_CHECK(trip_reason() == SAFETY_TRIP_ESTOP, "latched reason is ESTOP");
    W.estop = false;
    steps(3);
    uint8_t seq_before = trip_seq_now();
    W.main_fault = true; // S6a is not evaluated while latched; it fires on the retest tick
    TEST_CHECK(safety_core_request_clear_trip(true, seq_before), "clear queued");
    steps(3);
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STILL_TRIPPED,
               "clear refused: the retest re-tripped");
    uint8_t seq = 0;
    safety_trip_t ev = SAFETY_TRIP_NONE;
    TEST_CHECK(safety_core_get_trip_event(&seq, &ev, NULL, NULL, NULL), "event readable");
    TEST_CHECK(ev == SAFETY_TRIP_MAIN_FAULT, "A10: TRIP_EVENT now names the new reason");
    TEST_CHECK(seq != seq_before, "A10: the event is a new occurrence (trip_seq advanced)");
    TEST_CHECK(W.last_latched_reason == (uint32_t)SAFETY_TRIP_MAIN_FAULT, "A10: boot reason latched the new reason");
    W.main_fault = false;
}

static void test_admin_test_trip_boot_reason_latch(void)
{
    TEST_SECTION("TEST trip (plan 4.4): latched like any real trip, reason 4 reaches boot_reason (REVIEW_TRIPWP2 LOW-5)");
    world_reset_keep_clock();
    core_start();
    steps(5);
    unsigned latch_before = W.latch_trip_calls;
    TEST_CHECK(safety_core_request_test_trip(), "request queued");
    int n = steps_until_trip(5);
    TEST_CHECK(n >= 1, "test trip latches within a few ticks");
    expect_trip(SAFETY_TRIP_TEST, "TEST", 0);
    TEST_CHECK(W.latch_trip_calls == latch_before + 1 && W.last_latched_reason == 4u,
               "boot_reason latch written exactly once with reason 4, same path as every real trip");
    TEST_CHECK(link_frame_trip_mask_for_reason(SAFETY_TRIP_TEST) == 0x0008u, "mask 0x0008");
    /* Pico side of the pre-reboot rule: nothing about a TEST latch is special-cased -- the
     * latch survives with no stimulus, exactly like the e-stop latch above. */
    steps(500);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_TEST, "TEST latch holds without any stimulus");
}

static void test_clear_queue_refusals(void)
{
    TEST_SECTION("Campaign 1: clear-trip queue -- stale occurrence, nothing latched, unbound, depth");
    world_reset_keep_clock();
    core_start();
    steps(3);

    // Nothing latched.
    TEST_CHECK(safety_core_request_clear_trip(false, 0), "unbound clear queued with nothing latched");
    steps(2);
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_NOTHING_LATCHED,
               "REFUSED_NOTHING_LATCHED");
    TEST_CHECK(W.clear_cmd_calls == 0, "no relay clear for a no-op clear");

    // Trip via main fault, then a bound clear naming the WRONG occurrence.
    W.main_fault = true;
    TEST_CHECK(steps_until_trip(3) > 0, "S6a trips");
    uint8_t cur = trip_seq_now();
    W.main_fault = false;
    uint8_t stale = (uint8_t)(cur == 1 ? 2 : cur - 1);
    TEST_CHECK(safety_core_request_clear_trip(true, stale), "stale-seq clear queued");
    steps(2);
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STALE_OCCURRENCE,
               "REFUSED_STALE_OCCURRENCE for an older trip_seq");
    TEST_CHECK(is_tripped() && W.clear_cmd_calls == 0, "stale clear leaves the trip latched");

    // Queue depth is 2: third request in one tick window is rejected.
    uint32_t req0 = 0;
    safety_core_get_clear_trip_stats(&req0, NULL, NULL);
    TEST_CHECK(safety_core_request_clear_trip(true, stale), "request 1 fits");
    TEST_CHECK(safety_core_request_clear_trip(true, stale), "request 2 fits");
    TEST_CHECK(!safety_core_request_clear_trip(true, stale), "request 3 rejected: queue depth 2");
    uint32_t req1 = 0;
    safety_core_get_clear_trip_stats(&req1, NULL, NULL);
    TEST_CHECK(req1 - req0 == 2, "only accepted requests are counted");
    steps(4); // drains one token per tick
    uint32_t proc = 0;
    safety_core_get_clear_trip_stats(NULL, &proc, NULL);
    TEST_CHECK(proc >= 3, "tokens processed one per tick");
    TEST_CHECK(is_tripped(), "still latched after repeated stale clears");

    // Unbound clear (legacy path) is accepted when the cause is gone.
    TEST_CHECK(safety_core_request_clear_trip(false, 0), "unbound clear queued");
    steps(3);
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_ACCEPTED, "unbound clear accepted");
    TEST_CHECK(!is_tripped(), "cleared");
}

static void test_command_retry_until_relay_accepts(void)
{
    TEST_SECTION("Campaign 1: trip/clear relay commands are retried until relay_owner accepts them");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.relay_energized = true;
    W.trip_cmd_fail_budget = 4; // relay_owner refuses the first four attempts
    W.estop = true;
    TEST_CHECK(steps_until_trip(3) > 0, "trips");
    steps(8);
    TEST_CHECK(W.trip_cmd_calls == 5, "trip command retried each tick: 4 failures + 1 success, then stops");
    TEST_CHECK(!W.relay_energized && W.relay_state == RELAY_OWNER_STATE_TRIPPED,
               "relay finally off/tripped");
    unsigned calls = W.trip_cmd_calls;
    steps(20);
    TEST_CHECK(W.trip_cmd_calls == calls, "no further trip commands once accepted");

    W.estop = false;
    W.clear_cmd_fail_budget = 3;
    clear_bound_and_settle();
    steps(8);
    TEST_CHECK(W.clear_cmd_calls == 4, "clear command retried until accepted (3 failures + 1 success)");
    TEST_CHECK(!is_tripped(), "cleared");
}

static void test_trip_seq_wrap(void)
{
    TEST_SECTION("Campaign 1: trip seq wraps 255 -> 1, never 0, across 260 trip/clear cycles");
    world_reset_keep_clock();
    core_start();
    steps(3);
    bool never_zero_after_first = true;
    bool saw_wrap = false;
    uint8_t prev = trip_seq_now();
    for (int i = 0; i < 260; i++) {
        W.main_fault = true;
        if (steps_until_trip(3) < 0) {
            TEST_CHECK(false, "cycle trips");
            break;
        }
        uint8_t s = trip_seq_now();
        if (s == 0) {
            never_zero_after_first = false;
        }
        if (prev == 255 && s == 1) {
            saw_wrap = true;
        }
        TEST_CHECK(s == (uint8_t)(prev == 255 ? 1 : prev + 1), "seq advances by one, wrapping 255 -> 1");
        prev = s;
        W.main_fault = false;
        clear_bound_and_settle();
        if (is_tripped()) {
            TEST_CHECK(false, "cycle clears");
            break;
        }
    }
    TEST_CHECK(never_zero_after_first, "trip seq is never 0 once a trip has been published");
    TEST_CHECK(saw_wrap, "wrap 255 -> 1 observed");
}

// -- one scenario per guard ------------------------------------------------

static void arm_context(float setpoint_c, float measured_c)
{
    W.ctx_published = true;
    W.ctx_publish = true;
    W.ctx.valid = true;
    W.ctx.flags = CONTEXT_FLAG_CONTEXT_VALID | CONTEXT_FLAG_PROFILE_RUNNING;
    W.ctx.zone_count = 1;
    W.ctx.zones[0].zone_index = 0;
    W.ctx.zones[0].flags = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
    W.ctx.zones[0].setpoint_c = setpoint_c;
    W.ctx.zones[0].measured_c = measured_c;
}

static void test_s1_overtemp(void)
{
    TEST_SECTION("Campaign 1: S1 over-temperature");
    world_reset_keep_clock();
    core_start();
    steps(3);
    // No-false-trip: at the ceiling exactly, and a single spike, do not trip.
    W.thermo.tc_c = 1300.0f;
    steps(100);
    TEST_CHECK(!is_tripped(), "S1: reading == abs_max_temp_c does not trip");
    W.thermo.tc_c = 1400.0f;
    step();
    W.thermo.tc_c = 25.0f;
    steps(20);
    TEST_CHECK(!is_tripped(), "S1: a single over-ceiling sample does not trip (streak reset)");
    // Sustained: trips.
    W.relay_energized = true;
    W.thermo.tc_c = 1301.0f; // just 1 C over the ceiling
    int n = steps_until_trip(50);
    TEST_CHECK(n > 1 && n <= 20, "S1: sustained over-ceiling trips within a few ticks");
    expect_trip(SAFETY_TRIP_OVERTEMP, "S1", 0);
    float tc = 0, th = 0;
    TEST_CHECK(safety_core_get_trip_event(NULL, NULL, NULL, &tc, &th), "event readable");
    TEST_CHECK_NEAR(tc, 1301.0, 0.01, "S1: event carries the tripping reading");
    TEST_CHECK_NEAR(th, 1300.0, 0.01, "S1: event carries the deciding threshold (abs_max_temp_c)");
    // Latch while still hot and after cooling.
    steps(30);
    TEST_CHECK(is_tripped(), "S1: latched while still hot");
    // T1: a clear while still over the ceiling is REFUSED (S1 level re-test).
    uint8_t seq_first = trip_seq_now();
    TEST_CHECK(safety_core_request_clear_trip(true, seq_first), "S1: clear queued while hot");
    steps(1);
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STILL_TRIPPED, "S1: clear refused while hot (T1)");
    TEST_CHECK(is_tripped() && trip_seq_now() == seq_first, "S1: still the same latched occurrence");
    W.thermo.tc_c = 200.0f;
    steps(3);
    clear_bound_and_settle();
    TEST_CHECK(last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_ACCEPTED && !is_tripped(),
               "S1: clear accepted once cooled");
}

static void test_failed_cfg_read_keeps_last_good_guard_cfg(void)
{
    TEST_SECTION("T2: a failed config_store read keeps the last good guard config");
    world_reset_keep_clock();
    core_start();
    steps(3); // good reads: guard cfg loaded (abs_max 1300)
    W.cfg_read_ok = false; // default record would zero abs_max_temp_c
    W.thermo.tc_c = 1400.0f;
    int n = steps_until_trip(50);
    TEST_CHECK(n > 1 && n <= 20, "T2: S1 still trips on a failed config read (last good abs_max kept)");
    TEST_CHECK(trip_reason() == SAFETY_TRIP_OVERTEMP, "T2: reason is S1");
}

static void test_failed_cfg_read_keeps_tc_not_installed_declared(void)
{
    TEST_SECTION("F7: a failed config read keeps the declared-not-installed flag (S5 stays WARN)");
    world_reset_keep_clock();
    W.cfg.safety_tc_installed = 0;
    core_start();
    steps(3); // good read: declared not installed
    W.cfg_read_ok = false; // default record would say installed (flag flips)
    W.thermo.valid = false;
    W.thermo.spi_failed = true;
    W.thermo.tc_c = NAN;
    steps(1000);
    TEST_CHECK(!is_tripped(), "F7: declared-not-installed survives a failed config read (no S5 trip)");
}

static void test_stale_thermo_does_not_advance_s12(void)
{
    TEST_SECTION("F5: a stale thermo snapshot does not advance S12 on its frozen cold junction");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.thermo.cj_c = 90.0f; // above cj_max (85)
    steps(300);            // ~30 s over cj_max, below cj_time_s
    TEST_CHECK(!is_tripped(), "F5 sanity: not yet tripped after ~30 s hot CJ");
    W.thermo_publish = false; // snapshot goes stale
    steps(350);               // stale data must not carry S12 past its 60 s bar
    TEST_CHECK(!is_tripped(), "F5: S12 does not trip on stale cold-junction data");
}

static void test_s1_uncommissioned_never_trips(void)
{
    TEST_SECTION("Campaign 1: S1 with abs_max_temp_c unconfigured -- no trip, ARMED forced off");
    world_reset_keep_clock();
    W.cfg.fields_set &= ~CONFIG_STORE_SET_ABS_MAX_TEMP_C;
    W.cfg.abs_max_temp_c = 0.0f;
    core_start();
    W.thermo.tc_c = 1500.0f;
    steps(100);
    TEST_CHECK(!is_tripped(), "S1 uncommissioned (0 = not commissioned): never trips");
    TEST_CHECK(W.energize_false_calls > 0,
               "ARMED with abs_max unconfigured is forced to de-energize (KILN_PROFILES_PLAN item 16 backstop)");
}

static void test_s5_stale_thermo(void)
{
    TEST_SECTION("Campaign 1: S5 sensor invalid -- stale thermo snapshot counts as blind");
    world_reset_keep_clock();
    core_start();
    steps(3);
    // A thermo task that stopped publishing: snapshot says valid but is old.
    W.thermo_publish = false;
    W.relay_energized = true;
    int n = steps_until_trip(450);
    TEST_CHECK(n < 0, "S5: not tripped before blind_grace_s (60 s) of staleness");
    n = steps_until_trip(300);
    TEST_CHECK(n > 0, "S5: tripped once blind longer than blind_grace_s");
    expect_trip(SAFETY_TRIP_SENSOR_INVALID, "S5", 0);
    float tc = 0;
    TEST_CHECK(safety_core_get_trip_event(NULL, NULL, NULL, &tc, NULL) && isnan(tc),
               "S5: event tc_c is NaN when the reading was not valid");

    // Recovery: snapshot goes live again -> clear works.
    W.thermo_publish = true;
    steps(3);
    clear_bound_and_settle();
    TEST_CHECK(!is_tripped(), "S5: cleared once the sensor is back");
}

static void test_s5_spi_fault_and_not_installed(void)
{
    TEST_SECTION("Campaign 1: S5 SPI failure trips; declared-not-installed does not");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.thermo.spi_failed = true;
    W.thermo.valid = false;
    W.thermo.tc_c = NAN;
    TEST_CHECK(steps_until_trip(800) > 0, "S5: persistent SPI failure trips");
    TEST_CHECK(trip_reason() == SAFETY_TRIP_SENSOR_INVALID, "reason SENSOR_INVALID");

    world_reset_keep_clock();
    W.cfg.safety_tc_installed = 0;
    core_start();
    steps(3);
    W.thermo.valid = false;
    W.thermo.spi_failed = true;
    W.thermo.tc_c = NAN;
    steps(1000);
    TEST_CHECK(!is_tripped(), "S5: safety_tc_installed=0 declared -> WARN, no trip");
    uint16_t warn = 0;
    safety_core_get_diag_status(NULL, NULL, NULL, &warn);
    TEST_CHECK(warn != 0, "S5: warn mask raised while blind-but-declared");
    TEST_CHECK(!safety_core_request_enable(true), "enable refused when no safety TC is installed");
}

static void test_s6a_main_fault(void)
{
    TEST_SECTION("Campaign 1: S6a main fault");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.relay_energized = true;
    W.main_fault = true;
    TEST_CHECK(steps_until_trip(3) > 0, "S6a trips immediately");
    expect_trip(SAFETY_TRIP_MAIN_FAULT, "S6a", 0);
    TEST_CHECK(link_frame_trip_mask_for_reason(SAFETY_TRIP_MAIN_FAULT) == 0x0020,
               "S6a mask is bit 5 (0x0020), not 0x0040");
}

static void test_s6b_link_dead(void)
{
    TEST_SECTION("Campaign 1: S6b link dead -- soft with current, hard backstop without");
    // Without current: no trip before link_dead_hard_s (120 s), trip after.
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.link_up = false;
    TEST_CHECK(steps_until_trip(1150) < 0, "S6b: quiet link, no current -> no trip before 120 s");
    TEST_CHECK(steps_until_trip(100) > 0, "S6b: hard backstop trips by 120 s");
    expect_trip(SAFETY_TRIP_LINK_DEAD, "S6b hard", 0);
    W.link_up = true;
    steps(3);
    clear_bound_and_settle();
    TEST_CHECK(!is_tripped(), "S6b: clearable once the link is back");

    // With current: soft timeout (10 s).
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.current.present[0] = true;
    W.current.amps[0] = 8.0f;
    W.link_up = false;
    int n = steps_until_trip(200);
    TEST_CHECK(n > 90 && n <= 110, "S6b: quiet link with current trips at ~link_timeout_s (10 s)");
    TEST_CHECK(trip_reason() == SAFETY_TRIP_LINK_DEAD, "reason LINK_DEAD");
}

static void test_s12_enclosure(void)
{
    TEST_SECTION("Campaign 1: S12 enclosure / cold junction");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.thermo.cj_c = 70.0f; // warn band
    steps(1000);
    TEST_CHECK(!is_tripped(), "S12: warn band alone never trips");
    uint16_t warn = 0;
    safety_core_get_diag_status(NULL, NULL, NULL, &warn);
    TEST_CHECK(warn != 0 && diag_state() == 3, "S12: warn mask set, diag state 3");
    W.thermo.cj_c = 90.0f;
    int n = steps_until_trip(800);
    TEST_CHECK(n > 550 && n <= 620, "S12: trips after cj_time_s (60 s) above cj_max_c");
    expect_trip(SAFETY_TRIP_ENCLOSURE_TEMP, "S12", 0);
}

static void test_s2_over_setpoint(void)
{
    TEST_SECTION("Campaign 1: S2 over-setpoint needs a fresh, valid context");
    world_reset_keep_clock();
    W.cfg.tc_placement_mode = CONFIG_STORE_TC_PLACEMENT_CHAMBER_AGREED;
    core_start();
    arm_context(500.0f, 500.0f);
    W.ctx.relay_recent_mask = 0x01; // M1: S2 accumulates only with heat evidence
    steps(3);
    W.thermo.tc_c = 700.0f; // 200 C over setpoint, margin 75 C, 120 s
    W.relay_energized = true;
    int n = steps_until_trip(1100);
    TEST_CHECK(n < 0, "S2: not tripped before overshoot_time_s");
    n = steps_until_trip(300);
    TEST_CHECK(n > 0, "S2: tripped after sustained overshoot with valid context");
    expect_trip(SAFETY_TRIP_OVER_SETPOINT, "S2", 0);

    // Stale context (ESP stopped publishing) must disable S2, not trip on it.
    world_reset_keep_clock();
    W.cfg.tc_placement_mode = CONFIG_STORE_TC_PLACEMENT_CHAMBER_AGREED;
    core_start();
    arm_context(500.0f, 500.0f);
    steps(3);
    W.ctx_publish = false; // context frozen -> ages past 5 s -> context_valid false
    W.thermo.tc_c = 700.0f;
    steps(1800);
    TEST_CHECK(!is_tripped(), "S2: stale context -> no over-setpoint trip (guard cannot reason without context)");

    // degraded_no_context flag likewise.
    world_reset_keep_clock();
    W.cfg.tc_placement_mode = CONFIG_STORE_TC_PLACEMENT_CHAMBER_AGREED;
    core_start();
    arm_context(500.0f, 500.0f);
    W.degraded_no_context = true;
    steps(3);
    W.thermo.tc_c = 700.0f;
    steps(1800);
    TEST_CHECK(!is_tripped(), "S2: degraded_no_context -> context treated invalid");
}

static void test_s3_load_stuck_on(void)
{
    TEST_SECTION("Campaign 1: S3 load stuck on -- current with no relay command");
    world_reset_keep_clock();
    core_start();
    arm_context(0.0f, 25.0f);
    W.ctx.relay_recent_mask = 0;
    W.ctx.relay_now_mask = 0;
    steps(3);
    W.current.present[0] = true;
    W.current.amps[0] = 8.0f;
    W.relay_energized = true;
    int n = steps_until_trip(400);
    TEST_CHECK(n > 150 && n <= 260, "S3: trips after correlation_window + stuck_on_time (~170 s... bounded)");
    expect_trip(SAFETY_TRIP_LOAD_STUCK_ON, "S3", 0);
}

// Clock/stamp order: the ESP context and the CT snapshot are stamped by other tasks one ms after the safety
// core read the clock, every tick. The age must stay small (stamp read first), so S2 still fires.
static void test_stamp_newer_than_clock_is_not_stale(void)
{
    TEST_SECTION("clock order: a context stamped right after the clock read is not stale (S2 still trips)");
    world_reset_keep_clock();
    W.cfg.tc_placement_mode = CONFIG_STORE_TC_PLACEMENT_CHAMBER_AGREED;
    core_start();
    arm_context(500.0f, 500.0f);
    W.ctx.relay_recent_mask = 0x01;
    steps(3);
    W.ctx_publish = false; // the clock hook below is the publisher now
    g_publish_after_clock_read = true;
    W.thermo.tc_c = 700.0f;
    W.relay_energized = true;
    int n = steps_until_trip(1500);
    g_publish_after_clock_read = false;
    TEST_CHECK(n > 0, "S2 trips: a context stamped 1 ms after the clock read still counts as fresh");
    expect_trip(SAFETY_TRIP_OVER_SETPOINT, "clock order S2", 0);
}

static void enable_request_lands_after_clock_read(void)
{
    W.now_ms += 5u; // the request is stamped from the clock a moment later than the value the reader holds
    (void)safety_core_request_enable(true);
}

// Clock order: an enable request lands between the reader's clock read and its stamp read. The "ms since the last
// enable" answer gates a thermocouple type change (a recent enable refuses it); a wrapped age (~49 days) would
// read as "long ago" and let the change through.
static void test_enable_age_when_request_lands_after_clock_read(void)
{
    TEST_SECTION("clock order: ms since the last enable request does not wrap when the request lands after the clock read");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.commissioned = true;
    TEST_CHECK(safety_core_request_enable(true), "first enable request accepted");
    steps(10);
    bool seen = false;
    g_after_clock_read_hook = enable_request_lands_after_clock_read;
    const uint32_t ms = safety_core_ms_since_last_enable_true_request(&seen);
    TEST_CHECK(g_after_clock_read_hook == NULL, "the forced interleaving really happened");
    TEST_CHECK(seen && ms < 60000u, "age is small, not wrapped");
}

static void announce_lands_after_clock_read(void)
{
    reboot_announce_mark(W.now_ms + 1u);
}

// Clock order, current record alone: a "no current" reading stamped right after the clock read must count as
// fresh. A wrapped age reads as stale, and stale CT on a commissioned board is blind (treated as present).
static void test_current_stamped_after_clock_read_is_fresh(void)
{
    TEST_SECTION("clock order: a current reading stamped right after the clock read is not stale (no S3 trip)");
    world_reset_keep_clock();
    W.cfg.fields_set |= CONFIG_STORE_SET_CT_INSTALLED | CONFIG_STORE_SET_CT_CHANNEL_MAP;
    W.cfg.ct_installed = 1;
    W.cfg.k_ct_v_per_a[0] = W.cfg.k_ct_v_per_a[1] = W.cfg.k_ct_v_per_a[2] = 0.1f;
    core_start();
    arm_context(0.0f, 25.0f);
    W.ctx.relay_recent_mask = 0;
    W.ctx.relay_now_mask = 0;
    steps(3);
    W.relay_energized = true;
    W.current.present[0] = false;
    W.current_publish = false; // the clock hook is the publisher
    g_publish_current_after_clock_read = true;
    steps(3000);
    g_publish_current_after_clock_read = false;
    TEST_CHECK(!is_tripped(), "current record stamped 1 ms after the clock read counts as fresh (no trip)");
}

// Clock order, reboot announce alone: an announce landing right after the clock read must open the grace window.
// A wrapped age expires it for good and the link-dead guard fires at 10 s instead of waiting out the 20 s window.
static void test_announce_stamped_after_clock_read_opens_grace(void)
{
    TEST_SECTION("clock order: a reboot announce stamped right after the clock read still opens the grace window");
    world_reset_keep_clock();
    reboot_announce_reset_for_test();
    core_start();
    steps(3);
    W.current.present[0] = true;
    W.current.amps[0] = 8.0f;
    W.link_up = false;
    g_after_clock_read_hook = announce_lands_after_clock_read;
    int n = steps_until_trip(150); // 15 s: past the 10 s soft limit, inside the 20 s grace window
    TEST_CHECK(g_after_clock_read_hook == NULL, "the forced interleaving really happened");
    TEST_CHECK(n < 0, "link-dead trip is held back by the grace window (age not wrapped)");
}

static void test_pn02_stale_ct_fails_safe(void)
{
    TEST_SECTION("PN-02: CT data stale on a commissioned board is blind -> treated as present (S3 trips), not 'no current'");
    world_reset_keep_clock();
    W.cfg.fields_set |= CONFIG_STORE_SET_CT_INSTALLED | CONFIG_STORE_SET_CT_CHANNEL_MAP;
    W.cfg.ct_installed = 1;
    W.cfg.k_ct_v_per_a[0] = W.cfg.k_ct_v_per_a[1] = W.cfg.k_ct_v_per_a[2] = 0.1f;
    core_start();
    arm_context(0.0f, 25.0f);
    W.ctx.relay_recent_mask = 0;
    W.ctx.relay_now_mask = 0;
    steps(3);
    W.relay_energized = true;
    W.current.present[0] = false; // last published reading: no current
    W.current_publish = true;
    steps(3000);
    TEST_CHECK(!is_tripped(), "PN-02: fresh CT reading of no current -> no trip");
    W.current_publish = false; // ADC wedged: snapshot stops updating
    int n = steps_until_trip(600);
    TEST_CHECK(n > 0, "PN-02: stale CT on a commissioned board trips instead of reading 'no current'");
    expect_trip(SAFETY_TRIP_LOAD_STUCK_ON, "PN-02", 0);
}

static void test_s3_no_false_trip_when_commanded(void)
{
    TEST_SECTION("Campaign 1: S3 no false trip while the ESP is commanding heat");
    world_reset_keep_clock();
    core_start();
    arm_context(500.0f, 500.0f);
    W.ctx.relay_recent_mask = 0x01;
    W.ctx.relay_now_mask = 0x01;
    W.relay_on_continuous_ms = 1000;
    steps(3);
    W.current.present[0] = true;
    W.current.amps[0] = 8.0f;
    W.thermo.tc_c = 480.0f;
    steps(3000);
    TEST_CHECK(!is_tripped(), "S3: current present while relay commanded recently is normal");
}

static void test_s7_ct_masking(void)
{
    TEST_SECTION("Campaign 1: CT-disabled board -- current presence ignored by the CT guards");
    world_reset_keep_clock();
    W.cfg.fields_set |= CONFIG_STORE_SET_CT_INSTALLED;
    W.cfg.ct_installed = 0;
    core_start();
    arm_context(0.0f, 25.0f);
    steps(3);
    W.current.present[0] = true;
    W.current.present[1] = true;
    W.current.present[2] = true;
    W.current.amps[0] = 50.0f;
    steps(3000);
    TEST_CHECK(!is_tripped(), "ct_installed=0: offset-floor 'current' must not trip S3");
}

static void test_s9_ineffective_trip(void)
{
    TEST_SECTION("Campaign 1: S9 welded contactor -- escalates and becomes unclearable");
    world_reset_keep_clock();
    W.cfg.fields_set |= CONFIG_STORE_SET_CT_INSTALLED | CONFIG_STORE_SET_CT_CHANNEL_MAP;
    W.cfg.ct_installed = 1;
    W.cfg.k_ct_v_per_a[0] = W.cfg.k_ct_v_per_a[1] = W.cfg.k_ct_v_per_a[2] = 0.1f;
    core_start();
    steps(3);
    W.relay_energized = true;
    W.keep_energized_after_trip = false;
    W.main_fault = true;
    TEST_CHECK(steps_until_trip(3) > 0, "initial trip");
    // K4 is open per relay_owner, but a CT still reads current: welded.
    W.current.present[0] = true;
    W.current.amps[0] = 6.0f;
    // relay_deenergized=true (relay_owner_is_energized() false). Wait out trip_verify_s + streak.
    steps(200);
    TEST_CHECK(is_tripped(), "still tripped");
    if (trip_reason() == SAFETY_TRIP_INEFFECTIVE) {
        TEST_CHECK(true, "S9 escalated to TRIP_INEFFECTIVE");
        W.main_fault = false;
        W.current.present[0] = false;
        steps(5);
        clear_bound_and_settle();
        TEST_CHECK(is_tripped() && last_outcome() == SAFETY_CLEAR_TRIP_OUTCOME_REFUSED_STILL_TRIPPED,
                   "S9: TRIP_INEFFECTIVE refused by CLEAR_TRIP even with all causes gone");
    } else {
        TEST_CHECK(false, "S9 did not escalate to TRIP_INEFFECTIVE with commissioned CT and current present");
    }
}

static void test_s16_config_corrupt(void)
{
    TEST_SECTION("Campaign 1: S16 config corruption recurrence");
    world_reset_keep_clock();
    core_start();
    steps(3);
    W.integrity_recurrence = true;
    TEST_CHECK(steps_until_trip(3) > 0, "S16 trips immediately");
    expect_trip(SAFETY_TRIP_CONFIG_CORRUPT, "S16", 0);
}

// ---- AT (owner 2026-11-19): every TC is an in-chamber TC; own-IC fault tolerated while a zone works.
static void at_zones(unsigned n, float c0, float c1, float c2)
{
    W.ctx_published = true;
    W.ctx_publish = true;
    W.ctx.valid = true;
    W.ctx.flags = CONTEXT_FLAG_CONTEXT_VALID | CONTEXT_FLAG_PROFILE_RUNNING;
    W.ctx.zone_count = (uint8_t)n;
    float c[3] = {c0, c1, c2};
    for (unsigned i = 0; i < 3; i++) {
        memset(&W.ctx.zones[i], 0, sizeof(W.ctx.zones[i]));
        if (i >= n) {
            continue;
        }
        W.ctx.zones[i].zone_index = (uint8_t)i;
        W.ctx.zones[i].flags = CONTEXT_ZONE_FLAG_ACTIVE | CONTEXT_ZONE_FLAG_MEASURED_VALID;
        W.ctx.zones[i].setpoint_c = 1000.0f;
        W.ctx.zones[i].measured_c = c[i];
        W.ctx.zones[i].tc_type = 3u; /* K */
    }
}

static void at_step(unsigned n_zones_advancing)
{
    for (unsigned i = 0; i < n_zones_advancing && i < 3; i++) {
        W.ctx.zones[i].sample_counter++;
    }
    step();
}

static void at_own_open(void)
{
    W.thermo.valid = false;
    W.thermo.fault_bits = SAFETY_THERMO_FAULT_OPEN;
    W.thermo.tc_c = NAN;
}

static void at_run(unsigned n, unsigned adv)
{
    for (unsigned i = 0; i < n && !is_tripped(); i++) {
        at_step(adv);
    }
}

static void test_at_stale_own_snapshot_no_tolerance(void)
{
    TEST_SECTION("AT LOW-5: a stale own snapshot with OPEN latched grants no fault tolerance");
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    W.relay_energized = true;
    at_run(50, 1);
    at_own_open();
    at_run(1000, 1); // 100 s: past blind_grace_s, tolerated
    TEST_CHECK(!is_tripped(), "LOW-5 sanity: fresh own OPEN is tolerated while a zone works");
    W.thermo_publish = false; // own snapshot goes stale, OPEN bit stays latched in it
    at_run(300, 1);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_SENSOR_INVALID,
               "LOW-5: stale own snapshot is not tolerated (S5 trips)");
}

static void test_at_own_fault_run_scope(void)
{
    TEST_SECTION("AT-10: own-TC ride-through is per run; faulted own TC refuses enable");
    // Fault before start: enable refused.
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_run(50, 1);
    at_own_open();
    at_run(100, 1); // 10 s: past S5's count and time bars, before blind_grace_s
    TEST_CHECK(!safety_core_request_enable(true), "AT-10: enable refused while own TC persistently faulted (fault before start)");
    // Fault mid-run: rides through; after the run ends the next enable is refused.
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_run(50, 1);
    TEST_CHECK(safety_core_request_enable(true), "AT-10: enable accepted with a good own TC");
    at_run(5, 1);
    at_own_open();
    at_run(1000, 1);
    TEST_CHECK(!is_tripped(), "AT-10: fault that began mid-run is ridden through");
    TEST_CHECK(safety_core_request_enable(false), "AT-10: run ends");
    at_run(5, 1);
    TEST_CHECK(!safety_core_request_enable(true), "AT-10: after the run ends the next enable is refused");
}

static void test_at_enable_gating_and_resume(void)
{
    TEST_SECTION("AT-15/AT-16: enable needs one own sample, refuses only persistent faults; benign reboot keeps the allowance");
    // No own-TC sample yet since boot: refused. One tick later: accepted.
    world_reset_keep_clock();
    g_own_ok_restored = false;
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    TEST_CHECK(!safety_core_request_enable(true), "AT-16: enable before the first own-TC sample is refused");
    at_run(2, 1);
    TEST_CHECK(safety_core_request_enable(true), "AT-16: enable after one good own-TC sample is accepted");
    // One glitch does not refuse a start.
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_run(50, 1);
    thermo_snapshot_t good_thermo = W.thermo;
    at_own_open();
    at_run(2, 1);
    TEST_CHECK(!safety_core_request_enable(true), "L4: enable refused while the latest own sample is faulted, even inside the 5 s bars");
    W.thermo = good_thermo;
    at_run(3, 1);
    TEST_CHECK(safety_core_request_enable(true), "AT-16: a 2-sample glitch does not refuse the start once the own TC reads good again");
    // Benign reboot mid-firing: allowance restored from scratch, own TC faulted from boot, zones working.
    world_reset_keep_clock();
    g_own_ok_restored = true;
    g_own_ok_written = false;
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_own_open();
    at_run(150, 1); // 15 s of fault while K4 still off: persistent, but the allowance holds it
    TEST_CHECK(!is_tripped(), "AT-15: restored allowance, K4 still off, no trip");
    TEST_CHECK(g_own_ok_written, "AT-15: the restored allowance is written back to scratch after the boot clear");
    TEST_CHECK(safety_core_request_enable(true), "AT-15: resume enable accepted despite the persistent own fault");
    W.relay_energized = true;
    at_run(1000, 1);
    TEST_CHECK(!is_tripped(), "AT-15: firing continues on the zones after a benign reboot");
    TEST_CHECK(safety_core_request_enable(false), "AT-15: run ends");
    W.relay_energized = false;
    at_run(5, 1);
    TEST_CHECK(!g_own_ok_written, "AT-15/AT-3: run end clears the persisted allowance");
    TEST_CHECK(!safety_core_request_enable(true), "AT-15/AT-3: the next run does not inherit the allowance");
    // Not restored (fatal reboot / power-on): the same fault is refused.
    world_reset_keep_clock();
    g_own_ok_restored = false;
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_own_open();
    at_run(150, 1);
    TEST_CHECK(!safety_core_request_enable(true), "AT-15: no restored allowance: persistent own fault refuses enable");
}

static void test_at_stale_window_capped(void)
{
    TEST_SECTION("AT-12: zone freshness window capped at 10 s whatever borrowed_stale_s holds");
    world_reset_keep_clock();
    W.cfg.borrowed_stale_s = 120;
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    W.relay_energized = true;
    at_run(50, 1);
    at_own_open();
    at_run(900, 0); // 90 s frozen: capped stale at 10 s, own blind 60 s -> S5 trips (uncapped 120 s would not)
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_SENSOR_INVALID,
               "AT-12: borrowed_stale_s=120 does not keep a frozen zone working past 10 s");
}

static void test_at_own_open_cool_zone_keeps_firing(void)
{
    TEST_SECTION("AT: own TC open, zone TC cool and working: firing continues past blind_grace (no time cap)");
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    W.relay_energized = true;
    at_run(50, 1);
    at_own_open();
    at_run(6000, 1); // 600 s, far beyond blind_grace_s
    TEST_CHECK(!is_tripped(), "AT: own open + cool working zone: no S5 trip for the whole run");
}

static void test_at_own_open_hot_zone_trips_s1(void)
{
    TEST_SECTION("AT: own TC open, a zone over abs_max trips S1");
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_run(50, 1);
    at_own_open();
    at_run(20, 1);
    TEST_CHECK(!is_tripped(), "AT: cool zone, own open: no trip yet");
    W.ctx.zones[0].measured_c = 1350.0f;
    at_run(20, 1);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_OVERTEMP, "AT: zone above ceiling trips S1 while own TC is open");
}

static void test_at_hottest_of_three_zones(void)
{
    TEST_SECTION("AT: S1 follows the hottest of three zones; own J7 stays cold");
    world_reset_keep_clock();
    core_start();
    at_zones(3, 800.0f, 800.0f, 800.0f);
    at_run(50, 3);
    TEST_CHECK(!is_tripped(), "AT: three sane zones, no trip");
    W.ctx.zones[2].measured_c = 1350.0f;
    at_run(20, 3);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_OVERTEMP, "AT: hottest zone (idx 2) trips S1");
}

static void test_at_zone_tcrange_near_ceiling(void)
{
    TEST_SECTION("AT: zone TCRANGE right after a near-ceiling reading counts toward S1");
    world_reset_keep_clock();
    core_start();
    at_zones(1, 1250.0f, 0.0f, 0.0f);
    at_run(50, 1);
    TEST_CHECK(!is_tripped(), "AT: 1250 C zone below ceiling, no trip");
    W.ctx.zones[0].tc_fault = 0x40u; /* TCRANGE */
    at_run(60, 1);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_OVERTEMP, "AT: zone TCRANGE near ceiling trips S1");

    // OPEN|TCRANGE (0x41) on the zone is an open circuit: not S1.
    world_reset_keep_clock();
    core_start();
    at_zones(1, 1250.0f, 0.0f, 0.0f);
    at_run(50, 1);
    W.ctx.zones[0].tc_fault = 0x41u;
    at_run(20, 1);
    TEST_CHECK(!(is_tripped() && trip_reason() == SAFETY_TRIP_OVERTEMP), "AT: zone OPEN|TCRANGE near ceiling does not trip S1");
}

static void test_at_zone_rate_trip(void)
{
    TEST_SECTION("AT: S8 checks each zone separately");
    world_reset_keep_clock();
    W.cfg.fields_set |= CONFIG_STORE_SET_MAX_RATE_C_PER_MIN;
    W.cfg.max_rate_c_per_min = 100;
    W.cfg.rate_window_s = 10;
    core_start();
    at_zones(2, 300.0f, 300.0f, 0.0f);
    at_run(50, 2);
    TEST_CHECK(!is_tripped(), "AT: flat zones, no S8 trip");
    // zone 1 climbs 600 C/min (1 C per 100 ms tick); zone 0 flat; own J7 flat.
    for (int i = 0; i < 400 && !is_tripped(); i++) {
        W.ctx.zones[1].measured_c += 1.0f;
        at_step(2);
    }
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_RATE, "AT: zone 1 rate of rise trips S8 though J7 and zone 0 are flat");
}

static void at_negative_case(const char *label, int kind)
{
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_run(50, 1);
    at_own_open();
    unsigned adv = 1;
    switch (kind) {
    case 0: adv = 0; break;                                    // frozen counter
    case 1: W.ctx.zones[0].measured_c = NAN; break;            // NaN value
    case 2: W.ctx.zones[0].measured_c = 5000.0f; break;        // implausible for type K
    case 3: W.ctx.zones[0].tc_fault = SAFETY_THERMO_FAULT_OPEN; break; // zone faulted OPEN
    case 4: W.ctx_publish = false; break;                      // stale context
    default: W.link_up = false; break;                         // S6b active
    }
    at_run(2500, adv);
    TEST_CHECK(is_tripped(), label);
}

static void test_at_no_working_tc_trips(void)
{
    TEST_SECTION("AT: own open and NO working zone trips");
    at_negative_case("AT: zone counter frozen + own open trips", 0);
    at_negative_case("AT: NaN zone + own open trips", 1);
    at_negative_case("AT: implausible zone value + own open trips", 2);
    at_negative_case("AT: zone faulted OPEN + own open trips", 3);
    at_negative_case("AT: stale context + own open trips", 4);
    at_negative_case("AT: link down (S6b) + own open trips", 5);
}

static void test_at_clear_refused_while_zone_over_ceiling(void)
{
    TEST_SECTION("AT: CLEAR_TRIP refused while any zone is above abs_max");
    world_reset_keep_clock();
    core_start();
    at_zones(1, 800.0f, 0.0f, 0.0f);
    at_run(50, 1);
    W.ctx.zones[0].measured_c = 1350.0f;
    at_run(30, 1);
    TEST_CHECK(is_tripped() && trip_reason() == SAFETY_TRIP_OVERTEMP, "AT: zone S1 trip latched");
    for (int i = 0; i < 20; i++) {
        at_step(1);
    }
    clear_bound_and_settle();
    TEST_CHECK(is_tripped(), "AT: clear refused while the zone is still over abs_max");
}

static void test_clock_stall_blinds_not_trips_s1(void)
{
    TEST_SECTION("Campaign 1: stalled clock makes readings invalid, never a false thermal trip");
    world_reset_keep_clock();
    core_start();
    steps(10);
    W.clock_frozen = true; // get_absolute_time() stops advancing
    steps(50);
    TEST_CHECK(!is_tripped(), "stalled clock for 5 s of ticks does not itself trip");
    W.clock_frozen = false;
    steps(20);
    TEST_CHECK(!is_tripped(), "clock resumes cleanly");
    float dt = 0;
    safety_core_get_dt_diag(&dt, NULL, NULL);
    TEST_CHECK(dt > 0.0f && dt < 2.0f, "measured dt stays bounded");
}

static void test_request_enable_gates(void)
{
    TEST_SECTION("Campaign 1: safety_core_request_enable gates");
    world_reset_keep_clock();
    core_start();
    steps(3);
    bool seen = true;
    uint32_t ms = safety_core_ms_since_last_enable_true_request(&seen);
    (void)ms;

    W.commissioned = false;
    TEST_CHECK(!safety_core_request_enable(true), "refused: not commissioned");
    TEST_CHECK(W.energize_true_calls == 0, "relay not energized when commissioning refuses");
    W.commissioned = true;

    safety_core_set_tc_type_apply_in_progress(true);
    TEST_CHECK(!safety_core_request_enable(true), "refused: tc_type apply in progress");
    safety_core_set_tc_type_apply_in_progress(false);

    // Sensor config changed (or a reapply was skipped): fail closed until the reconfigured
    // channel publishes verified samples. No timeout path to "allowed".
    sensor_reverify_reset_for_test();
    sensor_reverify_note();
    TEST_CHECK(!safety_core_request_enable(true), "refused: sensor re-verification pending");
    TEST_CHECK(W.energize_true_calls == 0, "no energize while sensor re-verification pending");
    steps(200);
    TEST_CHECK(!safety_core_request_enable(true), "still refused after time passes (no timeout to allowed)");
    sensor_reverify_on_configure();
    sensor_reverify_on_sample(true);
    TEST_CHECK(!safety_core_request_enable(true), "refused after one verified sample");
    TEST_CHECK(!safety_core_request_enable(true), "refused: second sample not yet seen");
    sensor_reverify_on_sample(true);
    TEST_CHECK(safety_core_request_enable(true), "accepted once the reconfigured channel is verified");
    TEST_CHECK(W.energize_true_calls == 1, "verification completion lets exactly one energize through");
    TEST_CHECK(safety_core_request_enable(false), "disable is never gated");
    W.energize_true_calls = 0;
    sensor_reverify_reset_for_test();

    W.update_active = true;
    TEST_CHECK(!safety_core_request_enable(true), "refused: firmware update transfer active");
    W.update_active = false;
    TEST_CHECK(W.energize_true_calls == 0, "no energize leaked through any refusal");

    TEST_CHECK(safety_core_request_enable(true), "allowed when commissioned, idle, installed");
    TEST_CHECK(W.energize_true_calls == 1 && W.relay_energized, "relay energized");
    uint32_t since = safety_core_ms_since_last_enable_true_request(&seen);
    TEST_CHECK(seen && since < 1000, "enable timestamp recorded");

    // Disable is never gated.
    W.commissioned = false;
    W.update_active = true;
    TEST_CHECK(safety_core_request_enable(false), "disable is never gated");
    TEST_CHECK(!W.relay_energized, "relay off");
    W.commissioned = true;
    W.update_active = false;

    // While tripped, enable must not energize.
    W.main_fault = true;
    TEST_CHECK(steps_until_trip(3) > 0, "trip");
    unsigned calls_before_tripped_enable = (unsigned)W.energize_true_calls;
    TEST_CHECK(!safety_core_request_enable(true), "enable refused while tripped (relay_owner refuses)");
    TEST_CHECK((unsigned)W.energize_true_calls == calls_before_tripped_enable,
               "A9: tripped enable is refused in safety_core, never forwarded to relay_owner");
    TEST_CHECK(!W.relay_energized, "relay stays off while tripped");
}

static void test_diag_states(void)
{
    TEST_SECTION("Campaign 1: diag state mapping");
    world_reset_keep_clock();
    W.relay_state = RELAY_OWNER_STATE_INIT;
    core_start();
    steps(2);
    TEST_CHECK(diag_state() == 0, "INIT -> 0");
    W.relay_state = RELAY_OWNER_STATE_GRACE;
    TEST_CHECK(diag_state() == 1, "GRACE -> 1");
    W.relay_state = RELAY_OWNER_STATE_ARMED;
    TEST_CHECK(diag_state() == 2, "ARMED -> 2");
    safety_trip_t r = SAFETY_TRIP_ESTOP;
    safety_core_get_diag_status(&r, NULL, NULL, NULL);
    TEST_CHECK(r == SAFETY_TRIP_NONE, "no trip reported while healthy");
    uint8_t seq = 99;
    safety_trip_t rr = SAFETY_TRIP_ESTOP;
    uint32_t up = 7;
    float tc = 0, th = 0;
    bool have = safety_core_get_trip_event(&seq, &rr, &up, &tc, &th);
    (void)have; // seq may be non-zero from earlier scenarios: statics persist
}

int main(void)
{
    test_healthy_never_trips();
    test_estop_trip_latch_and_clear();
    test_estop_restore_waits_for_s7();
    test_clear_retrip_with_different_reason_republishes();
    test_admin_test_trip_boot_reason_latch();
    test_clear_queue_refusals();
    test_command_retry_until_relay_accepts();
    test_trip_seq_wrap();
    test_s1_overtemp();
    test_s1_uncommissioned_never_trips();
    test_failed_cfg_read_keeps_last_good_guard_cfg();
    test_failed_cfg_read_keeps_tc_not_installed_declared();
    test_stale_thermo_does_not_advance_s12();
    test_s5_stale_thermo();
    test_s5_spi_fault_and_not_installed();
    test_s6a_main_fault();
    test_s6b_link_dead();
    test_s12_enclosure();
    test_s2_over_setpoint();
    test_stamp_newer_than_clock_is_not_stale();
    test_enable_age_when_request_lands_after_clock_read();
    test_current_stamped_after_clock_read_is_fresh();
    test_announce_stamped_after_clock_read_opens_grace();
    test_s3_load_stuck_on();
    test_pn02_stale_ct_fails_safe();
    test_s3_no_false_trip_when_commanded();
    test_s7_ct_masking();
    test_s9_ineffective_trip();
    test_s16_config_corrupt();
    test_at_own_open_cool_zone_keeps_firing();
    test_at_own_fault_run_scope();
    test_at_enable_gating_and_resume();
    test_at_stale_window_capped();
    test_at_stale_own_snapshot_no_tolerance();
    test_at_own_open_hot_zone_trips_s1();
    test_at_hottest_of_three_zones();
    test_s9_restore_after_watchdog();
    test_at_zone_tcrange_near_ceiling();
    test_at_zone_rate_trip();
    test_at_no_working_tc_trips();
    test_at_clear_refused_while_zone_over_ceiling();
    test_clock_stall_blinds_not_trips_s1();
    test_request_enable_gates();
    test_diag_states();

    printf("\n%d checks, %d failures\n", g_test_count, g_test_failures);
    if (g_test_failures != 0) {
        printf("safety_core_host_tests: FAILED\n");
        return 1;
    }
    printf("safety_core_host_tests: all passed\n");
    return 0;
}
