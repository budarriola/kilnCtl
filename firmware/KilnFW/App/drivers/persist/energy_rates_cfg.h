// energy_rates_cfg -- the persisted electricity rate schedule (ROADMAP row COST, package r1).
// The record, its rules and the matching function live in energy_rates.h (pure). This module is the store:
// one cfg-LittleFS file (ENERGY_RATES_FILE_PATH, `<4-byte rev><379-byte record>`, version and CRC checked),
// cfg only (no NVS copy, there never was one), written with pref_cfg_fs_commit() (atomic: a power loss leaves
// the old file or the new one). The in-RAM copy lives in PSRAM (EXT_RAM_BSS_ATTR): the DRAM budgets are full.
//
// Loading (pref_cfg_fs_resolve_nvs_retired with no NVS candidate, as the neighbouring cfg-only stores): an absent
// file is the empty schedule. A present but rejected or unreadable file is also the empty schedule for this boot, but
// it is copied to energy_rates.dat.bad, never overwritten, listed degraded in /api/cfgfs, and saves are refused
// (HTTP 409 store-unreadable) until the operator discards it (POST /api/cfgfs/discard_rejected); no restart is needed, the next save writes rev 1.
// The same refusal applies when the boot-time scratch allocation fails (the file's state is unknown), but there the
// file is a good one with no .bad copy and is NOT listed as rejected: discard would delete a valid schedule, so
// restart the controller instead. POST /api/rates answers the same 409 for both; the store listing in /api/cfgfs
// (rejected, with a .bad copy) tells them apart. Boot and
// energy_rates_price_at() are never blocked (empty schedule, default price 0). No other store is touched. Saving: all-or-nothing, RAM changes only after the file is written, so live == stored.
// Factory reset: the file is in kiln_scope_cfg_files.c's list (deleted with the kiln scope, like tz.dat); the
// reset reboots, so the RAM copy needs no separate clearing.
#ifndef ENERGY_RATES_CFG_H
#define ENERGY_RATES_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "energy_rates.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ENERGY_RATES_FILE_PATH "energy_rates.dat"

/* Reads the file once after cfg_fs mounts. Non-fatal and idempotent: ESP_OK when the file is absent or loaded;
 * ESP_ERR_INVALID_RESPONSE when it is rejected or unreadable (the empty schedule stands and saves are refused, see
 * above; the caller does not need to act, boot continues); ESP_ERR_NO_MEM only when a scratch buffer could not be allocated (saves refused as for an unreadable file). The file is
 * decoded into PSRAM scratch and copied into the live record under the spinlock; a second call returns without
 * touching any state. Runs once, single-threaded on the main task, before any route exists. */
esp_err_t energy_rates_cfg_start(void);

/* Copies the live schedule (the empty schedule before start). O(1), RAM only. */
void energy_rates_cfg_get(energy_rates_t *out);

/* Validates and persists a new schedule, then publishes it. ESP_ERR_INVALID_ARG for an invalid record (nothing
 * changes), ESP_ERR_INVALID_STATE before energy_rates_cfg_start() has run, while a factory reset is in flight, cfg is not mounted or the store is unreadable/rejected, any other code from the
 * write; on every error the live and stored schedules are unchanged. */
esp_err_t energy_rates_cfg_set(const energy_rates_t *in);

/* cfgfs_file_validate.c / pref_cfg_fs validator: `bytes` is the 379-byte record (without the rev prefix). */
bool energy_rates_cfg_file_validate(const void *bytes, size_t len);

/* Host tests: forget everything (RAM, rev), as a power cycle would. */
void energy_rates_cfg_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif // ENERGY_RATES_CFG_H
