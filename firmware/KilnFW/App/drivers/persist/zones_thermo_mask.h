// zones_thermo_mask.h -- the zone thermo_mask encoding rule (ZONE_SENSOR_RELAY_FLEX_PLAN A1).
//
// A zone's thermo_mask is either ESP MAX31856 channels only (bits 0..thermo_count-1, any
// combination) or exactly THERMO_MASK_SAFETY_TC (bit 3: the RP2040's own J7 safety
// thermocouple as the zone's measured temperature). J7 is never averaged with ESP channels
// (it would hide J7 inside the mean and weaken the Pico's S10 check), and at most ONE zone
// may use it. Bit 3 is an explicit allowance: it does not widen thermo_count.
//
// One rule shared by every validator/converter (POST, import blob, accessor setters, kiln_cfg
// live check, backup import) so they cannot drift.
#ifndef ZONES_THERMO_MASK_H
#define ZONES_THERMO_MASK_H

#include <stdbool.h>
#include <stdint.h>

#ifndef THERMO_MASK_SAFETY_TC
#define THERMO_MASK_SAFETY_TC (1u << 3)
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline bool zones_thermo_mask_is_safety_tc(uint8_t mask)
{
    return mask == (uint8_t)THERMO_MASK_SAFETY_TC;
}

/* True when `mask` is a legal zone mask: ESP channel bits 0..MAX31856_CHANNEL_COUNT-1 only
 * (ANY channel, out of order, independent of `thermo_count`, which is the ZONE count -- A6),
 * OR exactly the J7 bit. Mask 0 (no sensor) is legal here. `thermo_count` is kept in the
 * signature for call-site stability and is deliberately unused. */
static inline bool zones_thermo_mask_valid(uint8_t mask, uint8_t thermo_count)
{
    (void)thermo_count;
    if (zones_thermo_mask_is_safety_tc(mask)) {
        return true;
    }
    return (mask & (uint8_t)~0x07u) == 0; /* bit 3 mixed with channels, or any stray high bit */
}

/* A6: no two zones may share a thermocouple channel (J7 counts as channel 3). Scans masks[0..n);
 * returns true and fills *channel / *zone_a / *zone_b for the first conflict. */
/* Refusal text for a mask zones_thermo_mask_valid() rejected (ZR-41): J7 bit mixed with any
 * other bit gets its own message, everything else is an unconfigured channel. */
static inline const char *zones_thermo_mask_refusal_text(uint8_t mask)
{
    if ((mask & (uint8_t)THERMO_MASK_SAFETY_TC) != 0 && !zones_thermo_mask_is_safety_tc(mask)) {
        return "the safety thermocouple (J7) cannot be combined with other thermocouples in one zone";
    }
    return "zone thermo_mask references an unconfigured thermocouple channel";
}

static inline bool zones_thermo_mask_find_shared(const uint8_t *masks, uint8_t n, uint8_t *channel,
                                                 uint8_t *zone_a, uint8_t *zone_b)
{
    for (uint8_t i = 0; i < n; i++) {
        for (uint8_t j = (uint8_t)(i + 1u); j < n; j++) {
            uint8_t both = (uint8_t)(masks[i] & masks[j] & 0x0Fu);
            if (both) {
                uint8_t ch = 0;
                while (!((both >> ch) & 1u)) {
                    ch++;
                }
                *channel = ch;
                *zone_a = i;
                *zone_b = j;
                return true;
            }
        }
    }
    return false;
}

/* Number of masks in masks[0..n) that are the J7 mask. A config is legal only when <= 1. */
static inline uint8_t zones_thermo_mask_safety_tc_count(const uint8_t *masks, uint8_t n)
{
    uint8_t c = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (zones_thermo_mask_is_safety_tc(masks[i])) {
            c++;
        }
    }
    return c;
}

#ifdef __cplusplus
}
#endif

#endif // ZONES_THERMO_MASK_H
