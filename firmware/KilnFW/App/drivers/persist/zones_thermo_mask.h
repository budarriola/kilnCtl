// zones_thermo_mask.h -- the zone thermo_mask encoding rule (ZONE_SENSOR_RELAY_FLEX_PLAN A1; OT-01).
//
// Owner decision 2026-11-28: one zone, one thermocouple. Every ACTIVE zone's thermo_mask has exactly
// one bit set among bits 0..2 (ESP MAX31856 channels) or bit 3 (THERMO_MASK_SAFETY_TC, the RP2040's
// own J7 safety thermocouple). There is no averaging of several channels any more. At most ONE zone
// may use J7. Bit 3 does not widen thermo_count.
//
// zones_thermo_mask_valid() is the older, looser rule (mask 0 and channel combinations allowed): it
// is what LOAD tolerates so a saved config is never discarded. zones_thermo_mask_valid_single() is
// the rule every WRITE path enforces; a loaded legacy mask is refused at firing start/readiness.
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

/* Refusal text for a mask zones_thermo_mask_valid_single() rejected (the OT-01 write rule; also covers the
 * stray-bit/J7-mix cases zones_thermo_mask_valid() rejects): J7 mixed with any other bit, an unconfigured
 * channel, mask 0, and several channels each get their own message. */
static inline const char *zones_thermo_mask_refusal_text(uint8_t mask)
{
    if ((mask & (uint8_t)~0x0Fu) != 0) {
        return "zone thermo_mask references an unconfigured thermocouple channel";
    }
    if ((mask & (uint8_t)THERMO_MASK_SAFETY_TC) != 0 && !zones_thermo_mask_is_safety_tc(mask)) {
        return "the safety thermocouple (J7) cannot be combined with other thermocouples in one zone";
    }
    if (mask == 0) {
        return "each zone needs exactly one thermocouple";
    }
    if ((mask & (uint8_t)(mask - 1u)) != 0) {
        return "a zone uses exactly one thermocouple";
    }
    return "zone thermo_mask references an unconfigured thermocouple channel";
}

/* ON/OFF zones (docs/ON_OFF_ZONE.md) may have thermo_mask 0 = no thermocouple. Every runtime consumer that
 * would otherwise read, watch or guard a zone's temperature asks this first (never "mask == 0" inline). */
static inline bool zones_thermo_mask_zone_has_tc(uint8_t mask)
{
    return mask != 0;
}

/* OT-01: the write-path rule -- exactly one bit among bits 0..3 (legal values 1, 2, 4, 8). */
static inline bool zones_thermo_mask_valid_single(uint8_t mask)
{
    return mask != 0 && (mask & (uint8_t)~0x0Fu) == 0 && (mask & (uint8_t)(mask - 1u)) == 0;
}

/* Owner 2026-11-29: an on/off zone (spare relay for a vent/fan/light) needs NO thermocouple, so mask 0 is
 * legal for it; a heater zone keeps the exactly-one rule. A non-zero on/off mask must still be single. */
static inline bool zones_thermo_mask_valid_single_for_type(bool on_off_zone, uint8_t mask)
{
    return zones_thermo_mask_valid_single(mask) || (on_off_zone && mask == 0);
}

/* A6: no two zones may share a thermocouple channel (J7 counts as channel 3). Scans masks[0..n);
 * returns true and fills *channel / *zone_a / *zone_b for the first conflict. */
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
