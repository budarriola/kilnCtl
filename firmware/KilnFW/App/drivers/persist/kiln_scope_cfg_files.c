// See kiln_scope_cfg_files.h for the rationale.
#include "kiln_scope_cfg_files.h"

#include <string.h>

#include "esp_log.h"

#include "adaptive_tune.h"
#include "aux_outputs_cfg.h"
#include "autotune_az_persist.h"
#include "cfg_fs.h"
#include "ct_verify_store.h"
#include "element_watch_store.h"
#include "display_power_cfg.h"
#include "cooling_cfg.h"
#include "energy_rates_cfg.h"
#include "retired_tuner_stores.h"
#include "kiln_cfg_store_cfg_fs.h"
#include "ramp_assist_cfg.h"
#include "relay_cycles.h"
#include "setup_wizard_progress.h"
#include "time_sync.h"
#include "unit_pref.h"
#include "tc_suspect_store.h"
#include "witness_offsets_store.h"
#include "update_settings.h"
#include "zones_config_cfg_fs.h"
#include "zones_http_internal.h"

static const char *KSCF_TAG = "kiln_scope_cfg";

static const char *const kKilnScopeFiles[] = {
    ZONES_CFG_FILE_PATH,             /* zones_cfg blob (zones_config_cfg_fs) */
    ZONES_CFG_BAD_FILE_PATH,         /* preserved rejected zones.json */
    KILN_CFG_STORE_FILE_PATH,        /* kiln config slots */
    RELAY_NAMES_FILE_PATH,           /* relay names */
    ZONE_NORMALS_FILE_PATH,          /* zone normals */
    RELAY_CYCLES_FILE_PATH,          /* relay cycle counters */
    RAMP_ASSIST_FILE_PATH,           /* ramp assist preference */
    UNIT_PREF_FILE_PATH,             /* temperature unit preference */
    DISPLAY_POWER_FILE_PATH,         /* display power policy */
    TIME_SYNC_TZ_FILE_PATH,          /* timezone */
    ENERGY_RATES_FILE_PATH,          /* electricity rate schedule (COST r1) */
    COOLING_CFG_FILE_PATH,           /* safe opening temperature and the kiln's measured cooling (COOLING) */
    ADAPTIVE_TUNE_KIBASE_FILE_PATH,  /* adaptive-tune Ki baseline (ADAPTIVE_TUNE_NVS_PARTITION == kiln_nvs) */
    AUX_OUTPUTS_FILE_PATH,           /* spare-relay aux outputs */
    UPDATE_SETTINGS_FILE_PATH,       /* update repo preference */
    CT_VERIFY_CFG_FILE_PATH,         /* CT verify store (cfg only since 2026-10-07) */
    SETUP_WIZARD_PROGRESS_FILE_PATH, /* setup wizard progress (cfg only since 2026-10-07) */
    WITNESS_OFFSETS_FILE_PATH,       /* witness-cone learned offsets (cfg only, WITNESS_CONE WP8) */
    TC_SUSPECT_FILE_PATH,            /* suspect-thermocouple latch (cfg only, WITNESS_CONE decision 70) */
    AZ_PERSIST_FILE_PATH,            /* persisted DONE result of an all-zones autotune (runtime state, never exported by backup) */
    ELEMENT_WATCH_FILE_PATH,         /* element ageing measurement (AGEWATCH, cfg only, runtime state, never exported by backup) */
    WITNESS_OFFSETS_BAD_FILE_PATH,   /* kept copy of an unusable witness_off.bin (WP8b); never exported by backup */
    TC_SUSPECT_BAD_FILE_PATH,        /* kept copy of an unusable tc_suspect.bin (WP8b); never exported by backup */
};

/* Files of the removed trial-and-error tuner (2026-12-28). Normally gone after the first boot (retired_tuner_stores_erase());
 * deleted here too so a factory reset is complete even when that removal never ran. Not part of the list above: no store
 * owns them any more, so the mirror check has nothing to attribute them to. */
static const char *const s_retired_tuner_files[] = {RETIRED_ITER_TUNE_CFG_FILE, RETIRED_ITER_TUNE_CFG_BAD_FILE};

const char *const *kiln_scope_cfg_files_list(size_t *out_count)
{
    if (out_count) {
        *out_count = sizeof(kKilnScopeFiles) / sizeof(kKilnScopeFiles[0]);
    }
    return kKilnScopeFiles;
}

esp_err_t kiln_scope_cfg_files_delete(int *out_deleted)
{
    esp_err_t first_err = ESP_OK;
    int deleted = 0;
    size_t n = 0;
    const char *const *paths = kiln_scope_cfg_files_list(&n);
    for (size_t i = 0; i < n; i++) {
        /* The witness file goes under its own save lock so a flush in progress cannot recreate it after the erase. */
        esp_err_t err = strcmp(paths[i], WITNESS_OFFSETS_FILE_PATH) == 0 ? witness_offsets_erase_for_reset()
                        : strcmp(paths[i], TC_SUSPECT_FILE_PATH) == 0    ? tc_suspect_erase_for_reset()
                        /* the all-zones result goes under its generation bump: a save queued before the reset cannot recreate it */
                        /* the element measurement likewise: a generation bump and a clear request, so a write built before the reset cannot recreate it */
                        : strcmp(paths[i], ELEMENT_WATCH_FILE_PATH) == 0 ? element_watch_store_erase_for_reset()
                        : strcmp(paths[i], AZ_PERSIST_FILE_PATH) == 0 ? autotune_az_persist_erase_for_reset()
                                                                         : cfg_fs_delete(paths[i]);
        if (err == ESP_OK) {
            deleted++;
        } else if (err != ESP_ERR_NOT_FOUND && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(KSCF_TAG, "kiln reset: could not delete cfg file %s: %s", paths[i], esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    for (size_t i = 0; i < sizeof(s_retired_tuner_files) / sizeof(s_retired_tuner_files[0]); i++) {
        esp_err_t err = cfg_fs_delete(s_retired_tuner_files[i]);
        if (err == ESP_OK) {
            deleted++;
        } else if (err != ESP_ERR_NOT_FOUND && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(KSCF_TAG, "kiln reset: could not delete retired cfg file %s: %s", s_retired_tuner_files[i],
                     esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    if (out_deleted) {
        *out_deleted = deleted;
    }
    return first_err;
}
