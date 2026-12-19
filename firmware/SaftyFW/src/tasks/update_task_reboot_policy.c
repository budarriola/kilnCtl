// update_task_reboot_policy.c -- see the header for why this pure decision
// lives in its own freestanding file, separate from update_task.c.
#include "update_task_reboot_policy.h"

#include "kilnlink/kilnlink_reboot_result.h"
#include "kilnlink/kilnlink_rollback_result.h"
#include "kilnlink/saftyfw_image_identity.h"

bool update_task_estop_latch_updatable(uint16_t latched_trip_mask)
{
    return (latched_trip_mask & UPDATE_TASK_TRIP_MASK_S7_ESTOP) != 0u &&
           (latched_trip_mask & ~(uint32_t)(UPDATE_TASK_TRIP_MASK_S7_ESTOP | UPDATE_TASK_TRIP_MASK_S6A)) == 0u;
}

bool update_task_begin_trip_gate_ok(uint16_t latched_trip_mask)
{
    return latched_trip_mask == 0u || update_task_estop_latch_updatable(latched_trip_mask);
}

bool update_task_image_has_s7_persist(const uint8_t *img, size_t len)
{
    return (saftyfw_image_identity_find_caps(img, len) & SAFTYFW_IMAGE_CAP_S7_PERSIST) != 0u;
}

update_task_s7_slots_t update_task_s7_slots_to_check(bool rollback, bool rollback_allowed, bool active_pending_verify,
                                                      bool other_bootable)
{
    update_task_s7_slots_t s = { false, false };
    if (rollback) {
        s.check_other = rollback_allowed;
        return s;
    }
    s.check_active = true;
    s.check_other = active_pending_verify && other_bootable;
    return s;
}

bool update_task_s7_slots_all_persist(update_task_s7_slots_t slots, bool active_has_s7_persist,
                                       bool other_has_s7_persist)
{
    if (!slots.check_active && !slots.check_other) {
        return false;
    }
    return (!slots.check_active || active_has_s7_persist) && (!slots.check_other || other_has_s7_persist);
}

bool update_task_reboot_policy_decide(bool relay_energized, bool transfer_active, bool trip_ineffective,
                                       uint16_t latched_trip_mask, bool estop_pressed, bool image_s7_persist,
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
     * persisted by THIS image across the reboot (update_task_mark_reboot_for_estop_latch() +
     * boot_reason_estop_latched_at_reboot()), but the image booted NEXT is the one just received. Whether it
     * restores S7 from scratch is declared by the identity record's capability flags (record_version 3,
     * SAFTYFW_IMAGE_CAP_S7_PERSIST). An image without the flag (older build) would boot, see GPIO9 released, and
     * silently erase the latch. So with the E-stop released, S7 is rebooted past only when the next image
     * carries the flag (owner 2026-11-29: an update must end ready to use and never erase S7); with the E-stop
     * pressed any image re-latches it from the live level. BEGIN and the transfer do not need this. */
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

    if ((latched_trip_mask & UPDATE_TASK_TRIP_MASK_S7_ESTOP) != 0u && !estop_pressed && !image_s7_persist) {
        if (out_reason) {
            *out_reason = "refused: S7 E-stop is latched and released; the new image may not restore the latch, "
                          "press the E-stop to reboot";
        }
        if (out_reason_code) {
            *out_reason_code = KILNLINK_REBOOT_RESULT_REASON_ESTOP_RELEASED;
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
                                       uint16_t latched_trip_mask, bool estop_pressed, bool image_s7_persist,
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
    /* A rollback reboot clears every trip latch; only S6a (0x0020) is clearable by the update path. S7 is
     * rebooted past only while the E-stop is still pressed: the rollback target is an OLDER image that may
     * predate S7 persistence (2026-11-29) and would erase the latch from a released GPIO9 (see the reboot gate). */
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
    if ((latched_trip_mask & UPDATE_TASK_TRIP_MASK_S7_ESTOP) != 0u && !estop_pressed && !image_s7_persist) {
        if (out_reason) {
            *out_reason = "refused: S7 E-stop is latched and released; the older image may not restore the "
                          "latch, press the E-stop to roll back";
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
