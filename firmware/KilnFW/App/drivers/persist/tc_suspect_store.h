// tc_suspect_store -- per-zone "thermocouple suspect" latch (docs/WITNESS_CONE_PLAN.md decision 70).
//
// When a firing ends with a zone whose cones read GROSSLY behind its neighbours on repeated looks (witness_tc BEHIND /
// UPRIGHT_LB, excess >= WITNESS_TC_BLOCK_EXCESS_C beyond the learned offset, on >= WITNESS_TC_BLOCK_LOOKS accepted looks of
// one firing), the zone is latched BLOCK: the NEXT firing start is refused (409, names the zone) until the user marks the
// thermocouple "repaired / checked OK" (tc_suspect_clear, which also clears that zone's learned offset) or changes the zone's
// thermocouple assignment / type / calibration / lag tau (the same meaning stamp WP8 uses; tc_suspect_zones_changed). A
// smaller or single-look excess is WARN only: shown on the zones page, never blocks.
//
// One small versioned cfg-LittleFS file (TC_SUSPECT_FILE_PATH), cfg only, written with pref_cfg_fs_commit() (atomic: a
// power loss leaves the old file or the new one). Written ONLY from the flash worker (tc_suspect_flush, via the firing
// stats persist job) or the httpd handler (clear / import); NEVER from the executor task: the executor only calls
// tc_suspect_note_run_end(), which is RAM only (a pending mask, applied and persisted by the next flush).
// Fail-open when the file could not be read (a start is not refused on state the board cannot see; logged).
#ifndef TC_SUSPECT_STORE_H
#define TC_SUSPECT_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TC_SUSPECT_FILE_PATH "tc_suspect.bin"
/* WP8b M-b: an unusable / newer-version file is kept untouched until an explicit write, which first copies it here. */
#define TC_SUSPECT_BAD_COPY_NAME "tc_suspect.bad"
#define TC_SUSPECT_MAX_ZONES 3u
#define TC_SUSPECT_VERSION   1u

#define TC_SUSPECT_NONE  0u
#define TC_SUSPECT_WARN  1u /* shown, never blocks */
#define TC_SUSPECT_BLOCK 2u /* blocks the next firing start */

typedef struct {
    uint8_t  state;     /* TC_SUSPECT_* */
    uint8_t  pad[3];    /* always 0 */
    uint32_t meaning;   /* witness_offsets_meaning_hash() at latch time; 0 iff state == NONE */
} tc_suspect_zone_t;

typedef struct {
    uint8_t version;
    uint8_t zone_count;
    uint8_t reserved[2];
    tc_suspect_zone_t zone[TC_SUSPECT_MAX_ZONES];
} tc_suspect_blob_t;

/* PURE. Exact size, version, zone_count, zero reserved/pad, state 0..2, meaning != 0 iff state != 0. */
bool tc_suspect_blob_validate(const void *bytes, size_t len);

/* WP8b L1/LOW-1: initialises the store locks; nvs_load calls it next to witness_offsets_store_init() before any task can reach it. */
void tc_suspect_store_init(void);

/* One read of the file at boot (init task, after cfg_fs mounts). Idempotent; ESP_ERR_INVALID_STATE (unstarted, retried by the
 * next flush/clear) when cfg_fs is unmounted. A bad (unparseable / newer-version) file is logged and left untouched until an explicit write. */
esp_err_t tc_suspect_store_start(void);

/* Current state of a zone (NONE when the file was not read or the zone's KNOWN stamp changed; an UNKNOWN stamp holds the stored latch: fail closed). Includes the pending
 * run-end mask. RAM only. */
uint8_t tc_suspect_get(uint8_t zone);

/* Executor side, RAM ONLY, lock-brief, no stamp lookup: marks zones for the next flush. block_mask / warn_mask bit z = zone z. */
void tc_suspect_note_run_end(uint8_t block_mask, uint8_t warn_mask);

/* Flash worker: stamps the pending marks with the live meaning, persists. No-op when nothing is dirty or pending. */
esp_err_t tc_suspect_flush(void);

/* Decision 70 (a): clears the zone's latch (any state) and persists. ESP_ERR_INVALID_ARG for a bad zone. The caller also
 * resets the zone's learned offset and enforces the mode gate. */
esp_err_t tc_suspect_clear(uint8_t zone);

/* Zones-config hook (same call site as witness_offsets_zones_changed): RAM only; clears every zone whose stamp differs and
 * marks the table dirty (decision 70 (b)). */
esp_err_t tc_suspect_zones_changed(const uint32_t *meaning, size_t count, uint8_t gone_mask);

/* The start gate: true when some zone IN consider_mask is BLOCK (the caller passes the profile's zones that are enabled and have a
 * thermocouple: a disabled zone can neither be fixed nor checked, so it never blocks); writes "zone N thermocouple ..." into msg. */
bool tc_suspect_start_refusal(uint8_t consider_mask, char *msg, size_t cap);
/* The same refusal against the RAM pending (run-end noted, not yet flushed) block mask only: no stamp lookup, safe under s_exec.lock. The
 * start re-checks it there so a run ending between the unlocked check and the lock cannot slip a start through. */
bool tc_suspect_pending_block(uint8_t consider_mask, char *msg, size_t cap);

bool tc_suspect_dirty(void);
bool tc_suspect_ready(void);
bool tc_suspect_can_persist(void);

/* Factory reset: deletes the file and clears RAM under the save lock. */
esp_err_t tc_suspect_erase_for_reset(void);

/* Backup export: raw RAM table (state 0 reports meaning 0). */
size_t tc_suspect_snapshot(uint8_t state_out[TC_SUSPECT_MAX_ZONES], uint32_t meaning_out[TC_SUSPECT_MAX_ZONES]);

/* Backup import (never weakens: per zone the stricter of the current and the imported state is kept; a zone with an unknown live
 * stamp is skipped, not an error): replaces zones in one write. A zone with state != 0 is kept only when backup_meaning[z] equals the live
 * stamp of the RESTORED zone, else cleared (bit in *cleared_mask). INVALID_ARG on a bad state. */
esp_err_t tc_suspect_import(const uint8_t state[TC_SUSPECT_MAX_ZONES], const uint32_t backup_meaning[TC_SUSPECT_MAX_ZONES],
                            uint32_t *cleared_mask);

void tc_suspect_reset_for_test(void);

#ifdef __cplusplus
}
#endif
#endif
