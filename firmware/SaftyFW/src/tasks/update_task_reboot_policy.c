// update_task_reboot_policy.c -- see the header for why this pure decision
// lives in its own freestanding file, separate from update_task.c.
#include "update_task_reboot_policy.h"

#include "kilnlink/kilnlink_reboot_result.h"
#include "kilnlink/kilnlink_rollback_result.h"

bool update_task_estop_latch_updatable(uint16_t latched_trip_mask)
{
    return (latched_trip_mask & UPDATE_TASK_TRIP_MASK_S7_ESTOP) != 0u &&
           (latched_trip_mask & ~(uint32_t)(UPDATE_TASK_TRIP_MASK_S7_ESTOP | UPDATE_TASK_TRIP_MASK_S6A)) == 0u;
}

bool update_task_begin_trip_gate_ok(uint16_t latched_trip_mask)
{
    return latched_trip_mask == 0u || update_task_estop_latch_updatable(latched_trip_mask);
}

bool update_task_reboot_policy_decide(bool relay_energized, bool transfer_active, bool trip_ineffective,
                                       uint16_t latched_trip_mask,
                                       const char **out_reason, uint8_t *out_reason_code)
{
    if (relay_energized) {
        if (out_reason) {
            *out_reason = "refused: relay is ARMED, reboot is refused while ARMED "
                          "(same gate as config writes and rollback)";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_REBOOT_RESULT_REASON_ARMED;
        }
        return false;
    }

    /* Guard audit 2026-10-14 A1: a reboot clears every latch at boot, including S9
     * (K4 welded, unclearable by CLEAR_TRIP). Refuse while S9 is latched. Other trip
     * reasons are deliberately NOT refused (owner decision: a benign reboot resumes). */
    if (trip_ineffective) {
        if (out_reason) {
            *out_reason = "refused: S9 TRIP_INEFFECTIVE is latched (K4 may be welded), a reboot "
                          "would clear it; power must be removed at the breaker";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_REBOOT_RESULT_REASON_TRIP_INEFFECTIVE;
        }
        return false;
    }

    /* A reboot clears every trip latch; only S6a (0x0020) is clearable by the update path. S7 (E-stop) IS
     * persisted: update_task_mark_reboot_for_estop_latch() writes it flagged into the watchdog scratch before
     * the deliberate reboot and main.c restores it (boot_reason_estop_latched_at_reboot) regardless of the live
     * GPIO9 level, so the reboot does not erase it. S7-only (optionally plus S6a) is therefore allowed whatever
     * the E-stop level (owner 2026-11-29: the S7 latch never blocks an update and is never erased by it). */
    if (latched_trip_mask != 0u && latched_trip_mask != UPDATE_TASK_TRIP_MASK_S6A &&
        !update_task_estop_latch_updatable(latched_trip_mask)) {
        if (out_reason) {
            *out_reason = "refused: a safety trip is latched, a reboot would clear it; "
                          "clear the trip first";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_REBOOT_RESULT_REASON_UNKNOWN;
        }
        return false;
    }

    if (transfer_active) {
        if (out_reason) {
            *out_reason = "refused: a firmware transfer is in progress, reboot would leave a "
                          "partially written slot";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_REBOOT_RESULT_REASON_TRANSFER_ACTIVE;
        }
        return false;
    }

    if (out_reason) {
        *out_reason = "ok";
    }
    if (out_reason_code) {
        *out_reason_code = KILNLINK_REBOOT_RESULT_REASON_NONE;
    }
    return true;
}

bool update_task_rollback_gate_decide(bool relay_energized, bool trip_ineffective,
                                       uint16_t latched_trip_mask,
                                       const char **out_reason, uint8_t *out_reason_code)
{
    if (relay_energized) {
        if (out_reason) {
            *out_reason = "refused: relay is ARMED, rollback is refused while ARMED "
                          "(same gate as config writes)";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_ROLLBACK_RESULT_REASON_ARMED;
        }
        return false;
    }
    /* Guard audit 2026-10-14 A1: same reasoning as the reboot gate above. */
    if (trip_ineffective) {
        if (out_reason) {
            *out_reason = "refused: S9 TRIP_INEFFECTIVE is latched (K4 may be welded), a rollback "
                          "reboot would clear it";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_ROLLBACK_RESULT_REASON_TRIP_INEFFECTIVE;
        }
        return false;
    }
    /* A rollback reboot clears every trip latch; only S6a (0x0020) is clearable by the update path, and S7
     * only while the E-stop is still pressed (see the reboot gate above). */
    if (latched_trip_mask != 0u && latched_trip_mask != UPDATE_TASK_TRIP_MASK_S6A &&
        !update_task_estop_latch_updatable(latched_trip_mask)) {
        if (out_reason) {
            *out_reason = "refused: a safety trip is latched, a rollback reboot would clear it; "
                          "clear the trip first";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_ROLLBACK_RESULT_REASON_UNKNOWN;
        }
        return false;
    }
    if (out_reason) {
        *out_reason = "ok";
    }
    return true;
}
