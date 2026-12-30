// gpio_probe_gate.h -- the raw GPIO probe's "may anything heat right now?" refusal, taken from the one system
// mode gate (system_mode_gate.c, SYS_ACTION_GPIO_PROBE) so it answers exactly like every other command class.
// Refused while a firing or autotune holds the heat claim, while the zone current sweep or guided CT calibration
// holds its claim (relay_authority_heat_run_active_manual() folds them in), and while any relay is on or its state
// cannot be read. Header-only so a host test reaches it without the probe task.
#ifndef GPIO_PROBE_GATE_H
#define GPIO_PROBE_GATE_H

#include <stdbool.h>
#include <stddef.h>

#include "relay_authority.h"
#include "system_mode_gate.h"

/* true (refused) with `reason` filled. `relays_energized`: any relay shadow bit set, or the relay state unreadable. */
static inline bool gpio_probe_refused(bool relays_energized, char *reason, size_t reason_cap)
{
    sys_mode_snapshot_t snap = { 0 };
    relay_authority_heat_run_active_manual(&snap.profile_running, &snap.autotune_running);
    snap.relays_energized = relays_energized;
    return system_mode_gate_check(SYS_ACTION_GPIO_PROBE, &snap, reason, reason_cap);
}

#endif
