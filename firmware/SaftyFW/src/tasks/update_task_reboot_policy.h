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
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UPDATE_TASK_TRIP_MASK_S6A       0x0020u // wire trip_mask bit for S6a MAIN_FAULT (1 << (6-1))
#define UPDATE_TASK_TRIP_MASK_S7_ESTOP  0x0080u // wire trip_mask bit for S7 ESTOP (1 << (8-1))

// Owner 2026-11-29: an update must never be BLOCKED by, and never erase, the S7 latch. BEGIN and the transfer
// ignore the E-stop level. The final REBOOT (and ROLLBACK) with S7 latched need EITHER the E-stop pressed OR the
// image booted next to carry SAFTYFW_IMAGE_CAP_S7_PERSIST in its identity record (v3, saftyfw_image_identity.h):
// an image that does not restore S7 would erase the latch from a released GPIO9 -- see the gates below.
// This predicate only classifies the mask. True iff S7
// is among the latched bits and every latched bit is within {S7, S6a}. The Pico only ever reports ONE trip reason
// (single-bit mask), so the S7|S6a combination is DEFENSIVE tolerance, not a reachable scenario. Any other bit
// is false (a reboot would erase a real trip).
bool update_task_estop_latch_updatable(uint16_t latched_trip_mask);

// UPDATE_BEGIN's trip precondition: no trip latched, or the S7 latch per the rule above.
bool update_task_begin_trip_gate_ok(uint16_t latched_trip_mask);

// True iff the flash image bytes img[0..len) carry an identity record (v3) with SAFTYFW_IMAGE_CAP_S7_PERSIST.
// NULL/short/v2-only/corrupt images answer false. Pure; update_task.c feeds it the XIP-mapped slot.
bool update_task_image_has_s7_persist(const uint8_t *img, size_t len);

// Which slot images' S7_PERSIST capability the S7 gate must see (review M1, 2026-12-19). A plain REBOOT boots the
// active slot; but while that slot is PENDING_VERIFY (an unconfirmed trial image) the bootloader falls back to the
// OTHER slot after its boot attempts run out, so a trial image that never confirms could be rebooted repeatedly with
// S7 latched and the E-stop released until an older image without the S7 restore boots. So both are checked then
// (when the other slot is bootable). A ROLLBACK boots only the other slot: check_other, never check_active.
// rollback_allowed is bootloader_decide_rollback()'s verdict (false => nothing may be trusted => refuse).
typedef struct {
    bool check_active;
    bool check_other;
} update_task_s7_slots_t;

update_task_s7_slots_t update_task_s7_slots_to_check(bool rollback, bool rollback_allowed, bool active_pending_verify,
                                                      bool other_bootable);

// True iff every slot named by `slots` carries the capability, and at least one slot was named.
bool update_task_s7_slots_all_persist(update_task_s7_slots_t slots, bool active_has_s7_persist,
                                       bool other_has_s7_persist);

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
//   estop_pressed -- live debounced E-stop level; with S7 latched the reboot is refused unless true ...
//   image_s7_persist -- ... or unless the image that boots next (the active slot in the bootloader metadata,
//                        i.e. the staged one after an update) carries SAFTYFW_IMAGE_CAP_S7_PERSIST.
bool update_task_reboot_policy_decide(bool relay_energized, bool transfer_active, bool trip_ineffective,
                                       uint16_t latched_trip_mask, bool estop_pressed, bool image_s7_persist,
                                       const char **out_reason, uint8_t *out_reason_code);

// The pure ARMED + S9 + latched-trip gate for SAFETY_CMD_ROLLBACK (same latched_trip_mask rule as
// the reboot gate: nonzero and != 0x0020 refuses with ROLLBACK REASON_UNKNOWN, checked after S9), run by
// update_task_request_rollback() before any metadata is read. Returns true when
// the rollback may proceed; on false fills out_reason/out_reason_code
// (KILNLINK_ROLLBACK_RESULT_REASON_ARMED or _TRIP_INEFFECTIVE). Either out
// pointer may be NULL; out_reason_code is left untouched when allowed.
// image_s7_persist is the rollback TARGET slot's S7_PERSIST capability (same rule as the reboot gate).
bool update_task_rollback_gate_decide(bool relay_energized, bool trip_ineffective,
                                       uint16_t latched_trip_mask, bool estop_pressed, bool image_s7_persist,
                                       const char **out_reason, uint8_t *out_reason_code);

#ifdef __cplusplus
}
#endif

#endif // SAFTYFW_TASKS_UPDATE_TASK_REBOOT_POLICY_H
