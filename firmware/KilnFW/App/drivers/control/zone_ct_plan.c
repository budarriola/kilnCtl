#include "zone_ct_plan.h"

#include <stdio.h>

bool zone_ct_plan(const zone_ct_plan_in_t *in, zone_ct_plan_out_t *out, char *note, size_t note_cap)
{
    if (!in || !out) {
        return false;
    }
    out->needed = false;
    bool needed = false;
    uint8_t zone_ch[ZONE_CT_PLAN_N];
    uint8_t zone_ch_count[ZONE_CT_PLAN_N] = {0u, 0u, 0u};
    for (uint8_t z = 0; z < ZONE_CT_PLAN_N; z++) {
        zone_ch[z] = z;
    }
    for (uint8_t c = 0; c < ZONE_CT_PLAN_N; c++) {
        if ((in->derived_mask & (1u << c)) == 0) {
            continue;
        }
        uint8_t z = in->zone_for_ch[c];
        if (z >= ZONE_CT_PLAN_N) {
            continue; /* beyond the three zones the Pico models */
        }
        if (in->relay_for_ch[c] != c || z != c) {
            needed = true;
        }
        if (zone_ch_count[z] == 0u) {
            zone_ch[z] = c;
        } else {
            snprintf(note, note_cap, "zone %u spans CT %u and %u; S14 covers only one -- map not changed",
                     (unsigned)z + 1u, (unsigned)zone_ch[z], (unsigned)c);
            return false;
        }
        zone_ch_count[z]++;
    }
    if (in->zone_multi_ch_mask != 0) {
        needed = true; /* M-B: a zone with several relays on one clamp is never the identity pairing */
    }
    if (in->always_write) {
        needed = true;
    }
    if (needed) {
        for (uint8_t z = 0; z < ZONE_CT_PLAN_N && z < in->thermo_count; z++) {
            if (zone_ch_count[z] == 0u) {
                snprintf(note, note_cap,
                         "zone %u has no CT channel in this map; a remapped map needs one per zone -- map not changed",
                         (unsigned)z + 1u);
                return false;
            }
        }
    }
    if (needed && in->always_write) {
        /* CT setup: an absent zone is parked on a channel that carries a CT (the lowest derived one), so a channel
         * without a CT ends with no member zone and the Pico leaves it unfitted. */
        uint8_t park = ZONE_CT_PLAN_N;
        for (uint8_t c = 0; c < ZONE_CT_PLAN_N && park == ZONE_CT_PLAN_N; c++) {
            if ((in->derived_mask & (1u << c)) != 0 && in->zone_for_ch[c] < ZONE_CT_PLAN_N) {
                park = c;
            }
        }
        if (park == ZONE_CT_PLAN_N) {
            snprintf(note, note_cap, "no CT channel was identified -- zone CT channels not changed");
            return false;
        }
        for (uint8_t z = 0; z < ZONE_CT_PLAN_N; z++) {
            if (zone_ch_count[z] == 0u) {
                zone_ch[z] = park;
            }
        }
    } else if (needed) {
        /* A zone that is not present (z >= thermo_count, or one that owns no channel) must not keep the default
         * zone_ch[z]=z, which can equal a present zone's channel and arm S15 with a phantom member. Give it a
         * channel no present zone uses. */
        uint8_t used = 0;
        for (uint8_t z = 0; z < ZONE_CT_PLAN_N; z++) {
            if (zone_ch_count[z] != 0u) {
                used |= (uint8_t)(1u << zone_ch[z]);
            }
        }
        for (uint8_t z = 0; z < ZONE_CT_PLAN_N; z++) {
            if (zone_ch_count[z] != 0u) {
                continue;
            }
            for (uint8_t c = 0; c < ZONE_CT_PLAN_N; c++) {
                if ((used & (1u << c)) == 0u) {
                    zone_ch[z] = c;
                    used |= (uint8_t)(1u << c);
                    break;
                }
            }
        }
    }
    for (uint8_t z = 0; z < ZONE_CT_PLAN_N; z++) {
        out->zone_ch[z] = zone_ch[z];
    }
    out->needed = needed;
    return true;
}
