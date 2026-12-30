// retired_tuner_stores -- one-shot removal of the saved data of the trial-and-error tuner (iter_tune) and its
// firing scorer (firing_shadow), both removed 2026-12-28 (owner decision, TUNERDEAD). Neither module changed a
// gain or a firing; what a board still holds from them is dead data:
//   - NVS partition kiln_nvs, namespace "iter_tune", keys "ittblob" and "ittrev" (the frozen pre-2026-10-07 copy);
//   - NVS partition kiln_nvs, namespace "shadow_tune", key "sdwblob" (the scorer's verdict counters (firings scored, accepted, rejected; 36 bytes));
//   - cfg file "iter_tune.bin" and a kept "iter_tune.bin.bad" copy.
// Exactly these names are removed and nothing else. Absent names are not errors, so running this on every boot is
// cheap and idempotent. A failure (cfg not mounted, NVS busy) leaves the data in place and the next boot retries; the
// data is never read by anything, so a leftover is harmless. A factory reset stays complete without this call:
// the kiln-scope reset erases all of kiln_nvs and still lists "iter_tune.bin" (kiln_scope_cfg_files.c).
#ifndef RETIRED_TUNER_STORES_H
#define RETIRED_TUNER_STORES_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The retired cfg file names (also used by the backup restore skip list and the reset list). */
#define RETIRED_ITER_TUNE_CFG_FILE "iter_tune.bin"
#define RETIRED_ITER_TUNE_CFG_BAD_FILE "iter_tune.bin.bad"

/* Removes the retired NVS keys and cfg files listed above. Returns ESP_OK when every one is gone afterwards, the
 * first error otherwise (everything is still attempted). */
esp_err_t retired_tuner_stores_erase(void);

#ifdef __cplusplus
}
#endif

#endif // RETIRED_TUNER_STORES_H
