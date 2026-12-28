// uart_bridge_safety_writer.h -- the PC-link SAFETY writers that change the Pico's settings (SET_CONFIG: thermocouple
// type, SET_CT_CAL: CT calibration) take the same single-flight settings-writer claim every other writer takes (async
// job, sweep, swap, reconcile, HTTP sync, guided CT cal), so they cannot land in the middle of a restore, a kiln swap
// or a sweep's own writes (single-owner review 2026-12-28, item L). Header-only so a host test reaches it.
#ifndef UART_BRIDGE_SAFETY_WRITER_H
#define UART_BRIDGE_SAFETY_WRITER_H

#include <stdbool.h>

#include "safety_cfg_writer_guard.h"

/* true (refused) when another settings writer holds the claim; false means this write holds it and MUST call
 * bridge_safety_write_end() when its send is done. */
static inline bool bridge_safety_write_refused(void)
{
    return !safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_HTTP_SYNC);
}

static inline void bridge_safety_write_end(void)
{
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_HTTP_SYNC);
}

#endif
