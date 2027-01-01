// cooling_cfg -- the persisted cooling settings (COOLING package, owner 2026-12-26): the SAFE OPENING TEMPERATURE and this
// kiln's measured cooling numbers. One small cfg-LittleFS file (COOLING_CFG_FILE_PATH, `<4-byte rev><16-byte record>`), cfg
// only, written with pref_cfg_fs_commit(): on a CHANGE of the safe temperature only, and once after a complete cooldown for the
// model (never periodically). Stored in degrees C (tenths); the pages show the selected unit.
// Defaults: 93.3 C = 200 F, range 37.8 .. 148.9 C = 100 .. 300 F. The model is the kiln's last measured cooling (a, b of
// cooling_estimate.h) or absent. A rejected or unreadable file means defaults for this boot and refused saves, like the
// neighbouring cfg-only stores. Factory reset: the file is in kiln_scope_cfg_files.c's list.
#ifndef COOLING_CFG_H
#define COOLING_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cooling_estimate.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define COOLING_CFG_FILE_PATH "cooling.dat"
#define COOLING_CFG_BLOB_BYTES 16u
/* Tenths of a degree C. */
#define COOLING_SAFE_OPEN_DEFAULT_DC 933
#define COOLING_SAFE_OPEN_MIN_DC 378
#define COOLING_SAFE_OPEN_MAX_DC 1489

/* Reads the file once after cfg_fs mounts. Non-fatal, idempotent. */
esp_err_t cooling_cfg_start(void);

/* Tenths of a degree C; the default before start. O(1). */
int16_t cooling_cfg_safe_open_dc(void);

/* Sets the safe opening temperature. ESP_ERR_INVALID_ARG outside the range (nothing changes); an unchanged value writes NOTHING and
 * returns ESP_OK; ESP_ERR_INVALID_STATE before start, during a factory reset, cfg unmounted or the store unreadable. */
esp_err_t cooling_cfg_set_safe_open_dc(int16_t dc);

/* The safe opening temperature as the settings route and tests read it: `text` is degrees C ("93.3"), 37.8 .. 148.9 (a tenth of a degree
 * of slack, so 100 F and 300 F typed in the page survive the round trip). false for text that is not exactly a number or is outside the
 * range (nothing is clamped); *out_dc is then untouched. */
bool cooling_cfg_parse_safe_open_c(const char *text, int16_t *out_dc);

/* TIMELIMIT (owner 2026-12-31): the longest firing in whole hours, 1..168, default 36, kept in the same record (byte 12; older files read as the default).
 * set: ESP_ERR_INVALID_ARG outside the range, an unchanged value writes nothing. parse: a plain whole number "1".."168" and nothing else. */
uint8_t cooling_cfg_firing_limit_h(void);
esp_err_t cooling_cfg_set_firing_limit_h(uint8_t h);
bool cooling_cfg_parse_firing_limit_h(const char *text, uint8_t *out_h);
/* The one listener (the executor's setter) is called with the stored limit at start() and after every successful change (settings route, backup restore). Register before start(). */
void cooling_cfg_set_limit_listener(void (*fn)(uint8_t h));

/* Counts every successful save: the cooling service rebuilds its report when it changes. */
uint32_t cooling_cfg_generation(void);

/* The stored model of the last complete cooldown; false when none. */
bool cooling_cfg_get_model(cooling_model_t *out);
/* Stores the model (after a complete cooldown). Skips the write when it is the same to 2 digits. */
esp_err_t cooling_cfg_set_model(const cooling_model_t *m);

/* cfgfs validator: `bytes` is the 16-byte record (without the rev prefix). */
bool cooling_cfg_file_validate(const void *bytes, size_t len);

void cooling_cfg_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif /* COOLING_CFG_H */
