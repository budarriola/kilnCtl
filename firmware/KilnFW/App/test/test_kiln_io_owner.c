// Host test for kiln_io_owner.c's relay-pin "touches a relay" gates --
// TODO.md "Audit 2026-08-27 -- open items": IO_CMD_SX_LED_DRIVER could PWM a
// relay coil with no safety gate, no ownership gate and no Relay2<->Relay4
// remap, and never updated relay_shadow, unlike its two correct neighbours
// (SX_WRITE_REG/SX_SET_DIR). SX_SET_PULLUP/SX_SET_OPENDRAIN/SX_SET_INT_MASK
// had the same missing-check shape (reaching the expander with no relay-pin
// check at all).
//
// The fix refuses all four unconditionally when the target touches a relay
// pin -- see kiln_io_owner.c's sx_mask_touches_relay()/
// sx_led_driver_touches_relay() doc comments for why total refusal, not the
// ordinary relay-ON gate (safety fault + ownership), is the right call here:
// none of these subcommands has any legitimate reason to touch a relay pin
// in the first place, so refusing entirely makes the other three gaps (no
// remap needed, no relay_shadow to forget) moot rather than needing four
// separate fixes.
//
// Own executable (own main(), not merged into test_main.c/
// kilnctl_host_tests.exe), same convention as test_board_temps.c/
// test_ota_http.c/etc: it #includes kiln_io_owner.c directly to reach its
// `static` sx_mask_touches_relay()/sx_led_driver_touches_relay() predicates
// -- the actual decision the fix hinges on -- with no other seam. Also links
// the REAL kiln_io.c so kiln_io_relay_pin_mask() (the source of truth these
// predicates call) is the genuine board mapping from settings.h, not a
// hand-copied constant that could silently drift from it.
//
// NOTE (round 2, R2-3): owner_task() dispatch for the SX_* gates IS now covered
// below via a shadowed xQueueReceive over the ring stub; the paragraph that
// follows predates that. SET_RELAY / CMD_SX_RESET stay uncovered.
// What this suite deliberately does NOT cover: owner_task()'s actual command
// dispatch (the switch statement wiring these predicates to
// KILN_IO_OWNER_SX_REFUSED_RELAY) or CMD_SX_RESET's relay_shadow-clearing.
// Both require the owner task to actually run and answer through the
// post_and_wait()/queue/semaphore machinery, which this project's FreeRTOS
// host-test stubs (App/test/stubs/freertos/*.h) deliberately never do --
// xQueueSend()/xSemaphoreTake() never really deliver, same limitation
// test_owner_slot_pool.c's header comment documents for the exact same
// module. No existing test in this codebase exercises owner_task() end to
// end for ANY command (including the pre-existing, already-correct
// SET_RELAY/SX_WRITE_REG paths) for that reason -- this suite stays
// consistent with that boundary rather than inventing a new one.
#include <stdint.h>
#include <string.h>

int g_test_failures = 0;
int g_test_count = 0;

#include "test_common.h"

#include "freertos/queue.h" // for TEST_STUB_QUEUE_RING_MAX_CAPACITY, ahead of the definitions below

// stubs/freertos/queue.h's xQueueCreate()/xQueueSend() reference these as
// extern (its own header comment: each test .c that wants them defines the
// backing storage, to avoid a multiple-definition error across the several
// test_*.c translation units that all include this header). kiln_io_owner.c
// calls xQueueCreate() from kiln_io_owner_start(), which THIS suite never
// calls -- these exist purely so the translation unit links, same as every
// other stub body below. Ring disabled (0): none of these tests touches the
// owner task's queue at all, only the pure sx_*_touches_relay() predicates.
int g_stub_queue_ring_enabled = 0;
unsigned char g_stub_queue_ring[TEST_STUB_QUEUE_RING_MAX_CAPACITY][256];
unsigned long g_stub_queue_ring_item_len[TEST_STUB_QUEUE_RING_MAX_CAPACITY];
int g_stub_queue_ring_capacity = 0;
int g_stub_queue_ring_count = 0;
int g_stub_queue_ring_head = 0;
int g_stub_queue_send_calls = 0;
unsigned char g_stub_last_queue_item[256];

#include "fake_time.h"
#include "relay_off_tracker.h" /* the owner no longer includes it: the recorder in kiln_io.c stamps the off time (RELAYREC) */
#include <setjmp.h>

// Dispatch harness: owner_task() loops forever on xQueueReceive(). Shadow it so an
// empty ring longjmps out; the ring stub (queue.h) really delivers queued commands.
static jmp_buf s_task_exit;
static int g_sx_calls;
static BaseType_t test_recv_or_exit(QueueHandle_t q, void *out, TickType_t t)
{
    BaseType_t r = xQueueReceive(q, out, t);
    if (r != pdTRUE) {
        longjmp(s_task_exit, 1);
    }
    return r;
}
#define xQueueReceive(q, o, t) test_recv_or_exit((q), (o), (t))
#include "../drivers/owners/kiln_io_owner.c"
#undef xQueueReceive

// ---- link-time stub bodies -------------------------------------------------
// None of these is reachable from sx_mask_touches_relay()/
// sx_led_driver_touches_relay() (the only functions under test), but every
// symbol kiln_io_owner.c/kiln_io.c reference must resolve at link time --
// same "wider stub surface than the test itself touches" reasoning
// test_board_temps.c/test_ota_http.c already document.

/* Fake expander register file: a write lands, a read returns what is there (RELAYSTEP P1b). */
static uint8_t g_fake_regs[256];
static bool g_fake_read_fail;
esp_err_t SX1509_write_reg(SX1509Class *e, uint8_t reg, uint8_t value)
{
    g_sx_calls++; (void)e; g_fake_regs[reg] = value; return ESP_OK;
}
esp_err_t SX1509_read_regs(SX1509Class *e, uint8_t reg, uint8_t *out, size_t len)
{
    (void)e;
    if (g_fake_read_fail) return ESP_FAIL;
    for (size_t i = 0; i < len; i++) out[i] = g_fake_regs[(uint8_t)(reg + i)];
    return ESP_OK;
}
esp_err_t SX1509_set_dir(SX1509Class *e, uint16_t dir_mask) { g_sx_calls++; (void)e; (void)dir_mask; return ESP_OK; }
esp_err_t SX1509_set_pullup(SX1509Class *e, uint16_t mask) { g_sx_calls++; (void)e; (void)mask; return ESP_OK; }
esp_err_t SX1509_set_pulldown(SX1509Class *e, uint16_t mask) { (void)e; (void)mask; return ESP_OK; }
esp_err_t SX1509_set_open_drain(SX1509Class *e, uint16_t mask) { g_sx_calls++; (void)e; (void)mask; return ESP_OK; }
esp_err_t SX1509_set_debounce(SX1509Class *e, uint16_t enable_mask, uint8_t config)
{
    (void)e; (void)enable_mask; (void)config; return ESP_OK;
}
esp_err_t SX1509_set_interrupt(SX1509Class *e, uint16_t mask, uint32_t sense)
{
    g_sx_calls++; (void)e; (void)mask; (void)sense; return ESP_OK;
}
esp_err_t SX1509_get_interrupt_source(SX1509Class *e, uint16_t *out_mask, bool clear)
{
    (void)e; (void)clear; if (out_mask) *out_mask = 0; return ESP_OK;
}
esp_err_t SX1509_write_port(SX1509Class *e, uint16_t value) { (void)e; (void)value; return ESP_OK; }
static uint16_t g_sx_dir_shadow = 0xFFFFu;
static uint16_t g_sx_last_masked_value;
static int g_sx_masked_writes;
esp_err_t SX1509_write_masked(SX1509Class *e, uint16_t mask, uint16_t value)
{
    (void)e; (void)mask; g_sx_last_masked_value = value; g_sx_masked_writes++; return ESP_OK;
}
esp_err_t SX1509_read_port(SX1509Class *e, uint16_t *out_value)
{
    (void)e; if (out_value) *out_value = 0; return ESP_OK;
}
esp_err_t SX1509_write_pin(SX1509Class *e, uint8_t pin, bool level) { (void)e; (void)pin; (void)level; return ESP_OK; }
esp_err_t SX1509_read_pin(SX1509Class *e, uint8_t pin, bool *out_level)
{
    (void)e; (void)pin; if (out_level) *out_level = false; return ESP_OK;
}
esp_err_t SX1509_led_driver(SX1509Class *e, uint8_t pin, bool enable, uint8_t intensity)
{
    g_sx_calls++; (void)e; (void)pin; (void)enable; (void)intensity; return ESP_OK;
}
esp_err_t SX1509_reset(SX1509Class *e, bool hard) { (void)e; (void)hard; return ESP_OK; }
uint16_t SX1509_get_shadow(const SX1509Class *e) { (void)e; return 0; }
uint16_t SX1509_get_dir_shadow(const SX1509Class *e) { (void)e; return g_sx_dir_shadow; }
bool SX1509_irq_asserted(const SX1509Class *e) { (void)e; return false; }
int SX1509_get_irq_gpio(const SX1509Class *e) { (void)e; return -1; }
esp_err_t SX1509_scan(i2c_master_bus_handle_t bus, uint8_t *out_addrs, size_t max_addrs, size_t *out_count)
{
    (void)bus; (void)out_addrs; (void)max_addrs; if (out_count) *out_count = 0; return ESP_OK;
}

// Mutable (not hardcoded false), same reasoning as s_stub_crash_unacked below:
// test_relay_on_blocked_precedence_with_multiple_gates_active() and
// test_relay_on_blocked_danger_mode_bypasses_every_gate() below need to drive
// each of danger_mode/safety/updating independently to prove
// relay_on_blocked()'s precedence order (danger bypasses all; else safety
// beats updating beats crash_unack) against the REAL static function.
static bool s_stub_danger_mode = false;
bool danger_mode_active(void) { return s_stub_danger_mode; }
static bool s_stub_updating = false;
bool ota_http_heat_blocked_by_update(char *reason_out, size_t reason_cap)
{
    (void)reason_out; (void)reason_cap; return s_stub_updating;
}
static bool s_stub_safety_blocked = false;
static uint32_t s_stub_safety_sources = 0;
bool relay_authority_on_blocked(SafetyLinkClass *safety, uint32_t *out_sources)
{
    (void)safety;
    if (out_sources) *out_sources = s_stub_safety_blocked ? s_stub_safety_sources : 0;
    return s_stub_safety_blocked;
}
bool relay_authority_manual_blocked_by_owner(uint8_t relay_index) { (void)relay_index; return false; }
// Mutable (not hardcoded false) so test_relay_on_blocked_gates_on_unacknowledged_crash_report()
// below can drive relay_on_blocked() through both states -- see that test.
static bool s_stub_crash_unacked = false;
bool crash_report_has_unacknowledged(void) { return s_stub_crash_unacked; }

// docs/SYSTEM_MODE_GATE.md, owner decision 2026-09-25 (Q1):
// relay_on_blocked() calls system_mode_gate_blocks_relay(), which reads
// these two facts through relay_authority_heat_run_active() -- a leaf getter
// (review fix, same day: the original version of this stub was for
// profile_executor_get_status()/autotune_engine_is_active() directly, which
// is what kiln_io_owner.c called before the lock-order-cycle fix; see
// relay_authority.c's doc comment above the real function for why owner_task
// must not take either module's lock). Mutable, unlike the pre-fix version:
// test_relay_on_blocked_gates_on_profile_run()/_autotune_run()/
// _danger_mode_does_not_bypass_mode_gate() below drive both flags.
static bool s_stub_profile_running = false;
static bool s_stub_autotune_running = false;
void relay_authority_heat_run_active(bool *profile, bool *autotune)
{
    if (profile) *profile = s_stub_profile_running;
    if (autotune) *autotune = s_stub_autotune_running;
}

static bool s_stub_sweep_claim = false;
void relay_authority_heat_run_active_manual(bool *profile, bool *autotune)
{
    if (profile) *profile = s_stub_profile_running;
    if (autotune) *autotune = s_stub_autotune_running || s_stub_sweep_claim;
}

// backup_import_restore_in_flight() -- 2026-09-28 A4 review follow-up B:
// kiln_io_owner.c now consults this atomic flag from
// system_mode_gate_blocks_relay() (relay-ON only). Stub controllable per test.
static bool s_stub_restore_in_flight = false;
bool backup_import_restore_in_flight(void)
{
    return s_stub_restore_in_flight;
}

// -----------------------------------------------------------------------------

static void test_relay_pin_mask_is_the_four_relay_pins(void)
{
    // Sanity anchor for every check below: settings.h puts Relay1..Relay4 on
    // SX1509 pins 0-3 (kiln_io.c's KILN_IO_RELAY_MASK), so the mask under
    // test had better be exactly bits 0-3 and nothing else.
    uint16_t mask = kiln_io_relay_pin_mask();
    TEST_CHECK(mask == 0x000Fu, "kiln_io_relay_pin_mask() is pins 0-3 (Relay1..Relay4), settings.h");
}

static void test_led_driver_refused_on_every_relay_pin(void)
{
    // THE bug: IO_CMD_SX_LED_DRIVER reached the expander with no check at
    // all before this fix. Prove the predicate that now gates it catches
    // EVERY relay pin, not just pin 0.
    for (uint8_t pin = 0; pin < KILN_IO_RELAY_COUNT; pin++) {
        char msg[96];
        snprintf(msg, sizeof(msg), "SX_LED_DRIVER pin %u (a relay pin) is refused", pin);
        TEST_CHECK(sx_led_driver_touches_relay(pin), msg);
    }
}

static void test_led_driver_still_works_on_a_genuine_led_pin(void)
{
    // The other half of "prove both directions": a gate that refuses
    // everything is not a fix. IO_5/IO_6/IO_7 (pins 11-13, kiln_io.h's top
    // comment) and the LCD control pins (14, 15) are genuinely not relays --
    // SX_LED_DRIVER must still be allowed through on those.
    const uint8_t genuine_led_pins[] = { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    for (size_t i = 0; i < sizeof(genuine_led_pins) / sizeof(genuine_led_pins[0]); i++) {
        uint8_t pin = genuine_led_pins[i];
        char msg[96];
        snprintf(msg, sizeof(msg), "SX_LED_DRIVER pin %u (not a relay pin) is NOT refused", pin);
        TEST_CHECK(!sx_led_driver_touches_relay(pin), msg);
    }
}

static void test_mask_gate_refuses_any_mask_that_touches_a_relay_bit(void)
{
    // Used by SX_SET_PULLUP/SX_SET_OPENDRAIN/SX_SET_INT_MASK (and SX_SET_DIR,
    // already correct before this pass). A mask with even ONE relay bit set,
    // mixed in with unrelated non-relay bits, must still be refused --
    // all-or-nothing, same shape as the existing manual relay-mask gate.
    TEST_CHECK(sx_mask_touches_relay(0x0001u), "mask touching only Relay1's bit (0x0001) is refused");
    TEST_CHECK(sx_mask_touches_relay(0x0008u), "mask touching only Relay4's bit (0x0008) is refused");
    TEST_CHECK(sx_mask_touches_relay(0xFFFFu), "mask touching everything (0xFFFF) is refused");
    TEST_CHECK(sx_mask_touches_relay(0x8001u),
               "mask touching a relay bit PLUS unrelated high bits (0x8001) is refused, not just the pure case");
}

static void test_mask_gate_allows_masks_that_never_touch_a_relay_bit(void)
{
    // The other direction: IO_4..IO15 (bits 4-15) carry no relay, and 0
    // touches nothing at all -- neither should ever be refused.
    TEST_CHECK(!sx_mask_touches_relay(0x0000u), "the empty mask (0x0000) is never refused");
    TEST_CHECK(!sx_mask_touches_relay(0xFFF0u), "mask touching every non-relay bit (0xFFF0) is NOT refused");
    TEST_CHECK(!sx_mask_touches_relay(0x0010u), "mask touching only IO_1's bit (bit 4, 0x0010) is NOT refused");
}

// -----------------------------------------------------------------------------
// relay_on_blocked() -- the crash_report gate added 2026-09-15 (docs/audits/
// manual_relay_readiness_gating_options_2026-09-15.md, option B). Calls the
// REAL static relay_on_blocked() (reachable because this file #includes
// kiln_io_owner.c directly), driving the crash_report_has_unacknowledged()
// stub above through both states.
// -----------------------------------------------------------------------------
static void test_relay_on_blocked_gates_on_unacknowledged_crash_report(void)
{
    TEST_SECTION("relay_on_blocked() -- unacknowledged crash report refuses manual relay-ON, "
                 "reported via out_crash_unack, and clears once acknowledged");

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;

    s_stub_crash_unacked = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == false,
               "no unacknowledged crash report, no other gate tripped -- relay-ON is NOT blocked");
    TEST_CHECK(crash_unack == false, "out_crash_unack stays false when nothing was refused");

    updating = false;
    crash_unack = false;
    s_stub_crash_unacked = true;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true,
               "an unacknowledged crash report alone blocks manual relay-ON");
    TEST_CHECK(crash_unack == true, "out_crash_unack is set so the caller reports ERR_CRASH_UNACK, not ERR_SAFETY");
    TEST_CHECK(updating == false, "out_updating is untouched by the crash-report gate");

    // Back to acknowledged -- the gate must clear, not latch.
    crash_unack = false;
    s_stub_crash_unacked = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == false,
               "once acknowledged, relay-ON is unblocked again on the very next call");

    s_stub_crash_unacked = false; // leave the stub in its default state for any test after this one
}

// 2026-09-15 audit fix (review_crash_report_relay_gate_61765de7_2026-09-15.md,
// LOW #5, "add tests for refusal-code precedence with multiple gates"): with
// safety/updating/crash-unack all simultaneously true, relay_on_blocked()
// must report the highest-precedence reason (safety, via *out_sources being
// nonzero and the true return -- handle_set_relay()/handle_set_relay_mask()
// map that to ERR_SAFETY before ever consulting out_updating/out_crash_unack)
// and must NOT also claim the lower-precedence reasons.
static void test_relay_on_blocked_precedence_with_multiple_gates_active(void)
{
    TEST_SECTION("relay_on_blocked() -- refusal-code precedence: safety beats updating beats crash_unack");

    uint32_t sources;
    bool updating;
    bool crash_unack;
    bool mode_blocked;

    // All three gates tripped at once -- safety must win.
    s_stub_danger_mode = false;
    s_stub_safety_blocked = true;
    s_stub_safety_sources = 0x04u;
    s_stub_updating = true;
    s_stub_crash_unacked = true;

    sources = 0;
    updating = false;
    crash_unack = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true, "any gate tripped -> blocked");
    TEST_CHECK(sources == 0x04u, "the safety-fault sources are reported when safety is the highest-precedence gate");
    TEST_CHECK(updating == false,
               "relay_on_blocked() returns as soon as the safety gate trips -- out_updating is never touched");
    TEST_CHECK(crash_unack == false,
               "relay_on_blocked() returns as soon as the safety gate trips -- out_crash_unack is never touched");

    // Safety clear, updating + crash_unack both tripped -- updating must win.
    s_stub_safety_blocked = false;
    s_stub_safety_sources = 0;
    s_stub_updating = true;
    s_stub_crash_unacked = true;

    sources = 0;
    updating = false;
    crash_unack = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true, "updating+crash_unack -> blocked");
    TEST_CHECK(updating == true, "with safety clear, an in-progress update takes precedence over crash_unack");
    TEST_CHECK(crash_unack == false, "out_crash_unack is never touched once the updating gate already blocked");

    // Only crash_unack tripped -- the lowest-precedence gate is still reached
    // and reported when nothing above it is blocking.
    s_stub_updating = false;
    s_stub_crash_unacked = true;

    sources = 0;
    updating = false;
    crash_unack = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true, "crash_unack alone -> blocked");
    TEST_CHECK(crash_unack == true, "with safety and updating both clear, crash_unack is reached and reported");

    // Reset every stub to its default for any test after this one.
    s_stub_danger_mode = false;
    s_stub_safety_blocked = false;
    s_stub_safety_sources = 0;
    s_stub_updating = false;
    s_stub_crash_unacked = false;
}

// 2026-09-15 audit fix, LOW #5, "add tests for ... the danger-mode bypass":
// danger_mode_active() must skip EVERY gate below it, regardless of how many
// of them would otherwise have blocked -- the diagnostics page's explicit
// accept-risk bench-test path (see relay_on_blocked()'s doc comment).
static void test_relay_on_blocked_danger_mode_bypasses_every_gate(void)
{
    TEST_SECTION("relay_on_blocked() -- danger mode bypasses every gate, even with all three tripped");

    s_stub_danger_mode = true;
    s_stub_safety_blocked = true;
    s_stub_safety_sources = 0x04u;
    s_stub_updating = true;
    s_stub_crash_unacked = true;

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == false,
               "danger mode bypasses safety+updating+crash_unack all at once -- relay-ON is NOT blocked");
    TEST_CHECK(updating == false, "danger mode's early return never touches out_updating");
    TEST_CHECK(crash_unack == false, "danger mode's early return never touches out_crash_unack");

    // Reset every stub to its default for any test after this one.
    s_stub_danger_mode = false;
    s_stub_safety_blocked = false;
    s_stub_safety_sources = 0;
    s_stub_updating = false;
    s_stub_crash_unacked = false;
}

// ---- Review fixes, 2026-09-25 (docs/SYSTEM_MODE_GATE.md) -------------
// The four tests below are new: the original slice-3 landing left the mode
// gate's actual integration with relay_on_blocked() completely untested --
// s_stub_profile_running/s_stub_autotune_running above were hardcoded false,
// so no test exercised relay_authority_heat_run_active() driving a real
// refusal at all.

static void test_relay_on_blocked_gates_on_profile_run(void)
{
    TEST_SECTION("relay_on_blocked() -- a running (or paused) profile blocks manual relay-ON via out_mode_blocked");

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;

    s_stub_profile_running = true;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true,
               "a running profile blocks manual relay-ON");
    TEST_CHECK(mode_blocked == true, "out_mode_blocked is set so the caller reports ERR_RUNNING");
    TEST_CHECK(updating == false && crash_unack == false,
               "the mode gate does not also claim the updating/crash_unack reasons");

    s_stub_profile_running = false;
    mode_blocked = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == false,
               "once the profile stops, relay-ON is unblocked again on the very next call");

    s_stub_profile_running = false; // leave stubs in their default state
}

static void test_relay_on_blocked_gates_on_autotune_run(void)
{
    TEST_SECTION("relay_on_blocked() -- a running autotune blocks manual relay-ON via out_mode_blocked");

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;

    s_stub_autotune_running = true;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true,
               "a running autotune blocks manual relay-ON");
    TEST_CHECK(mode_blocked == true, "out_mode_blocked is set so the caller reports ERR_RUNNING");

    s_stub_autotune_running = false;
}

static void test_relay_on_blocked_gates_on_restore_in_flight(void)
{
    TEST_SECTION("relay_on_blocked() -- a backup restore in flight blocks manual relay-ON via out_mode_blocked "
                 "(2026-09-28, A4 follow-up B)");

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;

    s_stub_restore_in_flight = true;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true,
               "a backup restore in flight blocks manual relay-ON");
    TEST_CHECK(mode_blocked == true, "out_mode_blocked is set so the caller reports ERR_RUNNING");
    TEST_CHECK(updating == false && crash_unack == false,
               "the mode gate does not also claim the updating/crash_unack reasons");

    s_stub_restore_in_flight = false;
    mode_blocked = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == false,
               "once the restore finishes, relay-ON is unblocked again on the very next call");

    s_stub_restore_in_flight = false; // leave stubs in their default state
}

// crash_unack must still be reported ahead of RUNNING when both apply --
// relay_on_blocked() checks crash_report_has_unacknowledged() before
// system_mode_gate_blocks_relay() (kiln_io_owner.c's own precedence comment
// above relay_on_blocked()), unchanged by the review fixes: only WHICH
// getter feeds the mode gate changed (fix #1), and WHERE the mode check
// also runs relative to danger_mode_active() (fix #2) -- neither touches
// this non-danger-mode ordering.
static void test_relay_on_blocked_crash_unack_precedes_running(void)
{
    TEST_SECTION("relay_on_blocked() -- crash_unack is still reported ahead of RUNNING");

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;

    s_stub_crash_unacked = true;
    s_stub_profile_running = true;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true,
               "both crash_unack and a running profile -> blocked");
    TEST_CHECK(crash_unack == true, "crash_unack wins -- it is checked before the mode gate");
    TEST_CHECK(mode_blocked == false, "out_mode_blocked is never touched once crash_unack already blocked");

    s_stub_crash_unacked = false;
    s_stub_profile_running = false;
}

// The one review fix (option a) that actually changes observable behaviour:
// danger_mode_active()'s early return in relay_on_blocked() must NOT skip
// the mode gate any more, unlike the other three gates it does skip. This
// is what makes danger_relay_post_handler() (diagnostics_http.c) reachable
// again for the RUNNING refusal, closing the autotune+danger-mode bypass
// the review found.
static void test_relay_on_blocked_danger_mode_does_not_bypass_mode_gate(void)
{
    TEST_SECTION("relay_on_blocked() -- danger mode bypasses safety/updating/crash_unack, but NOT the mode gate");

    s_stub_danger_mode = true;
    s_stub_safety_blocked = true;
    s_stub_safety_sources = 0x04u;
    s_stub_updating = true;
    s_stub_crash_unacked = true;
    s_stub_autotune_running = true;

    uint32_t sources = 0;
    bool updating = false;
    bool crash_unack = false;
    bool mode_blocked = false;
    TEST_CHECK(relay_on_blocked(&sources, &updating, &crash_unack, &mode_blocked) == true,
               "danger mode + a running autotune -> still blocked (the mode gate, not bypassed)");
    TEST_CHECK(mode_blocked == true, "out_mode_blocked is set even though danger mode is active");
    TEST_CHECK(updating == false && crash_unack == false,
               "danger mode still bypasses the other three gates -- only the mode gate reaches its refusal");

    // Reset every stub to its default for any test after this one.
    s_stub_danger_mode = false;
    s_stub_safety_blocked = false;
    s_stub_safety_sources = 0;
    s_stub_updating = false;
    s_stub_crash_unacked = false;
    s_stub_autotune_running = false;
}

// Only relay-ON is gated: handle_set_relay()/handle_set_relay_mask() never
// even call relay_on_blocked() for an OFF write (single relay) or an
// all-relays-off mask write (kiln_io_owner.c's `if (on)`/`if (any_on)`
// guards above the call) -- so a running profile/autotune must never refuse
// either shape. s_io is never initialized in this suite (kiln_io_owner_
// start() is never called), so a write that DOES reach kiln_io_set_relay()/
// kiln_io_set_relay_mask() comes back ERR_IO_FAIL (kiln_io.c's own `!io`
// guard) rather than crashing -- that is exactly the signal used below to
// prove the mode gate was never consulted (a gate refusal would instead
// report ERR_RUNNING and never reach the real I/O call at all).
static void test_relay_off_writes_pass_through_while_running(void)
{
    TEST_SECTION("handle_set_relay()/handle_set_relay_mask() -- OFF/all-off writes are not gated by a running run");

    s_stub_profile_running = true;

    owner_cmd_t cmd_off = { .type = CMD_SET_RELAY, .args.set_relay = { .relay = 1, .on = false } };
    owner_result_t r_off;
    memset(&r_off, 0, sizeof(r_off));
    handle_set_relay(&cmd_off, &r_off);
    TEST_CHECK(r_off.relay_result != KILN_IO_OWNER_RELAY_ERR_RUNNING,
               "a single relay-OFF write is not refused for a running profile");
    TEST_CHECK(r_off.relay_result == KILN_IO_OWNER_RELAY_ERR_IO_FAIL,
               "the OFF write reached the real (uninitialized-in-this-suite) I/O call -- the mode gate never ran");

    owner_cmd_t cmd_mask_off = { .type = CMD_SET_RELAY_MASK, .args.set_relay_mask = { .mask = 0x0Fu, .value = 0x00u } };
    owner_result_t r_mask_off;
    memset(&r_mask_off, 0, sizeof(r_mask_off));
    handle_set_relay_mask(&cmd_mask_off, &r_mask_off);
    TEST_CHECK(r_mask_off.relay_result != KILN_IO_OWNER_RELAY_ERR_RUNNING,
               "an all-relays-off mask write is not refused for a running profile");
    TEST_CHECK(r_mask_off.relay_result == KILN_IO_OWNER_RELAY_ERR_IO_FAIL,
               "the all-off mask write reached the real I/O call too -- any_on was false, so relay_on_blocked() "
               "was never called");

    s_stub_profile_running = false;

    // 2026-09-28, A4 follow-up B: relay-OFF must never be blocked by the new
    // restore_in_flight gate either -- same shape as the profile check above.
    s_stub_restore_in_flight = true;

    owner_cmd_t cmd_off2 = { .type = CMD_SET_RELAY, .args.set_relay = { .relay = 1, .on = false } };
    owner_result_t r_off2;
    memset(&r_off2, 0, sizeof(r_off2));
    handle_set_relay(&cmd_off2, &r_off2);
    TEST_CHECK(r_off2.relay_result != KILN_IO_OWNER_RELAY_ERR_RUNNING,
               "a single relay-OFF write is not refused for a restore in flight");
    TEST_CHECK(r_off2.relay_result == KILN_IO_OWNER_RELAY_ERR_IO_FAIL,
               "the OFF write reached the real I/O call -- the mode gate never ran");

    owner_cmd_t cmd_mask_off2 = { .type = CMD_SET_RELAY_MASK, .args.set_relay_mask = { .mask = 0x0Fu, .value = 0x00u } };
    owner_result_t r_mask_off2;
    memset(&r_mask_off2, 0, sizeof(r_mask_off2));
    handle_set_relay_mask(&cmd_mask_off2, &r_mask_off2);
    TEST_CHECK(r_mask_off2.relay_result != KILN_IO_OWNER_RELAY_ERR_RUNNING,
               "an all-relays-off mask write is not refused for a restore in flight");
    TEST_CHECK(r_mask_off2.relay_result == KILN_IO_OWNER_RELAY_ERR_IO_FAIL,
               "the all-off mask write reached the real I/O call too -- any_on was false, so relay_on_blocked() "
               "was never called");

    s_stub_restore_in_flight = false;
}

static void test_relays_off_ms_saturates_below_the_relay_on_sentinel(void)
{
    /* H9 CT alarm: UINT32_MAX means "relay on". A stretch of every relay off
     * longer than 49.7 days must not collide with it. */
    kiln_io_t io;
    memset(&io, 0, sizeof(io));
    fake_time_reset_all();
    io.relays_all_off_since_us = 0;
    TEST_CHECK(kiln_io_relays_off_ms(&io) == 0u, "relays off since t=0 reads 0 ms at t=0");
    fake_time_advance_ms(60000u);
    TEST_CHECK(kiln_io_relays_off_ms(&io) == 60000u, "off-time reads the real elapsed ms");
    fake_time_advance_us((uint64_t)UINT32_MAX * 1000ull); /* > 49.7 days on top */
    TEST_CHECK(kiln_io_relays_off_ms(&io) != UINT32_MAX,
               "off-time past 49.7 days never equals the relay-on sentinel");
    TEST_CHECK(kiln_io_relays_off_ms(&io) == UINT32_MAX - 1u, "off-time saturates at UINT32_MAX - 1");
    io.relays_all_off_since_us = -1;
    TEST_CHECK(kiln_io_relays_off_ms(&io) == UINT32_MAX, "a relay on still reads the sentinel");
    TEST_CHECK(kiln_io_relays_off_ms(NULL) == UINT32_MAX, "NULL io reads the sentinel");
}

// -----------------------------------------------------------------------------
// owner_task() dispatch end to end (HOST_TEST_COVERAGE_GAPS round 2, R2-3).
// Pushes a real owner_cmd_t into the delivering ring queue, runs the REAL
// owner_task() until the ring is empty, and reads the module-owned result slot.
// -----------------------------------------------------------------------------
static kiln_io_t s_dispatch_io;
static int s_dispatch_dummy;

static owner_result_t dispatch(owner_cmd_t c)
{
    g_sx_calls = 0;
    s_dispatch_io.exp = (SX1509Class *)&s_dispatch_dummy;
    s_io = &s_dispatch_io;
    s_cmd_queue = (QueueHandle_t)&s_dispatch_dummy;
    s_slot_lock = xSemaphoreCreateMutex();
    s_slots[0].sem = xSemaphoreCreateBinary();
    s_slot_refcount[0] = 2; /* client + owner halves held, so the owner does not recycle the slot */
    memset(&s_slots[0].result, 0, sizeof(s_slots[0].result));
    c.slot = 0;
    g_stub_queue_ring_enabled = 1;
    g_stub_queue_ring_capacity = 4;
    g_stub_queue_ring_head = 0;
    g_stub_queue_ring_count = 1;
    memcpy(g_stub_queue_ring[0], &c, sizeof(c));
    g_stub_queue_ring_item_len[0] = sizeof(c);
    if (setjmp(s_task_exit) == 0) {
        owner_task(NULL);
    }
    g_stub_queue_ring_enabled = 0;
    return s_slots[0].result;
}

static void test_owner_task_dispatch_refuses_relay_pin_reconfig(void)
{
    TEST_SECTION("owner_task() dispatch -- SX reconfig of a relay pin is refused before the expander");
    s_stub_danger_mode = false; s_stub_safety_blocked = false; s_stub_updating = false;
    s_stub_crash_unacked = false; s_stub_profile_running = false;
    owner_cmd_t c;
    owner_result_t r;

    memset(&c, 0, sizeof(c)); c.type = CMD_SX_SET_DIR; c.args.sx_mask16.mask = 0x0001u;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_RELAY && g_sx_calls == 0, "SET_DIR on relay pin refused, expander untouched");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_SET_DIR; c.args.sx_mask16.mask = 0x0010u;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_sx_calls == 1, "SET_DIR on non-relay pin reaches the expander");

    memset(&c, 0, sizeof(c)); c.type = CMD_SX_SET_PULLUP; c.args.sx_mask16.mask = 0x8002u;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_RELAY && g_sx_calls == 0, "SET_PULLUP with a relay bit refused");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_SET_OPENDRAIN; c.args.sx_mask16.mask = 0x0008u;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_RELAY && g_sx_calls == 0, "SET_OPENDRAIN on Relay4 refused");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_SET_INT_MASK; c.args.sx_set_int_mask.mask = 0x0004u;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_RELAY && g_sx_calls == 0, "SET_INT_MASK on Relay3 refused");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_SET_INT_MASK; c.args.sx_set_int_mask.mask = 0x0100u;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_sx_calls == 1, "SET_INT_MASK on non-relay pin allowed");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_LED_DRIVER; c.args.sx_led_driver.pin = 2; c.args.sx_led_driver.enable = true;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_RELAY && g_sx_calls == 0, "LED_DRIVER on relay pin refused");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_LED_DRIVER; c.args.sx_led_driver.pin = 12;
    r = dispatch(c);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_sx_calls == 1, "LED_DRIVER on non-relay pin allowed");
}

static owner_result_t wr(uint8_t reg, uint8_t value)
{
    owner_cmd_t c;
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_WRITE_REG; c.args.sx_write_reg.reg = reg; c.args.sx_write_reg.value = value;
    g_sx_calls = 0;
    return dispatch(c);
}

static void test_owner_task_dispatch_write_reg_protects_relay_pins(void)
{
    TEST_SECTION("RELAYSTEP D2/D3 -- SX_WRITE_REG never changes a relay pin's data or pin set-up bits, never resets or re-clocks; other pins stay usable");
    s_stub_danger_mode = false; s_stub_updating = false; s_stub_crash_unacked = false; s_stub_safety_blocked = false;
    owner_result_t r;
    memset(g_fake_regs, 0, sizeof(g_fake_regs));
    g_fake_read_fail = false;

    /* every per-pin register of bank A (relay pins 0-3): a change of bits 0-3 is refused, the chip is not written */
    static const uint8_t bank_a_regs[] = { SX1509_REG_INPUT_DISABLE_A, SX1509_REG_LONG_SLEW_A, SX1509_REG_LOW_DRIVE_A,
        SX1509_REG_PULLUP_A, SX1509_REG_PULLDOWN_A, SX1509_REG_OPEN_DRAIN_A, SX1509_REG_POLARITY_A, SX1509_REG_DIR_A,
        SX1509_REG_DATA_A, SX1509_REG_INT_MASK_A, SX1509_REG_LED_ENABLE_A, SX1509_REG_DEBOUNCE_EN_A, SX1509_REG_HIGH_INPUT_A };
    for (size_t i = 0; i < sizeof(bank_a_regs); i++) {
        uint8_t reg = bank_a_regs[i];
        g_fake_regs[reg] = 0x00;
        r = wr(reg, 0x04);
        TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER && g_sx_calls == 0 && g_fake_regs[reg] == 0x00,
                   "bank A register: relay bit change refused, chip untouched");
        r = wr(reg, 0x10);
        TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_fake_regs[reg] == 0x10, "bank A register: non-relay pin bit still writable");
        g_fake_regs[reg] = 0x05; /* relay bits 0 and 2 currently set */
        r = wr(reg, 0x15);       /* same relay bits, other bit changes */
        if (reg == SX1509_REG_DATA_A) { /* a relay is ON: a raw 1 could re-close it after an all-off that went around this task */
            TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER && g_sx_calls == 0, "RegData with a relay bit set is refused even when unchanged");
            continue;
        }
        TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_fake_regs[reg] == 0x15, "relay bits unchanged: write allowed");
        r = wr(reg, 0x01);       /* clears relay bit 2 */
        TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER && g_fake_regs[reg] == 0x15, "clearing a relay bit raw is refused too (use ALL_RELAYS_OFF / SET_RELAY)");
    }
    /* the ON path that used to exist, and the polarity hole */
    memset(g_fake_regs, 0, sizeof(g_fake_regs));
    r = wr(SX1509_REG_DATA_A, 0x01);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER && g_sx_calls == 0, "raw RegData ON of a relay refused even with no fault");
    r = wr(SX1509_REG_POLARITY_A, 0x0F);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER && g_sx_calls == 0, "polarity of the relay pins refused (would close the relays)");
    /* bank B holds no relay pin: free */
    r = wr(SX1509_REG_POLARITY_B, 0xFF);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_fake_regs[SX1509_REG_POLARITY_B] == 0xFF, "bank B (pins 8-15) polarity writable");
    r = wr(SX1509_REG_DATA_B, 0xA5);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK && g_fake_regs[SX1509_REG_DATA_B] == 0xA5, "bank B data writable");
    /* interrupt sense: 2 bits per pin, 0x17 = pins 0-3 */
    r = wr(SX1509_REG_SENSE_LOW_A, 0x01);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER, "sense of a relay pin refused");
    r = wr(SX1509_REG_SENSE_HIGH_A, 0x01);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK, "sense of pins 4-7 allowed");
    /* per-pin LED registers: pin 2 (0x2F..0x31) refused, pin 12 (0x55..0x59) allowed */
    r = wr(0x2F, 0x10);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER, "LED register of relay pin 2 refused");
    r = wr(0x34, 0x10);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER, "LED register of relay pin 3 (last of its three) refused");
    r = wr(0x35, 0x10);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK, "LED register of pin 4 allowed");
    r = wr(0x59, 0x10);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK, "LED register of pin 12 allowed");
    /* registers that change the meaning of every pin, reset and test, unknown */
    static const uint8_t refused[] = { SX1509_REG_RESET, SX1509_REG_TEST_1, SX1509_REG_TEST_2, SX1509_REG_CLOCK, SX1509_REG_MISC,
        SX1509_REG_LEVEL_SHIFTER_1, SX1509_REG_LEVEL_SHIFTER_2, SX1509_REG_KEY_CONFIG_1, SX1509_REG_KEY_CONFIG_2, 0x6B, 0x7C, 0xFF };
    for (size_t i = 0; i < sizeof(refused); i++) {
        g_fake_regs[refused[i]] = 0;
        r = wr(refused[i], 0x12);
        TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_REFUSED_REGISTER && g_sx_calls == 0 && g_fake_regs[refused[i]] == 0,
                   "reset/test/clock/misc/level-shifter/keypad/unknown register refused");
    }
    r = wr(0x22, 0x03);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK, "debounce time allowed");
    r = wr(SX1509_REG_EVENT_STATUS_A, 0xFF);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK, "write-one-to-clear flags allowed");
    /* a failed chip read cannot be used to sneak a write through */
    g_fake_read_fail = true;
    r = wr(SX1509_REG_DATA_A, 0x00);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_IO_FAIL && g_sx_calls == 0, "relay-bit register with an unreadable chip: refused, I/O failure");
    r = wr(SX1509_REG_DATA_B, 0x01);
    TEST_CHECK(r.sx_result == KILN_IO_OWNER_SX_OK, "bank B needs no read");
    g_fake_read_fail = false;
}

static void test_authorized_on_queued_before_all_off_is_dropped(void)
{
    TEST_SECTION("LOW-3 -- an AUTHORIZED ON queued before a direct all-off must not close a relay afterward");
    owner_cmd_t c;
    owner_result_t r;
    memset(&c, 0, sizeof(c));
    c.type = CMD_SET_RELAY_MASK_AUTHORIZED;
    c.args.set_relay_mask.mask = 0x01u;
    c.args.set_relay_mask.value = 0x01u;

    s_dispatch_io.initialized = true;
    g_sx_dir_shadow = 0; /* relay pins read as outputs so an ON is not refused early */
    c.off_epoch = kiln_io_relay_off_epoch();
    g_sx_masked_writes = 0;
    r = dispatch(c);
    TEST_CHECK(r.err == ESP_OK, "ON stamped with the current epoch executes");
    TEST_CHECK(g_sx_masked_writes == 1 && g_sx_last_masked_value != 0, "current-epoch ON drove a relay pin high");

    (void)kiln_io_all_relays_off(&s_dispatch_io); /* the watchdog's direct all-off */
    g_sx_masked_writes = 0;
    r = dispatch(c); /* the stale ON (stamped before the all-off) lands now */
    TEST_CHECK(r.err != ESP_OK, "stale ON reports failure");
    TEST_CHECK(g_sx_masked_writes == 0 || g_sx_last_masked_value == 0, "stale ON did not drive any relay pin high");
    g_sx_dir_shadow = 0xFFFFu;
}

// K7 N8: a successful SX_RESET is a POR (every relay de-energised), so the owner must record
// "all relays off" in the off-tracker. Without it the on/off min_off_s hold would count from the
// stale ON note.
static void test_owner_task_sx_reset_notes_off_tracker(void)
{
    TEST_SECTION("owner_task() dispatch -- successful SX_RESET notes all-relays-off in the off-tracker");
    s_stub_danger_mode = false; s_stub_safety_blocked = false; s_stub_updating = false;
    s_stub_crash_unacked = false; s_stub_profile_running = false;
    relay_off_tracker_reset_all();
    owner_cmd_t c;
    bool saved_initialized = s_dispatch_io.initialized;
    s_dispatch_io.initialized = true;
    s_dispatch_io.relay_shadow = 0; s_dispatch_io.relay_rec_prev = 0; s_dispatch_io.relay_state_unknown = false;
    g_sx_dir_shadow = 0; /* relay pins are outputs */
    memset(&c, 0, sizeof(c)); c.type = CMD_SET_RELAY_MASK_AUTHORIZED; c.args.set_relay_mask.mask = 0x0Fu; c.args.set_relay_mask.value = 0x0Fu;
    c.off_epoch = kiln_io_relay_off_epoch(); /* the recorder in kiln_io.c notes the closing, as in production (RELAYREC) */
    (void)dispatch(c);
    TEST_CHECK(relay_off_tracker_held_s(0x0Fu) == 0.0f, "precondition: relays recorded ON");
    memset(&c, 0, sizeof(c)); c.type = CMD_SX_RESET; c.args.sx_reset.hard = false;
    owner_result_t r = dispatch(c);
    TEST_CHECK(r.err == ESP_OK, "soft reset + re-init succeeded");
    fake_time_advance_ms(5000);
    TEST_CHECK(relay_off_tracker_held_s(0x0Fu) > 0.0f, "N8: off-tracker records all relays OFF after a successful SX_RESET");
    s_dispatch_io.initialized = saved_initialized;
    g_sx_dir_shadow = 0xFFFFu;
}

static void test_hook_all_off_while_waiting(void) { (void)kiln_io_all_relays_off(NULL); }
static void test_epoch_compared_under_lock(void)
{
    TEST_SECTION("LOW-D -- the epoch is compared while the kiln_io lock is held (an all-off arriving while the owner waits for the lock makes the ON stale)");
    bool saved_initialized = s_dispatch_io.initialized;
    SX1509Class *saved_exp = s_dispatch_io.exp;
    BaseType_t saved_take_default = g_test_stub_semaphore_take_default;
    s_dispatch_io.initialized = true;
    s_dispatch_io.exp = (SX1509Class *)&s_dispatch_dummy;
    s_dispatch_io.io_lock = xSemaphoreCreateMutex();
    g_sx_dir_shadow = 0;
    g_test_stub_semaphore_take_default = 1;
    uint32_t sampled = kiln_io_relay_off_epoch();
    bool stale = false;
    g_sx_masked_writes = 0;
    g_test_stub_semaphore_take_hook = test_hook_all_off_while_waiting; /* fires inside the lock wait */
    (void)kiln_io_set_relay_mask_if_epoch(&s_dispatch_io, 0x01u, 0x01u, sampled, &stale);
    g_test_stub_semaphore_take_hook = 0;
    TEST_CHECK(stale, "an all-off during the lock wait makes the ON stale (compare is under the lock)");
    TEST_CHECK(g_sx_masked_writes == 0 || g_sx_last_masked_value == 0, "the stale ON drove no relay pin high");
    s_dispatch_io.io_lock = NULL;
    g_sx_dir_shadow = 0xFFFFu;
    g_test_stub_semaphore_take_default = saved_take_default;
    s_dispatch_io.initialized = saved_initialized;
    s_dispatch_io.exp = saved_exp;
}

static void test_epoch_stamp_and_stale_semantics(void)
{
    TEST_SECTION("LOW-E/LOW-D -- post stamps the live epoch; stale OFF-only is not INVALID_STATE; epoch bumps on a failed all-off");
    s_dispatch_io.initialized = true;
    g_sx_dir_shadow = 0;

    /* The real post function stamps the current epoch (the queued item is captured by the queue stub). */
    s_cmd_queue = (QueueHandle_t)&s_dispatch_dummy;
    g_stub_queue_item_size = sizeof(owner_cmd_t);
    memset(g_stub_last_queue_item, 0xEE, sizeof(g_stub_last_queue_item));
    uint32_t e0 = kiln_io_relay_off_epoch();
    (void)kiln_io_owner_command_set_relay_mask_authorized(0x01u, 0x01u);
    owner_cmd_t posted;
    memcpy(&posted, g_stub_last_queue_item, sizeof(posted));
    TEST_CHECK(posted.type == CMD_SET_RELAY_MASK_AUTHORIZED && posted.off_epoch == e0,
               "post stamped off_epoch with the current epoch");
    (void)kiln_io_owner_command_set_relay_mask_authorized_since(0x01u, 0x01u, e0 + 7u);
    memcpy(&posted, g_stub_last_queue_item, sizeof(posted));
    TEST_CHECK(posted.off_epoch == e0 + 7u, "_since post carries the caller's epoch, not a post-time sample");

    /* The epoch bumps even when the locked all-off fails (invalid io). */
    uint32_t before = kiln_io_relay_off_epoch();
    esp_err_t e = kiln_io_all_relays_off(NULL);
    TEST_CHECK(e != ESP_OK, "all-off on a NULL io fails");
    TEST_CHECK(kiln_io_relay_off_epoch() == before + 1u, "epoch bumped although the all-off failed");

    /* A stale OFF-only command never reports INVALID_STATE. */
    owner_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.type = CMD_SET_RELAY_MASK_AUTHORIZED;
    c.args.set_relay_mask.mask = 0x01u;
    c.args.set_relay_mask.value = 0x00u;
    c.off_epoch = before; /* stale */
    owner_result_t r = dispatch(c);
    TEST_CHECK(r.err == ESP_OK, "stale OFF-only command succeeds, never INVALID_STATE");

    /* LOW-D: the helper compares under the lock. */
    bool stale = false;
    g_sx_masked_writes = 0;
    e = kiln_io_set_relay_mask_if_epoch(&s_dispatch_io, 0x01u, 0x01u, before, &stale);
    TEST_CHECK(stale, "helper reports a stale ON");
    TEST_CHECK(g_sx_masked_writes == 0 || g_sx_last_masked_value == 0, "stale ON drove no relay pin high");
    g_sx_dir_shadow = 0xFFFFu;
}

int main(void)
{
    g_test_stub_semaphore_take_default = 1; /* kiln_io_lock() must really be taken (K7 MED-2) */
    TEST_SECTION("kiln_io_owner relay-pin gates");

    test_relay_pin_mask_is_the_four_relay_pins();
    test_led_driver_refused_on_every_relay_pin();
    test_led_driver_still_works_on_a_genuine_led_pin();
    test_mask_gate_refuses_any_mask_that_touches_a_relay_bit();
    test_mask_gate_allows_masks_that_never_touch_a_relay_bit();
    test_relay_on_blocked_gates_on_unacknowledged_crash_report();
    test_relay_on_blocked_precedence_with_multiple_gates_active();
    test_relay_on_blocked_danger_mode_bypasses_every_gate();
    test_relay_on_blocked_gates_on_profile_run();
    test_relay_on_blocked_gates_on_autotune_run();
    test_relay_on_blocked_gates_on_restore_in_flight();
    test_relay_on_blocked_crash_unack_precedes_running();
    test_relay_on_blocked_danger_mode_does_not_bypass_mode_gate();
    test_relay_off_writes_pass_through_while_running();
    test_relays_off_ms_saturates_below_the_relay_on_sentinel();
    test_owner_task_dispatch_refuses_relay_pin_reconfig();
    test_owner_task_dispatch_write_reg_protects_relay_pins();
    test_authorized_on_queued_before_all_off_is_dropped();
    test_owner_task_sx_reset_notes_off_tracker();
    test_epoch_stamp_and_stale_semantics();
    test_epoch_compared_under_lock();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures > 0 ? 1 : 0;
}
