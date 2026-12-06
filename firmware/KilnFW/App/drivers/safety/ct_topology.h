#pragma once
/* Derived CT topology. The Pico rewrites ct_topology (0x031F) from
 * zone_ct_channel (0x0320-0x0322): identity {0,1,2} reads back 0, ANY other
 * map reads back 1 -- so a permuted per-zone map looks "summed" in 0x031F.
 * "Summed" therefore means: all three zone_ct_channel entries are 2. Only
 * when the group is not fully SET on the Pico does 0x031F decide. Header
 * only (pure logic + a scan of the cached store) so every host test that
 * already fakes safety_cfg_store_* can use it. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "safety_cfg_store.h"

#define CT_TOPOLOGY_PARAM_ID 0x031Fu
#define CT_TOPOLOGY_ZONE_CH_BASE 0x0320u

/* Pure: map_set_mask bit z set when zone_ct_channel[z] is committed. */
static inline bool ct_topology_derive_summed(const uint8_t map[3], uint8_t map_set_mask, bool topo_set,
                                             uint8_t topo_value)
{
    if ((map_set_mask & 0x7u) == 0x7u) {
        return map[0] == 2u && map[1] == 2u && map[2] == 2u;
    }
    return topo_set && topo_value != 0u;
}

/* Scan the cached committed params. map_out (may be NULL) gets the committed
 * zone_ct_channel (identity for entries not set); *map_valid_out (may be
 * NULL) is true when all three are set. */
static inline bool ct_topology_committed_summed(uint8_t map_out[3], bool *map_valid_out)
{
    uint8_t map[3] = { 0u, 1u, 2u };
    uint8_t mask = 0u;
    bool topo_set = false;
    uint8_t topo_val = 0u;
    size_t count = safety_cfg_store_param_count();
    for (size_t i = 0; i < count; i++) {
        safety_cfg_param_t row;
        memset(&row, 0, sizeof(row));
        if (!safety_cfg_store_get_by_index(i, &row) || !row.set) {
            continue;
        }
        if (row.param_id == CT_TOPOLOGY_PARAM_ID) {
            topo_set = true;
            topo_val = row.value.u8_val;
        } else if (row.param_id >= CT_TOPOLOGY_ZONE_CH_BASE && row.param_id < CT_TOPOLOGY_ZONE_CH_BASE + 3u) {
            unsigned z = row.param_id - CT_TOPOLOGY_ZONE_CH_BASE;
            map[z] = row.value.u8_val;
            mask |= (uint8_t)(1u << z);
        }
    }
    if (map_out) {
        memcpy(map_out, map, 3);
    }
    if (map_valid_out) {
        *map_valid_out = (mask == 0x7u);
    }
    return ct_topology_derive_summed(map, mask, topo_set, topo_val);
}
