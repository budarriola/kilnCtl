// Expected blob length per stored zones_cfg version, for zones_config_json.c's
// split (ROADMAP.md M15) -- see zones_config_json_internal.h's own doc
// comment for the file map. Called only from zones_config_migrate.c.
#include "zones_config_json_internal.h"

size_t zones_cfg_expected_len_for_version(uint8_t version)
{
    switch (version) {
    case 22: return sizeof(zones_cfg_v22_t);
    case 23: return sizeof(zones_cfg_v23_t);
    case 24: return sizeof(zones_cfg_v24_t);
    case 25: return sizeof(zones_cfg_v25_t);
    case 26: return sizeof(zones_cfg_v26_t);
    case 27: return sizeof(zones_cfg_v27_t);
    case 28: return sizeof(zones_cfg_v28_t);
    case 29: return sizeof(zones_cfg_v29_t);
    case ZONES_CFG_VERSION: return sizeof(zones_cfg_t);
    default: return 0;
    }
}
