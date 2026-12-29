#ifndef ZONES_HEAT_ZONES_H
#define ZONES_HEAT_ZONES_H
/* AGEFW-3: which zones of a program really heat, and how hot the kiln may get in them. One rule for the two places that word the elements notice before a start:
 * GET /api/profile (the dashboard's notice) and the LCD's profile page. Display only.
 * A zone counts when it exists, is a heater (not an on/off device), has a relay, and is not switched off. *max_c = the highest stated maximum of those zones,
 * 0 when none of them states one. Header only, built on the ordinary getters, so no new symbol reaches the host tests' stand-ins. */
#include <stdint.h>

#include "MAX31856.h" /* MAX31856_CHANNEL_COUNT */
#include "zones_config_accessors.h"

static inline uint8_t zones_heat_zones(uint8_t zone_mask, float *max_c)
{
    uint8_t out = 0u;
    float top = 0.0f;
    for (uint8_t z = 0; z < MAX31856_CHANNEL_COUNT && z < 8u; z++) {
        zone_type_t type = ZONE_TYPE_HEATER;
        zone_control_mode_t mode = ZONE_CONTROL_MODE_OFF;
        uint8_t relays = 0u;
        if ((zone_mask & (1u << z)) == 0u) continue;
        if (!zones_config_get_zone_type(z, &type) || type != ZONE_TYPE_HEATER) continue;
        if (!zones_config_get_relay_mask(z, &relays) || relays == 0u) continue;
        if (!zones_config_get_control_mode(z, &mode) || mode == ZONE_CONTROL_MODE_OFF) continue;
        out |= (uint8_t)(1u << z);
        float hi = 0.0f, lo = 0.0f;
        if (zones_config_get_temp_limits(z, &hi, &lo) && hi > top) top = hi;
    }
    *max_c = top;
    return out;
}

#endif /* ZONES_HEAT_ZONES_H */
