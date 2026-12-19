// boot_reason.c -- see boot_reason.h. Two watchdog scratch registers:
// scratch[0] = trip reason, scratch[1] = magic word. Validated before trusted
// (docs/ARCHITECTURE.md section 8: "the registers are uninitialised after a
// true power-on").
#include "boot_reason.h"

#include <stddef.h>

// HAL Phase 3 item 1: routed through hal_scratch.h instead of poking
// watchdog_hw->scratch[] directly -- see docs/HW_ABSTRACTION.md
// "hal_scratch -- pico watchdog-scratch registry". This module owns
// slots 0/1 (claimed in main.c alongside the other real owners).
#include "hal_scratch.h"

#define SAFTYFW_TRIP_REASON_SCRATCH   0
#define SAFTYFW_TRIP_MAGIC_SCRATCH    1
// Arbitrary, just needs to be astronomically unlikely to appear in
// power-on-uninitialised SRAM by chance.
#define SAFTYFW_TRIP_MAGIC_WORD       0x53414654u // 'SAFT'

// Written once, by boot_reason_read(), before the scheduler starts (main.c
// step 3) -- see boot_reason.h's doc comment on boot_reason_get_cached().
static saftyfw_boot_reason_t s_cached;

saftyfw_boot_reason_t boot_reason_read(bool wd_caused_reboot, bool wd_enable_caused_reboot)
{
    saftyfw_boot_reason_t out = {
        .watchdog_caused_reboot = wd_caused_reboot,
        .watchdog_enable_caused_reboot = wd_enable_caused_reboot,
        .trip_reason_valid = false,
        .trip_reason = 0,
    };

    uint32_t trip_reason_raw = 0u;
    bool magic_ok = false;
    (void)hal_scratch_read_u32(SAFTYFW_TRIP_REASON_SCRATCH, &trip_reason_raw,
                                SAFTYFW_TRIP_MAGIC_SCRATCH, SAFTYFW_TRIP_MAGIC_WORD,
                                &magic_ok);
    if (magic_ok) {
        out.trip_reason_valid = true;
        out.trip_reason = trip_reason_raw;
    }

    s_cached = out;
    return out;
}

saftyfw_boot_reason_t boot_reason_read_wd_reason(uint32_t wd_reason_reg,
                                                  bool sdk_enable_caused_reboot)
{
    bool timeout = (wd_reason_reg & SAFTYFW_WD_REASON_TIMER_BIT) != 0u;
    return boot_reason_read(timeout, timeout && sdk_enable_caused_reboot);
}

saftyfw_boot_reason_t boot_reason_get_cached(void)
{
    return s_cached;
}

// An S7 restore is pending (safety_core, set from main.c): scratch must keep holding flagged S7 whatever else
// latches first, is marked at a deliberate reboot, or is cleared, until S7 itself latches.
static volatile bool s_estop_hold;

void boot_reason_hold_estop(bool hold)
{
    s_estop_hold = hold;
}

void boot_reason_latch_trip(uint32_t trip_reason)
{
    if (s_estop_hold) {
        trip_reason = BOOT_REASON_TRIP_ESTOP_VALUE;
    }
    // Owner 2026-11-29: an S7 latch is ALWAYS written flagged, so any later reboot (deliberate, crash, watchdog
    // loop, failed-update rollback) restores it. Every operator trip clear wipes it (boot_reason_clear_trip).
    if (trip_reason == BOOT_REASON_TRIP_ESTOP_VALUE) {
        trip_reason |= BOOT_REASON_REBOOT_LATCHED_FLAG;
    }
    (void)hal_scratch_write_u32(SAFTYFW_TRIP_REASON_SCRATCH, trip_reason);
    (void)hal_scratch_write_u32(SAFTYFW_TRIP_MAGIC_SCRATCH, SAFTYFW_TRIP_MAGIC_WORD);
}

void boot_reason_clear_trip(void)
{
    if (s_estop_hold) {
        boot_reason_latch_trip(BOOT_REASON_TRIP_ESTOP_VALUE);
        return;
    }
    (void)hal_scratch_clear(SAFTYFW_TRIP_MAGIC_SCRATCH);
}

void boot_reason_mark_deliberate_reboot(uint32_t latched_reason)
{
    if (latched_reason != 0u) {
        // S7 is written flagged by latch_trip; any other latched reason is kept unflagged so the AT-15
        // own-TC ride-through classification (trip_reason_valid) still sees a non-benign boot.
        boot_reason_latch_trip(latched_reason);
    } else {
        boot_reason_clear_trip();
    }
}

bool boot_reason_estop_latched_at_reboot(const saftyfw_boot_reason_t *b)
{
    return b != NULL && b->trip_reason_valid &&
           b->trip_reason == (BOOT_REASON_TRIP_ESTOP_VALUE | BOOT_REASON_REBOOT_LATCHED_FLAG);
}

bool boot_reason_s9_latched_at_watchdog(const saftyfw_boot_reason_t *b)
{
    return b != NULL && b->watchdog_caused_reboot && b->trip_reason_valid &&
           (b->trip_reason & ~BOOT_REASON_REBOOT_LATCHED_FLAG) == BOOT_REASON_TRIP_S9_VALUE;
}
