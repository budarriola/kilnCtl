// witness_offsets_store -- persisted per-zone learned cone offset L_z and its count n_z
// (docs/WITNESS_CONE_PLAN.md sec 7.1 "Store", 9.5).
//
// One small versioned cfg-LittleFS file (WITNESS_OFFSETS_FILE_PATH, pref_cfg_fs rev-prefixed record,
// cfg only, no NVS twin: the feature is new). Same shape as ct_verify_store.c: pure validator, RAM truth,
// pref_cfg_fs_commit(), a bad file reads as "no offsets" and is logged.
//
// MEANING STAMP. Each zone's entry carries a hash of what the offset is a statement ABOUT: the zone's
// thermocouple assignment (thermo_mask), TC type, calibration offset and sheath lag tau
// (witness_offsets_meaning_hash()). zones_config_store.c reports the live stamps through
// witness_offsets_zones_changed() after every zones save and at load; a zone whose stamp differs has its
// learned offset cleared and persisted (logs "zX cal"). Zone writes are refused while running, so this
// happens between firings. witness_offsets_get() additionally refuses an entry whose stamp is not the
// current one (fail safe if a clear could not be written).
//
// n_z > 0 means "learned" (has_learned in the solve input, including L_z = 0). n_z == 0 means none.
//
// WRITES: from the httpd handler / flash worker, NEVER under s_exec.lock; a failed write keeps the RAM
// value for this firing and returns the error (WP9 answers saved:false, "Learned offset not saved").
// One write per change: setting an identical value writes nothing. Reads are lock-free of the save lock
// and safe from the executor.
//
// WIRING LEFT FOR WP9/WP7 (not in this store): the HTTP route, learn_undo/reset_learned (call
// witness_offsets_set()), the executor's run-start read of L_z0 (witness_offsets_get()), and resetting the
// run record's L_z0 on undo/reset/invalidation mid-firing.
#ifndef WITNESS_OFFSETS_STORE_H
#define WITNESS_OFFSETS_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* cfg_fs relative path (kiln-scope reset names it). */
#define WITNESS_OFFSETS_FILE_PATH "witness_off.bin"

#define WITNESS_OFFSETS_MAX_ZONES  3u
#define WITNESS_OFFSETS_VERSION    1u
/* Hard limit on |L_z| (sec 7.1; equals WITNESS_DT_HARD_C, asserted in the .c). */
#define WITNESS_OFFSETS_HARD_C     50.0f
/* Largest stored n_z (a count of firings that learned; import refuses more). */
#define WITNESS_OFFSETS_MAX_N      10000

typedef struct {
    float    l;        /* L_z, degC delta */
    uint32_t meaning;  /* witness_offsets_meaning_hash() when it was learned */
    uint16_t n;        /* n_z; 0 = nothing learned */
    uint16_t reserved; /* always 0 */
} witness_offsets_zone_t;

typedef struct {
    uint8_t  version;    /* WITNESS_OFFSETS_VERSION */
    uint8_t  zone_count; /* WITNESS_OFFSETS_MAX_ZONES */
    uint8_t  reserved[2];
    witness_offsets_zone_t zone[WITNESS_OFFSETS_MAX_ZONES];
} witness_offsets_blob_t;

/* PURE. Exact size, version, zone_count, reserved bytes zero, every l finite and within +-HARD_C, n within
 * 0..MAX_N, n == 0 only with l == 0. Anything else -> false (treated as no file). */
bool witness_offsets_blob_validate(const void *bytes, size_t len);

/* PURE. True when (l, n) may be stored or imported. */
bool witness_offsets_values_ok(float l, int n);

/* PURE. FNV-1a over thermo_mask, tc_type, cal_offset_c (-0.0 == +0.0, NaN canonical) and tau_s. Never 0. */
uint32_t witness_offsets_meaning_hash(uint8_t thermo_mask, uint8_t tc_type, float cal_offset_c, uint16_t tau_s);

/* Loads the file into RAM (the ONLY file read), then reconciles any stamps reported earlier. Call once at boot
 * from the init task, before the zones load hook (zones_config_store.c nvs_load does). Idempotent. A missing or
 * bad file leaves "no offsets" (a bad one is logged and left on flash untouched). Returns an error only for an
 * unusable existing file. witness_offsets_get/snapshot never load: before start they report nothing. */
esp_err_t witness_offsets_store_start(void);

/* True and fills the l and n outputs when zone has a learned offset (n > 0) whose meaning stamp is the current one.
 * RAM only; safe from the executor. */
bool witness_offsets_get(uint8_t zone, float *l, int *n);

/* Sets one zone (n == 0 clears it: l must then be 0). Stamps the zone's current meaning. RAM first, then one
 * write (httpd handler; loads the file first if start was never called); no write when nothing changed. Returns ESP_ERR_INVALID_ARG for out-of-range input, or the write
 * error (RAM keeps the new value). Do not call under s_exec.lock. */
esp_err_t witness_offsets_set(uint8_t zone, float l, int n);

/* Zones-config hook (zones_config_store.c nvs_save/nvs_load): `meaning[i]` is the live
 * witness_offsets_meaning_hash() of zone i. RAM ONLY: records the stamps, clears every learned zone whose stamp
 * differs and marks the table dirty. NEVER reads or writes a file and takes no save lock, so any task (executor,
 * autotune, httpd) may call it directly. The persist is witness_offsets_flush(). */
esp_err_t witness_offsets_zones_changed(const uint32_t *meaning, size_t count);

/* Persists a dirty table (one write). zones_config_store.c calls it from zones_autosave_job(), which nvs_save()
 * dispatches onto the flash worker (inline when already on it), and once at boot after the load hook. No-op when
 * not dirty. A failed write leaves it dirty for the next flush. */
esp_err_t witness_offsets_flush(void);

/* True while a clear/adoption/set is not yet persisted. */
bool witness_offsets_dirty(void);

/* Backup export: copies the raw RAM table (zones with n == 0 report l = 0). Returns the zone count. */
size_t witness_offsets_snapshot(float l_out[WITNESS_OFFSETS_MAX_ZONES], int n_out[WITNESS_OFFSETS_MAX_ZONES]);

/* Backup import: replaces every zone in one write (n == 0 clears). All values must pass
 * witness_offsets_values_ok() or nothing changes (ESP_ERR_INVALID_ARG). */
esp_err_t witness_offsets_import(const float l[WITNESS_OFFSETS_MAX_ZONES], const int n[WITNESS_OFFSETS_MAX_ZONES]);

/* Host tests only: forget RAM state so the next call reloads the file. */
void witness_offsets_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif /* WITNESS_OFFSETS_STORE_H */
