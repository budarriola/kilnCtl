// zone_tc_start_gate.h -- decision 70 (owner 2026-12-16): a firing may not START with a faulted zone thermocouple; the user must
// disable the thermocouple or repair it first. Pure predicate over the ThermoChannelSnapshot validity (thermo_reading_ok(): no SPI
// failure, finite, no OPEN / OVUV / TCRANGE bit, not stale; the virtual channel 3 is the Pico J7 safety TC under
// thermo_j7_sample_ok()). Only the START is gated: nothing here aborts a RUNNING firing (a fault on one zone's TC keeps firing while
// another TC works, owner 2026-11-19); resume is a continuation of a start that already passed and does not pass through here.
#ifndef ZONE_TC_START_GATE_H
#define ZONE_TC_START_GATE_H

#include <stdbool.h>
#include <stdint.h>

/* Lowest zone in zone_mask that has a thermocouple (thermo_mask[zone] != 0, an on/off zone with none is skipped) any of whose
 * channels is not ok; -1 when every used thermocouple reads. */
static inline int zone_tc_start_first_bad_zone(uint8_t zone_mask, const uint8_t *thermo_mask, unsigned n_zones, const bool *ok,
                                               unsigned n_channels)
{
    for (unsigned zi = 0; zi < n_zones && zi < 8u; zi++) {
        if (!(zone_mask & (1u << zi)) || thermo_mask[zi] == 0u) continue;
        for (unsigned ch = 0; ch < n_channels && ch < 8u; ch++) {
            if ((thermo_mask[zi] & (1u << ch)) && !ok[ch]) return (int)zi;
        }
    }
    return -1;
}

/* Fail-closed twin for a thermo bus that is not initialized (no reading exists at all): the lowest zone in zone_mask whose thermo_mask
 * names a MAX31856 channel (bit < n_max_channels; the Pico J7 virtual channel is not on the bus); -1 when no such zone. */
static inline int zone_tc_start_first_unreadable_zone(uint8_t zone_mask, const uint8_t *thermo_mask, unsigned n_zones, unsigned n_max_channels)
{
    const unsigned chmask = (n_max_channels >= 8u) ? 0xFFu : ((1u << n_max_channels) - 1u);
    for (unsigned zi = 0; zi < n_zones && zi < 8u; zi++)
        if ((zone_mask & (1u << zi)) && (thermo_mask[zi] & chmask) != 0u) return (int)zi;
    return -1;
}

#endif
