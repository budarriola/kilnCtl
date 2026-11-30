// update_task_reboot_policy.h -- the PURE decision half of
// update_task_reboot_allowed() (SAFETY_CMD_REBOOT, 0x29), pulled out of
// update_task.c 2026-09-09 so it can be host-compiled and driven directly.
//
// WHY THIS FILE EXISTS: update_task.c pulls in FreeRTOS.h/pico/flash.h/
// hardware/flash.h/hardware/watchdog.h, none of which exist off real
// hardware (see that file's own header comment), so nothing in it can be
// host-compiled -- test_reboot_in_place_wiring.c's own comment says so, and
// its test of the ARMED/TRANSFER_ACTIVE gate was consequently a SOURCE-TEXT
// SCAN (grepping the compiled .c file for the right identifiers), not a
// behavioural test. A textual scan is satisfied by the identifiers merely
// being PRESENT; it proves nothing about what the function actually
// RETURNS for a given input, and is vacuous against exactly the class of
// bug a real behavioural test would catch (e.g. the two conditions
// swapped, or the wrong reason code attached to the wrong condition).
//
// This header/source pair holds ONLY the two-input decision table --
// no FreeRTOS, no hardware/*.h, no I/O, freestanding C11 (CommonFW/
// README.md rules 1-6 apply here too even though this lives in SaftyFW,
// not CommonFW) -- so it compiles and links on the host exactly as written
// for the RP2040 build. update_task.c's own update_task_reboot_allowed()
// is now a thin wrapper: it gathers the two live inputs
// (safety_core_get_output_status(), update_task_transfer_active()) and
// hands them to update_task_reboot_policy_decide() below, unchanged. See
// update_task.c for that wrapper and update_task.h's own doc comment on
// update_task_reboot_allowed() for the policy's role in the wire protocol.
#ifndef SAFTYFW_TASKS_UPDATE_TASK_REBOOT_POLICY_H
#define SAFTYFW_TASKS_UPDATE_TASK_REBOOT_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UPDATE_TASK_TRIP_MASK_S6A       0x0020u // wire trip_mask bit for S6a MAIN_FAULT (1 << (6-1))
#define UPDATE_TASK_TRIP_MASK_S7_ESTOP  0x0080u // wire trip_mask bit for S7 ESTOP (1 << (8-1))

// Owner 2026-11-29: an update must complete with the E-stop pressed. A deliberate reboot now also persists an
// S7 latch across itself (boot_reason_mark_deliberate_reboot), but these gates still require the E-stop to be
// pressed (conservative). True iff S7 is among the latched bits, every latched bit is within {S7, S6a}, and the
// E-stop is still pressed. The Pico only ever reports ONE trip reason (single-bit mask), so the S7|S6a
// combination is DEFENSIVE tolerance, not a reachable scenario. Any other bit, or a released E-stop, is false.
bool update_task_estop_latch_updatable(uint16_t latched_trip_mask, bool estop_pressed);

// UPDATE_BEGIN's trip precondition: no trip latched, or the E-stop latch per the rule above.
bool update_task_begin_trip_gate_ok(uint16_t latched_trip_mask, bool estop_pressed);

// Same as update_task_reboot_policy_decide()/update_task_rollback_gate_decide() below (which pass
// estop_pressed=false), plus the live E-stop level. update_task.c uses these.
bool update_task_reboot_policy_decide_estop(bool relay_energized, bool transfer_active, bool trip_ineffective,
                                             uint16_t latched_trip_mask, bool estop_pressed,
                                             const char **out_reason, uint8_t *out_reason_code);
bool update_task_rollback_gate_decide_estop(bool relay_energized, bool trip_ineffective,
                                             uint16_t latched_trip_mask, bool estop_pressed,
                                             const char **out_reason, uint8_t *out_reason_code);

// The whole of update_task_reboot_allowed()'s decision, as a pure function
// of its two live inputs:
//
//   relay_energized  -- safety_core_get_output_status()'s first out-param.
//                        Refuses (KILNLINK_REBOOT_RESULT_REASON_ARMED) if
//                        true: rebooting while holding heating permission
//                        drops supervision mid-firing.
//   transfer_active  -- update_task_transfer_active(). Refuses
//                        (KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE) if
//                        true: a reset mid-transfer leaves a partially
//                        written slot with no record that it is partial.
//
// relay_energized is checked FIRST -- both this ordering and the two
// reasons themselves are pinned by test_update_task_reboot_policy.c's own
// "both true" case, which must report ARMED, never TRANSFER_ACTIVE:
// heating permission is the more urgent fact when both are true at once.
//
// out_reason/out_reason_code follow update_task_reboot_allowed()'s own
// contract (update_task.h): either may be NULL, and out_reason_code is
// KILNLINK_REBOOT_RESULT_REASON_NONE on an allowed decision.
//   trip_ineffective -- S9 TRIP_INEFFECTIVE is latched (guard audit 2026-10-14 A1).
//                        Refuses (KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE): a
//                        reboot clears every latch at boot, so it must not be a way
//                        around S9's CLEAR_TRIP refusal. Checked after ARMED, before
//                        TRANSFER_ACTIVE.
//   latched_trip_mask -- wire trip_mask (1 << (reason-1)) of the currently latched trip, 0 if none.
//                        Any nonzero mask other than exactly 0x0020 (S6a MAIN_FAULT, which the ESP
//                        update path may clear) refuses with REASON_UNKNOWN on the wire (no new enum,
//                        an ESP reports it as the generic OTHER refusal): a reboot clears every latch
//                        at boot, so it must not launder a real trip. NOTE this REBOOT command is
//                        shared with POST /api/sw_reset, so that path is refused too while such a trip
//                        is latched (clear it with CLEAR_TRIP first). Checked after S9.
bool update_task_reboot_policy_decide(bool relay_energized, bool transfer_active, bool trip_ineffective,
                                       uint16_t latched_trip_mask,
                                       const char **out_reason, uint8_t *out_reason_code);

// The pure ARMED + S9 + latched-trip gate for SAFETY_CMD_ROLLBACK (same latched_trip_mask rule as
// the reboot gate: nonzero and != 0x0020 refuses with ROLLBACK REASON_UNKNOWN, checked after S9), run by
// update_task_request_rollback() before any metadata is read. Returns true when
// the rollback may proceed; on false fills out_reason/out_reason_code
// (KILNLINK_ROLLBACK_RESULT_REASON_ARMED or _TRIP_INEFFECTIVE). Either out
// pointer may be NULL; out_reason_code is left untouched when allowed.
bool update_task_rollback_gate_decide(bool relay_energized, bool trip_ineffective,
                                       uint16_t latched_trip_mask,
                                       const char **out_reason, uint8_t *out_reason_code);

#ifdef __cplusplus
}
#endif

#endif // SAFTYFW_TASKS_UPDATE_TASK_REBOOT_POLICY_H
