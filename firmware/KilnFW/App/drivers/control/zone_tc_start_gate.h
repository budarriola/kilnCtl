// zone_tc_start_gate.h -- decision 70 (owner 2026-12-16): a firing may not START with a faulted zone thermocouple; the user must
// disable the thermocouple or repair it first. Pure predicate over the ThermoChannelSnapshot validity (thermo_reading_ok(): no SPI
// failure, finite, no OPEN / OVUV / TCRANGE bit, not stale; the virtual channel 3 is the Pico J7 safety TC under
// thermo_j7_sample_ok()). Only the START is gated: nothing here aborts a RUNNING firing (a fault on one zone's TC keeps firing while
// another TC works, owner 2026-11-19); resume is a continuation of a start that already passed and does not pass through here.
#ifndef ZONE_TC_START_GATE_H
#define ZONE_TC_START_GATE_H

#include <stdbool.h>
#include <stdint.h>

#define ZONE_TC_START_ZONES 4u    /* MAX31856_CHANNEL_COUNT zones */
#define ZONE_TC_START_CHANNELS 5u /* THERMO_SNAPSHOT_CHANNELS: 4 MAX31856 + the virtual J7 channel */

/* Lowest zone in zone_mask that has a thermocouple (thermo_mask[zone] != 0, an on/off zone with none is skipped) any of whose
 * channels is not ok; -1 when every used thermocouple reads. */
static inline int zone_tc_start_first_bad_zone(uint8_t zone_mask, const uint8_t thermo_mask[ZONE_TC_START_ZONES],
                                               const bool ok[ZONE_TC_START_CHANNELS])
{
    for (unsigned zi = 0; zi < ZONE_TC_START_ZONES; zi++) {
        if (!(zone_mask & (1u << zi)) || thermo_mask[zi] == 0u) continue;
        for (unsigned ch = 0; ch < ZONE_TC_START_CHANNELS; ch++) {
            if ((thermo_mask[zi] & (1u << ch)) && !ok[ch]) return (int)zi;
        }
    }
    return -1;
}

#endif
