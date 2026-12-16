// witness_run_store -- the finished-run summary of the witness cones' thermocouple check (WP10, docs/WITNESS_CONE_PLAN.md sec 7.2): the run's `tc_run`
// (the OR of the flagged reasons and the largest excess per zone and direction) kept for the last 8 firings, because the witness record is RAM only
// and a finished-run read has no other source.
//
// Storage: ONE small versioned cfg-LittleFS file ("witness_runs.bin", pref_cfg_fs rev-prefixed record), a ring of WITNESS_RUN_STORE_RING entries keyed
// by (profile id, run_started_unix_s) = the identity of the firing-history record of the same run. The versionless firing-history blob is NOT
// touched. Not in backups (the firing history is not either). Written once per run, at run end, from firing_stats_persist_impl() on the flash
// worker, never from the executor task. A missing, unreadable or corrupt file reads as an EMPTY ring (no entry), never as an error; a corrupt file is
// replaced by the next write. A version bump or a size mismatch is the same case: it reads as empty and is overwritten, there is no migration. A run without a clock (started 0) has no key and is not stored.
#ifndef WITNESS_RUN_STORE_H
#define WITNESS_RUN_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "witness_record.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WITNESS_RUN_STORE_FILE_PATH "witness_runs.bin"
#define WITNESS_RUN_STORE_RING 8
#define WITNESS_RUN_STORE_VERSION 1u
#define WITNESS_RUN_STORE_MAGIC 0x57525331u /* "WRS1" */
#define WITNESS_RUN_STORE_ZONES 4
#define WITNESS_RUN_STORE_MAX_C10 30000 /* 3000.0 C in tenths: far above any real excess, bounds a corrupt value */

_Static_assert(WITNESS_RUN_STORE_ZONES == WITNESS_REC_ZONES, "the stored summary must hold every record zone");

typedef struct {
    uint32_t started_unix_s;
    uint8_t profile_id;
    uint8_t differ;
    uint8_t used;
    uint8_t reserved;
    uint8_t reason[WITNESS_RUN_STORE_ZONES];
    int16_t behind10[WITNESS_RUN_STORE_ZONES], ahead10[WITNESS_RUN_STORE_ZONES], lbehind10[WITNESS_RUN_STORE_ZONES], lahead10[WITNESS_RUN_STORE_ZONES];
    int16_t differ10;
    int16_t reserved2;
} witness_run_entry_t;

typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t count; /* used entries, newest first */
    uint8_t reserved[2];
    witness_run_entry_t e[WITNESS_RUN_STORE_RING];
} witness_run_ring_t;

/* Pure (host tested). */
bool witness_run_ring_validate(const void *bytes, size_t len);
void witness_run_ring_init(witness_run_ring_t *r);
/* Newest first; the same (profile, started) replaces its older entry; a full ring drops the oldest. started 0 is refused (false). */
bool witness_run_ring_insert(witness_run_ring_t *r, uint8_t profile_id, uint32_t started_unix_s, const witness_tc_sum_t *run);
/* False when no entry has this exact (profile id, started): a mismatched run id never returns another run's summary. */
bool witness_run_ring_find(const witness_run_ring_t *r, uint8_t profile_id, uint32_t started_unix_s, witness_tc_sum_t *out);

/* I/O. record(): load (missing/corrupt = empty), insert, commit. Flash worker only. get(): safe empty state (false) on any problem. */
esp_err_t witness_run_store_record(uint8_t profile_id, uint32_t started_unix_s, const witness_tc_sum_t *run);
bool witness_run_store_get(uint8_t profile_id, uint32_t started_unix_s, witness_tc_sum_t *out);
/* The whole ring in one heap allocation (caller frees; an unreadable file is an empty ring; NULL only when out of memory): load ONCE per request,
 * then witness_run_ring_find() per record. */
witness_run_ring_t *witness_run_store_load(void);
/* Drop every entry of one profile (pure; returns how many were removed). */
int witness_run_ring_remove_profile(witness_run_ring_t *r, uint8_t profile_id);
/* A firing-history slot delete removes that profile's entries (flash worker only; no write when it had none). */
esp_err_t witness_run_store_erase_profile(uint8_t profile_id);
/* The summary as a JSON array (the shape of the witness route's tc_run): [{"zone":z,"reason":"behind","excess_c":x},...], at most 8 items. Writes at most cap bytes
 * (NUL included) and returns the length; "[]" when nothing was flagged; 0 only when cap is too small for even "[]". */
size_t witness_run_store_items_json(const witness_tc_sum_t *run, char *out, size_t cap);

/* The profiles-scope reset removes the whole file with the history it belongs to (a single slot delete goes through witness_run_store_erase_profile()). */
esp_err_t witness_run_store_erase(void);

#ifdef __cplusplus
}
#endif

#endif
