// energy_rates_cfg -- the persisted electricity rate schedule (ROADMAP row COST, package r1).
// The record, its rules and the matching function live in energy_rates.h (pure). This module is the store:
// one cfg-LittleFS file (ENERGY_RATES_FILE_PATH, `<4-byte rev><379-byte record>`, version and CRC checked),
// cfg only (no NVS copy, there never was one), written with pref_cfg_fs_commit() (atomic: a power loss leaves
// the old file or the new one). The in-RAM copy lives in PSRAM (EXT_RAM_BSS_ATTR): the DRAM budgets are full.
//
// Loading: an absent, wrong-size, wrong-version, CRC-failing or otherwise invalid file is the empty schedule
// (energy_rates_init_empty()); the rejected file is kept as energy_rates.dat.bad by pref_cfg_fs, and no other
// store is touched. Saving: all-or-nothing, RAM changes only after the file is written, so live == stored.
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

/* Reads the file once after cfg_fs mounts. Non-fatal and idempotent: ESP_OK even when the file is absent or
 * invalid (the empty schedule stands); an error code only when the file's state could not be determined (an I/O
 * error), in which case saves are refused by pref_cfg_fs until a clean read. */
esp_err_t energy_rates_cfg_start(void);

/* Copies the live schedule (the empty schedule before start). O(1), RAM only. */
void energy_rates_cfg_get(energy_rates_t *out);

/* Validates and persists a new schedule, then publishes it. ESP_ERR_INVALID_ARG for an invalid record (nothing
 * changes), ESP_ERR_INVALID_STATE while a factory reset is in flight or cfg is not mounted, any other code from the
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
