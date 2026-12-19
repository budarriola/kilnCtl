// test_update_task_reboot_policy.c -- BEHAVIOURAL test of the pure decision
// behind update_task_reboot_allowed() (SAFETY_CMD_REBOOT, 0x29).
//
// test_reboot_in_place_wiring.c's test_reboot_allowed_is_the_armed_gate_only()
// could only scan update_task.c's SOURCE TEXT for the right identifiers
// (strstr(body, "KILNLINK_REBOOT_RESULT_REASON_ARMED") etc), because
// update_task.c pulls in FreeRTOS.h/pico headers that do not exist off
// target. That scan is satisfied by the identifiers merely being present in
// the function body -- deleting the string literal breaks it, but so would
// nothing else: it proves no relationship between INPUT (relay state,
// transfer state) and OUTPUT (the returned bool and reason code). A version
// of update_task_reboot_allowed() that always refused with ARMED regardless
// of input, or that swapped the two conditions, or that returned the wrong
// reason for the right condition, would pass that scan unchanged.
//
// This file drives the REAL production decision table
// (update_task_reboot_policy_decide(), update_task_reboot_policy.c -- linked
// in for real, not restated) across the full 2x2 state matrix and asserts
// both the returned bool and the reason code every time.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"

#include "kilnlink/kilnlink_reboot_result.h"
#include "kilnlink/kilnlink_rollback_result.h"
#include "kilnlink/saftyfw_image_identity.h"
#include "tasks/update_task_reboot_policy.h"
#include "../src/boot_reason.h"
#include "../src/safety_guards.h"
#include "fake_scratch.h"

static void test_neither_armed_nor_transfer_allows(void)
{
    TEST_SECTION("update_task_reboot_policy_decide -- relay open, no transfer -> allowed");

    const char *reason = NULL;
    uint8_t reason_code = 0xFF;
    bool allowed = update_task_reboot_policy_decide(false, false, false, 0, true, false, &reason, &reason_code);

    TEST_CHECK(allowed, "neither condition is true -- the reboot is allowed");
    TEST_CHECK(reason_code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_NONE,
               "allowed decision reports reason NONE");
    TEST_CHECK(reason != NULL && strcmp(reason, "ok") == 0,
               "allowed decision's human reason string is \"ok\"");
}

static void test_armed_alone_refuses_with_armed_reason(void)
{
    TEST_SECTION("update_task_reboot_policy_decide -- relay ARMED, no transfer -> refused ARMED");

    const char *reason = NULL;
    uint8_t reason_code = 0xFF;
    bool allowed = update_task_reboot_policy_decide(true, false, false, 0, true, false, &reason, &reason_code);

    TEST_CHECK(!allowed, "an energized relay refuses the reboot");
    TEST_CHECK(reason_code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ARMED,
               "the refusal reports reason ARMED, not TRANSFER_ACTIVE or NONE");
    TEST_CHECK(reason != NULL && strstr(reason, "ARMED") != NULL,
               "the human reason string names the relay as ARMED");
}

static void test_transfer_alone_refuses_with_transfer_reason(void)
{
    TEST_SECTION("update_task_reboot_policy_decide -- relay open, transfer ACTIVE -> refused "
                 "TRANSFER_ACTIVE");

    const char *reason = NULL;
    uint8_t reason_code = 0xFF;
    bool allowed = update_task_reboot_policy_decide(false, true, false, 0, true, false, &reason, &reason_code);

    TEST_CHECK(!allowed, "an in-progress transfer refuses the reboot");
    TEST_CHECK(reason_code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE,
               "the refusal reports reason TRANSFER_ACTIVE, not ARMED or NONE -- this is "
               "exactly the case sw_reset_http.c's opus-review fix (2026-09-09) exists for: "
               "the ESP must not tell the operator the relay is armed when the real cause is "
               "an in-flight transfer");
    TEST_CHECK(reason != NULL && strstr(reason, "transfer") != NULL,
               "the human reason string names the transfer, not the relay");
}

static void test_both_true_prefers_armed(void)
{
    TEST_SECTION("update_task_reboot_policy_decide -- BOTH relay ARMED and transfer ACTIVE -> "
                 "refused ARMED (checked first)");

    const char *reason = NULL;
    uint8_t reason_code = 0xFF;
    bool allowed = update_task_reboot_policy_decide(true, true, false, 0, true, false, &reason, &reason_code);

    TEST_CHECK(!allowed, "both conditions true still refuses");
    TEST_CHECK(reason_code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ARMED,
               "when both are true, ARMED is reported -- the more urgent fact (live heating "
               "permission) takes priority over the transfer-in-progress refusal");
}

// Every out-param is documented as optional; a caller (a future one, or a
// test) passing NULL for either must not crash.
static void test_null_out_params_tolerated(void)
{
    TEST_SECTION("update_task_reboot_policy_decide -- NULL out_reason/out_reason_code do not crash");

    bool allowed_a = update_task_reboot_policy_decide(true, false, false, 0, true, false, NULL, NULL);
    TEST_CHECK(!allowed_a, "ARMED refusal still returned with both out-params NULL");

    uint8_t reason_code = 0xFF;
    bool allowed_b = update_task_reboot_policy_decide(false, true, false, 0, true, false, NULL, &reason_code);
    TEST_CHECK(!allowed_b, "TRANSFER_ACTIVE refusal returned with out_reason NULL");
    TEST_CHECK(reason_code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE,
               "out_reason_code is still written when out_reason is NULL");

    const char *reason = NULL;
    bool allowed_c = update_task_reboot_policy_decide(false, false, false, 0, true, false, &reason, NULL);
    TEST_CHECK(allowed_c, "allowed decision returned with out_reason_code NULL");
    TEST_CHECK(reason != NULL && strcmp(reason, "ok") == 0,
               "out_reason is still written when out_reason_code is NULL");
}

// Guard audit 2026-10-14 A1: S9 (welded K4) latched refuses reboot and rollback.
static void test_a1_s9_latched_refuses_reboot(void)
{
    TEST_SECTION("A1 reboot policy -- S9 latched, relay open, no transfer -> refused TRIP_INEFFECTIVE");

    const char *reason = NULL;
    uint8_t code = 0xFF;
    bool allowed = update_task_reboot_policy_decide(false, false, true, 0, true, false, &reason, &code);
    TEST_CHECK(!allowed, "S9 latched refuses the reboot (a reboot would clear the latch)");
    TEST_CHECK(code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE,
               "refusal reports TRIP_INEFFECTIVE");
    TEST_CHECK(reason != NULL && strstr(reason, "S9") != NULL, "reason string names S9");

    code = 0xFF;
    allowed = update_task_reboot_policy_decide(true, false, true, 0, true, false, &reason, &code);
    TEST_CHECK(!allowed && code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ARMED,
               "ARMED is still reported first when both ARMED and S9");

    code = 0xFF;
    allowed = update_task_reboot_policy_decide(false, true, true, 0, true, false, &reason, &code);
    TEST_CHECK(!allowed && code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE,
               "S9 is reported before TRANSFER_ACTIVE");

    allowed = update_task_reboot_policy_decide(false, false, true, 0, true, false, NULL, NULL);
    TEST_CHECK(!allowed, "S9 refusal survives NULL out-params");

    allowed = update_task_reboot_policy_decide(false, false, false, 0, true, false, &reason, &code);
    TEST_CHECK(allowed, "no S9 -> other trip reasons are NOT refused (benign reboot resumes)");
}

static void test_a1_rollback_gate(void)
{
    TEST_SECTION("A1 rollback gate -- ARMED, S9, and allowed");

    const char *reason = NULL;
    uint8_t code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(true, false, 0, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_ARMED,
               "ARMED refuses with ARMED");
    code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(false, true, 0, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_TRIP_INEFFECTIVE,
               "S9 latched refuses with TRIP_INEFFECTIVE");
    TEST_CHECK(reason != NULL && strstr(reason, "S9") != NULL, "S9 reason string names S9");
    code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(true, true, 0, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_ARMED,
               "both -> ARMED first");
    code = 0xFE;
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0, true, false, &reason, &code) && code == 0xFE,
               "neither -> allowed, code untouched");
    TEST_CHECK(!update_task_rollback_gate_decide(false, true, 0, true, false, NULL, NULL),
               "NULL out-params tolerated");
}

static void test_rollback_latched_trip_gate(void)
{
    TEST_SECTION("update_task_rollback_gate_decide -- latched trip mask other than S6a refuses");
    const char *reason = NULL;
    uint8_t code = 0xFF;
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0x0020, true, false, &reason, &code),
               "S6a (0x0020) alone allowed");
    code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0001, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_UNKNOWN,
               "S1 (0x0001) refused");
    code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0021, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_UNKNOWN,
               "mixed 0x0021 refused");
    code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(true, false, 0x0001, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_ARMED,
               "ARMED precedes trip mask");
    code = 0xFF;
    TEST_CHECK(!update_task_rollback_gate_decide(false, true, 0x0001, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_TRIP_INEFFECTIVE,
               "S9 precedes trip mask");
}

static void test_latched_trip_mask_gate(void)
{
    TEST_SECTION("update_task_reboot_policy_decide -- latched trip mask other than S6a refuses");
    const char *reason = NULL;
    uint8_t code = 0xFF;
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0020, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_NONE,
               "S6a (0x0020) alone is allowed: the ESP update path may clear it");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0001, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_UNKNOWN,
               "S1 (0x0001) latched refuses");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0040, true, false, NULL, NULL),
               "S6b (0x0040) latched refuses");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0021, true, false, NULL, NULL),
               "S6a combined with another bit refuses (exactly 0x0020 only)");
    TEST_CHECK(!update_task_reboot_policy_decide(true, false, false, 0x0001, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ARMED,
               "ARMED still reports first");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, true, 0x0200, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE,
               "S9 still reports TRIP_INEFFECTIVE, ahead of the generic trip refusal");
    TEST_CHECK(!update_task_reboot_policy_decide(false, true, false, 0x0001, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_UNKNOWN,
               "trip refusal precedes TRANSFER_ACTIVE");
}

static void test_estop_update_gates(void)
{
    TEST_SECTION("S7 latch (owner 2026-11-29 + review M5): S7-only (optionally S6a) never blocks BEGIN/REBOOT/rollback, any E-stop level; other bits always refuse");
    const char *reason = NULL;
    uint8_t code = 0xFF;

    TEST_CHECK(update_task_estop_latch_updatable(0x0080), "S7 alone -> updatable (E-stop level is not an input)");
    TEST_CHECK(update_task_estop_latch_updatable(0x00A0), "DEFENSIVE only (the Pico never sends a multi-bit mask): S7|S6a tolerated");
    TEST_CHECK(!update_task_estop_latch_updatable(0x0020), "S6a alone is not an S7 latch");
    TEST_CHECK(!update_task_estop_latch_updatable(0x0000), "no trip is not an S7 latch");
    TEST_CHECK(!update_task_estop_latch_updatable(0x0081), "S7|S1 refused");
    TEST_CHECK(!update_task_estop_latch_updatable(0x0880), "S7|S12 refused");

    TEST_CHECK(update_task_begin_trip_gate_ok(0x0000), "BEGIN: nothing latched ok");
    TEST_CHECK(update_task_begin_trip_gate_ok(0x0080), "BEGIN: S7-only latch ok (E-stop released or pressed alike)");
    TEST_CHECK(update_task_begin_trip_gate_ok(0x00A0), "BEGIN: DEFENSIVE only, not a reachable scenario: S7|S6a tolerated");
    TEST_CHECK(!update_task_begin_trip_gate_ok(0x0020), "BEGIN: S6a alone still refused (unchanged)");
    TEST_CHECK(!update_task_begin_trip_gate_ok(0x0001), "BEGIN: S1 refused");
    TEST_CHECK(!update_task_begin_trip_gate_ok(0x0800), "BEGIN: S12 refused");
    TEST_CHECK(!update_task_begin_trip_gate_ok(0x0081), "BEGIN: S7|S1 refused");

    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0080, true, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_NONE,
               "reboot: S7-only allowed");
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x00A0, true, false, NULL, NULL),
               "reboot: DEFENSIVE only, not a reachable scenario: S7|S6a tolerated");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0081, true, false, NULL, NULL), "reboot: S7|S1 refused");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0880, true, false, NULL, NULL), "reboot: S7|S12 refused");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0001, true, false, NULL, NULL), "reboot: S1 refused");
    TEST_CHECK(!update_task_reboot_policy_decide(true, false, false, 0x0080, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ARMED,
               "reboot: ARMED still refuses with S7");
    TEST_CHECK(!update_task_reboot_policy_decide(false, true, false, 0x0080, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE,
               "reboot: transfer still refuses with S7");

    code = 0xFF;
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0x0080, true, false, &reason, &code), "rollback: S7-only allowed");
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0x00A0, true, false, NULL, NULL),
               "rollback: DEFENSIVE only, not a reachable scenario: S7|S6a tolerated");
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0081, true, false, NULL, NULL), "rollback: S7|S1 refused");
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0880, true, false, NULL, NULL), "rollback: S7|S12 refused");
    TEST_CHECK(!update_task_rollback_gate_decide(true, false, 0x0080, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_ARMED,
               "rollback: ARMED still refuses with S7");
    TEST_CHECK(!update_task_rollback_gate_decide(false, true, 0x0080, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_TRIP_INEFFECTIVE,
               "rollback: S9 still refuses with S7");
}

static void test_s7_reboot_and_rollback_need_estop_pressed(void)
{
    TEST_SECTION("MED-2: S7 latched + E-stop released -> BEGIN ok, reboot/rollback refused; pressed -> allowed");
    const char *reason = NULL;
    uint8_t code = 0xFE;
    TEST_CHECK(update_task_begin_trip_gate_ok(0x0080), "BEGIN: S7 latched with E-stop released still accepted");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0080, false, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ESTOP_RELEASED && reason != NULL,
               "reboot: S7 + E-stop released refused (next image may not restore the latch)");
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0080, true, false, NULL, NULL),
               "reboot: S7 + E-stop pressed allowed");
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0000, false, false, NULL, NULL),
               "reboot: no trip, E-stop released allowed");
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0020, false, false, NULL, NULL),
               "reboot: S6a alone, E-stop released allowed (unchanged)");
    code = 0xFE;
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0080, false, false, &reason, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_UNKNOWN,
               "rollback: S7 + E-stop released refused");
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0x0080, true, false, NULL, NULL),
               "rollback: S7 + E-stop pressed allowed");
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0x0000, false, false, NULL, NULL),
               "rollback: no trip, E-stop released allowed");
}

static void test_s7_only_update_reboot_keeps_latch(void)
{
    TEST_SECTION("review M5: S7 latched + E-stop PRESSED -> gate allows the update reboot, latch persisted, restored after boot, and still set after a second reboot");
    fake_scratch_reset_all();
    // The latch as safety_core writes it in-run (flagged), then the deliberate update reboot marks it again.
    boot_reason_latch_trip(BOOT_REASON_TRIP_ESTOP_VALUE);
    TEST_CHECK(update_task_begin_trip_gate_ok(0x0080) &&
                   update_task_reboot_policy_decide(false, false, false, 0x0080, true, false, NULL, NULL),
               "S7-only gates open with the E-stop pressed");
    boot_reason_mark_deliberate_reboot(BOOT_REASON_TRIP_ESTOP_VALUE);
    saftyfw_boot_reason_t b = boot_reason_read(false, false);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "latch restored after the update reboot");
    // main.c restores without clearing; a further (rollback/crash) reboot restores it again.
    b = boot_reason_read(true, true);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "latch still set after a later reboot (never erased by the update)");
}

static void test_s7_latch_persists_across_deliberate_reboot(void)
{
    TEST_SECTION("boot_reason: a latched S7 restores after any reboot kind; cleared/other cases do not");
    fake_scratch_reset_all();
    boot_reason_mark_deliberate_reboot(BOOT_REASON_TRIP_ESTOP_VALUE);
    saftyfw_boot_reason_t b = boot_reason_read(false, false);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "S7 latched at deliberate reboot -> restore");
    // Failed-update rollback: the new image hangs, the bootloader watchdog (TIMER) resets: still restores.
    b = boot_reason_read(true, true);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "watchdog/rollback boot with the flag set restores S7");
    // In-run latch (safety_core) is written flagged, so a crash or watchdog loop after step 3 re-restores.
    fake_scratch_reset_all();
    boot_reason_latch_trip(BOOT_REASON_TRIP_ESTOP_VALUE);
    b = boot_reason_read(true, true);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "in-run S7 latch survives a crash/watchdog reboot");
    b = boot_reason_read(false, false);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "crash after restore re-restores (scratch kept until a clear)");
    // Flag set, then operator clear wipes it: never comes back.
    boot_reason_clear_trip();
    b = boot_reason_read(true, true);
    TEST_CHECK(!boot_reason_estop_latched_at_reboot(&b), "flag set then cleared does not restore");
    // Deliberate reboot with nothing latched wipes a stale value.
    fake_scratch_reset_all();
    boot_reason_latch_trip(BOOT_REASON_TRIP_ESTOP_VALUE);
    boot_reason_mark_deliberate_reboot(0u);
    b = boot_reason_read(false, false);
    TEST_CHECK(!boot_reason_estop_latched_at_reboot(&b) && !b.trip_reason_valid,
               "deliberate reboot with nothing latched wipes a stale ESTOP reason");
    // Another reason latched: kept UNFLAGGED so the boot is non-benign (AT-15 own-TC ride-through) and no S7 restore.
    fake_scratch_reset_all();
    boot_reason_mark_deliberate_reboot(6u); // S6a
    b = boot_reason_read(false, false);
    TEST_CHECK(b.trip_reason_valid && b.trip_reason == 6u && !boot_reason_estop_latched_at_reboot(&b),
               "S6a latched at a deliberate reboot stays recorded and does not restore S7");
    TEST_CHECK(!(!b.watchdog_caused_reboot && !b.trip_reason_valid),
               "AT-15 benign-boot predicate (main.c own_ok_persist_boot_read arg) stays false with S6a latched");
    fake_scratch_reset_all();
    boot_reason_clear_trip();
    boot_reason_latch_trip(1u | BOOT_REASON_REBOOT_LATCHED_FLAG);
    b = boot_reason_read(false, false);
    TEST_CHECK(!boot_reason_estop_latched_at_reboot(&b), "flagged non-ESTOP reason never restores");
    // L1: S9 (K4 welded) survives a watchdog reset the same way.
    fake_scratch_reset_all();
    boot_reason_latch_trip(BOOT_REASON_TRIP_S9_VALUE);
    b = boot_reason_read(true, false);
    TEST_CHECK(boot_reason_s9_latched_at_watchdog(&b), "L1: watchdog boot with scratch S9 -> restore");
    b = boot_reason_read(false, false);
    TEST_CHECK(!boot_reason_s9_latched_at_watchdog(&b), "L1: non-watchdog boot does not restore S9");
    fake_scratch_reset_all();
    boot_reason_latch_trip(6u);
    b = boot_reason_read(true, false);
    TEST_CHECK(!boot_reason_s9_latched_at_watchdog(&b), "L1: another latched reason does not restore S9");
    fake_scratch_reset_all();
    b = boot_reason_read(true, false);
    TEST_CHECK(!boot_reason_s9_latched_at_watchdog(&b), "L1: invalid scratch does not restore S9");
    // Restore pending (S7 not yet latched): S6a latching first must not displace the persisted S7.
    fake_scratch_reset_all();
    boot_reason_latch_trip(BOOT_REASON_TRIP_ESTOP_VALUE);
    boot_reason_hold_estop(true);
    boot_reason_latch_trip(6u); // S6a latched before the restored S7
    b = boot_reason_read(true, true);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "pending restore: raw watchdog boot after S6a still restores S7");
    boot_reason_mark_deliberate_reboot(6u);
    b = boot_reason_read(false, false);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "pending restore: deliberate reboot with S6a still restores S7");
    boot_reason_clear_trip(); // operator clears S6a before S7 latched
    b = boot_reason_read(true, true);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "pending restore: clearing S6a does not wipe the S7 latch");
    boot_reason_hold_estop(false); // S7 latched, restore consumed
    boot_reason_clear_trip();
    b = boot_reason_read(false, false);
    TEST_CHECK(!boot_reason_estop_latched_at_reboot(&b), "after the hold ends an accepted clear wipes S7");
    fake_scratch_reset_all();
    b = boot_reason_read(false, false);
    TEST_CHECK(!boot_reason_estop_latched_at_reboot(&b), "power-on (no magic) does not restore");
    TEST_CHECK(!boot_reason_estop_latched_at_reboot(NULL), "NULL tolerated");
}

static void test_s9_evidence_gate(void)
{
    TEST_SECTION("safety_guards_s9_evidence_building: reboot/rollback refuse while S9 evidence builds");
    safety_guard_state_t st;
    safety_guards_reset(&st);
    TEST_CHECK(!safety_guards_s9_evidence_building(&st, false, true, true), "untripped -> no evidence");
    st.is_tripped = true;
    st.s9_verify_active = true;
    TEST_CHECK(safety_guards_s9_evidence_building(&st, false, true, true), "verify active + current -> building");
    TEST_CHECK(!safety_guards_s9_evidence_building(&st, false, false, true), "verify active, no current -> not");
    TEST_CHECK(!safety_guards_s9_evidence_building(&st, false, true, false), "uncommissioned chain -> not");
    TEST_CHECK(!safety_guards_s9_evidence_building(&st, true, true, true), "sensing disabled -> not");
    st.s9_verify_active = false;
    st.s9_current_present_streak = 2u;
    TEST_CHECK(safety_guards_s9_evidence_building(&st, false, false, false), "streak started -> building");
    TEST_CHECK(!safety_guards_s9_evidence_building(NULL, false, true, true), "NULL tolerated");
    uint8_t code = 0;
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, true, 0x0080, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE,
               "reboot refused when the S9-evidence flag is passed");
    TEST_CHECK(!update_task_rollback_gate_decide(false, true, 0x0080, true, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_TRIP_INEFFECTIVE,
               "rollback refused when the S9-evidence flag is passed");
}

// A fake slot image: padding, then optionally a v2 and/or v3 identity record carrying `caps`.
static size_t build_fake_image(uint8_t *img, size_t cap, bool with_v2, bool with_v3, uint32_t caps)
{
    memset(img, 0xFF, cap);
    saftyfw_image_identity_t v2;
    memset(&v2, 0, sizeof(v2));
    v2.magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0;
    v2.magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1;
    v2.record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION;
    v2.commit_len = 7;
    memcpy(v2.commit, "abc1234", 7);
    v2.magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END;
    saftyfw_image_identity_v3_t v3;
    memset(&v3, 0, sizeof(v3));
    v3.magic0 = SAFTYFW_IMAGE_IDENTITY_MAGIC0;
    v3.magic1 = SAFTYFW_IMAGE_IDENTITY_MAGIC1;
    v3.record_version = SAFTYFW_IMAGE_IDENTITY_RECORD_VERSION_V3;
    v3.commit_len = 7;
    memcpy(v3.commit, "abc1234", 7);
    v3.capability_flags = caps;
    v3.magic_end = SAFTYFW_IMAGE_IDENTITY_MAGIC_END;
    if (with_v2) {
        memcpy(img + 128, &v2, sizeof(v2));
    }
    if (with_v3) {
        memcpy(img + 256, &v3, sizeof(v3));
    }
    return cap;
}

static void test_s7_persist_image_lets_released_estop_reboot(void)
{
    TEST_SECTION("S7 capability: S7 latched + E-stop released + new image with S7_PERSIST -> reboot allowed and S7 restored after it");
    uint8_t img[512];
    size_t n = build_fake_image(img, sizeof(img), true, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    TEST_CHECK(update_task_image_has_s7_persist(img, n), "image with a v3 record carrying S7_PERSIST is recognised");
    const char *reason = NULL;
    uint8_t code = 0xFE;
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0080, false, true, &reason, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_NONE,
               "reboot allowed: S7 latched, released, image persists S7");
    // Host-level restore path: the latch written by the in-run S7 trip survives the deliberate reboot.
    fake_scratch_reset_all();
    boot_reason_latch_trip(BOOT_REASON_TRIP_ESTOP_VALUE);
    boot_reason_mark_deliberate_reboot(BOOT_REASON_TRIP_ESTOP_VALUE);
    saftyfw_boot_reason_t b = boot_reason_read(false, false);
    TEST_CHECK(boot_reason_estop_latched_at_reboot(&b), "S7 still latched after the reboot (restore path), E-stop released");
    TEST_CHECK(update_task_rollback_gate_decide(false, false, 0x0080, false, true, NULL, NULL),
               "rollback allowed: S7 latched, released, rollback target persists S7");
    // Other refusals are untouched by the capability.
    TEST_CHECK(!update_task_reboot_policy_decide(true, false, false, 0x0080, false, true, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ARMED,
               "S7_PERSIST does not bypass ARMED");
    TEST_CHECK(!update_task_reboot_policy_decide(false, true, false, 0x0080, false, true, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE,
               "S7_PERSIST does not bypass TRANSFER_ACTIVE");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, true, 0x0080, false, true, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE,
               "S7_PERSIST does not bypass S9");
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0040, false, true, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_UNKNOWN,
               "S7_PERSIST does not let another latched trip be erased");
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0040, false, true, NULL, &code),
               "S7_PERSIST does not let a rollback erase another trip");
}

static void test_image_without_s7_persist_still_refused(void)
{
    TEST_SECTION("S7 capability: images without the bit are refused as before (reboot and rollback)");
    uint8_t img[512];
    size_t n = build_fake_image(img, sizeof(img), true, false, 0u);
    TEST_CHECK(!update_task_image_has_s7_persist(img, n), "v2-only image has no S7_PERSIST");
    n = build_fake_image(img, sizeof(img), true, true, 0u);
    TEST_CHECK(!update_task_image_has_s7_persist(img, n), "v3 record with flags 0 has no S7_PERSIST");
    n = build_fake_image(img, sizeof(img), true, true, 0x2u);
    TEST_CHECK(!update_task_image_has_s7_persist(img, n), "unknown capability bit alone is not S7_PERSIST");
    n = build_fake_image(img, sizeof(img), false, false, 0u);
    TEST_CHECK(!update_task_image_has_s7_persist(img, n) && !update_task_image_has_s7_persist(NULL, 0),
               "no record / NULL image has no S7_PERSIST");
    uint8_t code = 0;
    TEST_CHECK(!update_task_reboot_policy_decide(false, false, false, 0x0080, false, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_REBOOT_RESULT_REASON_ESTOP_RELEASED,
               "reboot refused ESTOP_RELEASED without the capability");
    TEST_CHECK(!update_task_rollback_gate_decide(false, false, 0x0080, false, false, NULL, &code) &&
                   code == (uint8_t)KILNLINK_ROLLBACK_RESULT_REASON_UNKNOWN,
               "rollback refused without the capability on the target");
    TEST_CHECK(update_task_reboot_policy_decide(false, false, false, 0x0080, true, false, NULL, NULL) &&
                   update_task_rollback_gate_decide(false, false, 0x0080, true, false, NULL, NULL),
               "E-stop pressed still allows both without the capability");
}

static void test_s7_persist_v3_must_match_v2(void)
{
    TEST_SECTION("L1: a v3 record that does not match the image's v2 record (or has no v2) never grants S7_PERSIST");
    uint8_t img[512];
    size_t n = build_fake_image(img, sizeof(img), true, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    TEST_CHECK(update_task_image_has_s7_persist(img, n), "matching v2+v3 grants");
    img[256 + offsetof(saftyfw_image_identity_v3_t, commit)] = 'x';
    TEST_CHECK(!update_task_image_has_s7_persist(img, n), "v3 with a different commit does not grant");
    n = build_fake_image(img, sizeof(img), true, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    img[256 + offsetof(saftyfw_image_identity_v3_t, link_protocol_version)] ^= 1u;
    TEST_CHECK(!update_task_image_has_s7_persist(img, n), "v3 with a different link protocol does not grant");
    n = build_fake_image(img, sizeof(img), false, true, SAFTYFW_IMAGE_CAP_S7_PERSIST);
    TEST_CHECK(!update_task_image_has_s7_persist(img, n), "v3 without any v2 record does not grant");
}

static void test_s7_slots_to_check_policy(void)
{
    TEST_SECTION("review M1: which slots' S7_PERSIST the reboot/rollback gates need");
    // Normal post-update: running image (other slot after the swap) is VALID -> only the active slot is checked.
    update_task_s7_slots_t s = update_task_s7_slots_to_check(false, false, false, true);
    TEST_CHECK(s.check_active && !s.check_other, "active VALID: only the active slot is checked");
    TEST_CHECK(update_task_s7_slots_all_persist(s, true, false), "active VALID with the bit: allowed (other slot irrelevant)");
    TEST_CHECK(!update_task_s7_slots_all_persist(s, false, true), "active VALID without the bit: refused");
    // Freshly installed trial image, previous (running) image in the other slot has the bit: allowed.
    s = update_task_s7_slots_to_check(false, false, true, true);
    TEST_CHECK(s.check_active && s.check_other, "active PENDING_VERIFY + bootable fallback: both slots are checked");
    TEST_CHECK(update_task_s7_slots_all_persist(s, true, true), "trial image and fallback both carry the bit: allowed");
    TEST_CHECK(!update_task_s7_slots_all_persist(s, true, false), "trial image has the bit but the fallback does not: refused");
    TEST_CHECK(!update_task_s7_slots_all_persist(s, false, true), "fallback has the bit but the trial image does not: refused");
    // Fallback not bootable: nothing to fall back to, only the active slot counts.
    s = update_task_s7_slots_to_check(false, false, true, false);
    TEST_CHECK(s.check_active && !s.check_other, "active PENDING_VERIFY, fallback not bootable: only the active slot is checked");
    TEST_CHECK(update_task_s7_slots_all_persist(s, true, false), "...and it is allowed when the active slot has the bit");
    // Rollback: target (other) slot only; refused when rollback itself is not allowed.
    s = update_task_s7_slots_to_check(true, true, true, true);
    TEST_CHECK(!s.check_active && s.check_other, "rollback checks the target slot only");
    TEST_CHECK(update_task_s7_slots_all_persist(s, false, true), "rollback allowed when the target has the bit, running image irrelevant");
    TEST_CHECK(!update_task_s7_slots_all_persist(s, true, false), "rollback refused when the target lacks the bit");
    s = update_task_s7_slots_to_check(true, false, false, true);
    TEST_CHECK(!s.check_active && !s.check_other && !update_task_s7_slots_all_persist(s, true, true),
               "rollback not allowed by the bootloader rules: nothing checked, refused");
}

void run_test_update_task_reboot_policy(void)
{
    test_s7_persist_v3_must_match_v2();
    test_s7_slots_to_check_policy();
    test_s7_persist_image_lets_released_estop_reboot();
    test_image_without_s7_persist_still_refused();
    test_s7_reboot_and_rollback_need_estop_pressed();
    test_s7_only_update_reboot_keeps_latch();
    test_s7_latch_persists_across_deliberate_reboot();
    test_s9_evidence_gate();
    test_estop_update_gates();
    test_latched_trip_mask_gate();
    test_rollback_latched_trip_gate();
    test_neither_armed_nor_transfer_allows();
    test_armed_alone_refuses_with_armed_reason();
    test_transfer_alone_refuses_with_transfer_reason();
    test_both_true_prefers_armed();
    test_null_out_params_tolerated();
    test_a1_s9_latched_refuses_reboot();
    test_a1_rollback_gate();
}
