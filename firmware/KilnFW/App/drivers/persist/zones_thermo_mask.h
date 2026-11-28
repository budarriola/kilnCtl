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

/* True when `mask` is a legal zone mask for a config with `thermo_count` ESP channels:
 * ESP channel bits only, within thermo_count, OR exactly the J7 bit. Mask 0 (no sensor) is
 * legal here; callers that need a sensor check it themselves. */
static inline bool zones_thermo_mask_valid(uint8_t mask, uint8_t thermo_count)
{
    if (zones_thermo_mask_is_safety_tc(mask)) {
        return true;
    }
    if ((mask & (uint8_t)THERMO_MASK_SAFETY_TC) != 0) {
        return false; /* J7 mixed with ESP channels, or a stray high bit set alongside */
    }
    uint8_t valid_bits = thermo_count >= 3 ? 0x07 : (uint8_t)((1u << thermo_count) - 1u);
    return (mask & (uint8_t)~valid_bits) == 0;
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
