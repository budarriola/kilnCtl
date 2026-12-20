// witness_offsets_store -- persisted per-zone learned cone offset L_z and its count n_z
// (docs/WITNESS_CONE.md sec 7.1 "Store", 9.5).
//
// One small versioned cfg-LittleFS file (WITNESS_OFFSETS_FILE_PATH, pref_cfg_fs rev-prefixed record,
// cfg only, no NVS twin: the feature is new). Same shape as ct_verify_store.c: pure validator, RAM truth,
// pref_cfg_fs_commit(), a bad file reads as "no offsets" and is logged.
//
// MEANING STAMP. Each zone's entry carries a hash of what the offset is a statement ABOUT: the zone's
// thermocouple assignment (thermo_mask), TC type, calibration offset and sheath lag tau
// (witness_offsets_meaning_hash()). witness_offsets_get() validates against the LIVE zones config in RAM
// (zones_config_witness_meaning(), computed under the zones lock), so an offset is never served for a zone whose
// meaning changed, whether or not the change was saved. witness_offsets_zones_changed() (zones_config_store.c, after
// every save attempt whatever its result, and at load) additionally clears the stale entries and marks the table
// dirty for witness_offsets_flush(). An unknown live stamp (0) serves nothing and refuses set/import.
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
/* WP8b M-b: an unusable or newer-version file is kept as is until an explicit set/import/clear, which first copies it here. */
#define WITNESS_OFFSETS_BAD_FILE_PATH "witness_off.bad"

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

/* PURE. FNV-1a over thermo_mask, tc_type, cal_offset_c QUANTISED to 0.01 C (WP8b L2; NaN canonical) and tau_s. Never 0.
 * For a J7 (safety-TC) zone the caller passes the PICO's tc_type and tc_offset_c (the zone's own tc_type/cal_offset_c are
 * dead for J7). */
uint32_t witness_offsets_meaning_hash(uint8_t thermo_mask, uint8_t tc_type, float cal_offset_c, uint16_t tau_s);

/* A1/A2: the witness-offsets-only salt a tubed zone's stamp carries (0 stays 0). */
uint32_t witness_offsets_series_salt(uint32_t meaning);

/* The stamp the learned-offset store compares: zones_config_witness_meaning(), salted for a zone with tc_sheath_tau_s > 0. The TC-suspect store
 * keeps using the unsalted zones_config_witness_meaning() (its latch survives this update). */
bool zones_config_witness_offsets_meaning(uint8_t zone, uint32_t *out_meaning);

/* Provided by zones_config_accessors.c (host tests stub it): the live witness_offsets_meaning_hash() of a zone's
 * thermocouple assignment, TC type, calibration offset and lag tau read from the zones config in RAM under the zones
 * lock (a J7 zone: the Pico's tc_type and tc_offset_c from the safety param mirror). False for a zone that does not exist.
 * *out_meaning == 0 means UNKNOWN: a zone with no thermocouple (mask 0, WP8b L4), or a J7 zone whose Pico values were never
 * fetched. Unknown serves nothing and refuses set/import, and never clears anything. */
bool zones_config_witness_meaning(uint8_t zone, uint32_t *out_meaning);

/* WP8b L1: initialises the store's locks. nvs_load calls it before the trustworthy branch so no task can reach an
 * uninitialised lock; every other entry also self-initialises (atomic, race-free). Idempotent. */
void witness_offsets_store_init(void);

/* WP8b M3: registers the function that queues a witness_offsets_flush() on the flash worker (zones_config_store.c). A
 * set/import/clear_all whose write failed calls it (outside the save lock) so the dirty table is retried. */
void witness_offsets_set_flush_requester(void (*fn)(void));

/* Loads the file into RAM (the ONLY file read), then reconciles any stamps reported earlier. Call once at boot
 * from the init task, before the zones load hook (zones_config_store.c nvs_load does). Idempotent. A missing or
 * bad file leaves "no offsets" (a bad one is logged and left on flash untouched). Returns an error for an unusable
 * existing file, or ESP_ERR_INVALID_STATE when cfg_fs is not mounted: then the store stays UNSTARTED and the next
 * set/import/flush/can_persist retries the read (nothing is ever written over an unread file). witness_offsets_get/snapshot never load: before start they report nothing. */
esp_err_t witness_offsets_store_start(void);

/* True and fills the l and n outputs when zone has a learned offset (n > 0) whose meaning stamp equals the LIVE one
 * (false when the live stamp is unknown). RAM only; safe from the executor. */
bool witness_offsets_get(uint8_t zone, float *l, int *n);

/* Sets one zone (n == 0 clears it: l must then be 0). Stamps the zone's current meaning. RAM first, then one
 * write (httpd handler; reads the file first if it was never read); no write when nothing changed. Returns
 * ESP_ERR_INVALID_ARG for out-of-range input, ESP_ERR_INVALID_STATE (nothing changed) when n > 0 and the zone's live
 * stamp is unknown or the file could not be read yet, or the write error (RAM keeps the new value). Do not call under s_exec.lock. */
esp_err_t witness_offsets_set(uint8_t zone, float l, int n);

/* Same, with the distinct outcome WP8b M3 needs: *ram_changed (may be NULL) is true when the RAM table changed even
 * though the return is an error (the write failed: the new value serves this firing, a flush retry is queued), false
 * when nothing changed (identical value, refused, unknown stamp, unread file). */
esp_err_t witness_offsets_set_ex(uint8_t zone, float l, int n, bool *ram_changed);

/* Clears every learned offset (kiln_cfg_store_apply: a different kiln config must not inherit offsets). Persists; a
 * failed write keeps the RAM clear, leaves the table dirty and queues a flush retry. */
esp_err_t witness_offsets_clear_all(void);

/* Zones-config hook (zones_config_store.c nvs_save/nvs_load): `meaning[i]` is the live
 * witness_offsets_meaning_hash() of zone i. RAM ONLY: records the stamps, clears every learned zone whose stamp
 * differs (a stamp of 0 on file never matches) and marks the table dirty. NEVER reads or writes a file and takes no save lock, so any task (executor,
 * autotune, httpd) may call it directly. The persist is witness_offsets_flush(). */
esp_err_t witness_offsets_zones_changed(const uint32_t *meaning, size_t count);

/* Same, plus `gone_mask` (bit z = zone z is no longer enabled, thermo_count lowered): a learned offset on a gone zone is cleared. */
esp_err_t witness_offsets_zones_changed_ex(const uint32_t *meaning, size_t count, uint8_t gone_mask);

/* Persists a dirty table (one write). zones_config_store.c calls it from zones_autosave_job(), which nvs_save()
 * dispatches onto the flash worker (inline when already on it), and once at boot after the load hook. No-op when
 * not dirty. A failed write leaves it dirty for the next flush. */
esp_err_t witness_offsets_flush(void);

/* True while a clear/set is not yet persisted. */
bool witness_offsets_dirty(void);

/* True when a set/import can write now: the file was read (or is confirmed absent or unusable: an unusable file is
 * treated as empty and overwritten, WP8b M2), cfg_fs is mounted and no factory reset is in flight. Backup import pass 1 calls it. */
bool witness_offsets_can_persist(void);

/* True once the file was really read (never loads). While false, witness_offsets_get() reports nothing for every zone: that is NOT "no learned offset". */
bool witness_offsets_ready(void);

/* Factory reset (kiln_scope_cfg_files_delete): deletes the file and clears the RAM table UNDER the witness save lock,
 * so a flush in progress cannot recreate it after the erase. Returns cfg_fs_delete()'s result. */
esp_err_t witness_offsets_erase_for_reset(void);

/* Backup export: copies the raw RAM table (zones with n == 0 report l = 0 and meaning 0). Returns the zone count. */
size_t witness_offsets_snapshot(float l_out[WITNESS_OFFSETS_MAX_ZONES], int n_out[WITNESS_OFFSETS_MAX_ZONES],
                                uint32_t meaning_out[WITNESS_OFFSETS_MAX_ZONES]);

/* Backup import: replaces every zone in one write (n == 0 clears). All values must pass witness_offsets_values_ok()
 * or nothing changes (ESP_ERR_INVALID_ARG). A zone with n > 0 is kept only when backup_meaning[z] equals the live
 * meaning stamp of the RESTORED zone; otherwise (mismatch, or an old backup with no stamp: pass NULL or 0) it is
 * cleared and its bit set in *cleared_mask (not an error). A zone whose live stamp is unknown is SKIPPED (its current
 * entry is left alone, its bit set in *cleared_mask); the other zones still import (WP8b LOW-4). ESP_ERR_INVALID_STATE (nothing
 * changed) when the file could not be read. */
esp_err_t witness_offsets_import(const float l[WITNESS_OFFSETS_MAX_ZONES], const int n[WITNESS_OFFSETS_MAX_ZONES],
                                 const uint32_t backup_meaning[WITNESS_OFFSETS_MAX_ZONES], uint32_t *cleared_mask);

/* Host tests only: number of witness_offsets_clear_all() calls since reset_for_test (kiln_cfg_store_apply test). */
uint32_t witness_offsets_clear_all_calls_for_test(void);

/* Host tests only: forget RAM state so the next call reloads the file. */
void witness_offsets_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif /* WITNESS_OFFSETS_STORE_H */
