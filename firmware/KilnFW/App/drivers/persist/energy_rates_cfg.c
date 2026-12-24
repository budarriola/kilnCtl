// energy_rates_cfg -- see energy_rates_cfg.h.
#include "energy_rates_cfg.h"

#include <stdlib.h>
#include <string.h>

#include "cfg_fs.h"
#include "cfg_save_lock.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "esp_log.h"
#include "persist_scratch.h"
#include "pref_cfg_fs.h"

static const char *TAG = "energy_rates";

/* tools/check_kiln_scope_cfg_mirrors.ps1: cfg-only, owned by the kiln-scope reset. */
#define ENERGY_RATES_CFG_ONLY_PARTITION "kiln_nvs"

_Static_assert(ENERGY_RATES_BLOB_BYTES <= PREF_CFG_FS_MAX_LARGE_ITEM, "energy rates record must fit pref_cfg_fs");

static EXT_RAM_BSS_ATTR energy_rates_t s_rates; /* PSRAM: DRAM bss budget */
static bool s_started;
static bool s_unreadable; /* the file's state could not be determined at start: saves refused (it may hold a newer value) */
static uint32_t s_rev;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static cfg_save_lock_t s_save = CFG_SAVE_LOCK_INIT;

bool energy_rates_cfg_file_validate(const void *bytes, size_t len)
{
    energy_rates_t *t = (energy_rates_t *)persist_scratch_alloc(sizeof(*t));
    if (t == NULL) {
        return false;
    }
    bool ok = energy_rates_decode((const uint8_t *)bytes, len, t);
    free(t);
    return ok;
}

esp_err_t energy_rates_cfg_start(void)
{
    uint8_t *blob = (uint8_t *)persist_scratch_alloc(ENERGY_RATES_BLOB_BYTES);
    energy_rates_t *t = (energy_rates_t *)persist_scratch_alloc(sizeof(*t));
    if (blob == NULL || t == NULL) {
        free(blob);
        free(t);
        ESP_LOGW(TAG, "no memory to read the rate schedule -- the empty schedule stands this boot");
        return ESP_ERR_NO_MEM;
    }
    uint32_t rev = 0;
    bool valid = false;
    esp_err_t err = pref_cfg_fs_load_raw_checked(ENERGY_RATES_FILE_PATH, ENERGY_RATES_BLOB_BYTES,
                                                 energy_rates_cfg_file_validate, blob, &rev, &valid);
    energy_rates_init_empty(t);
    if (err == ESP_OK && valid && energy_rates_decode(blob, ENERGY_RATES_BLOB_BYTES, t)) {
        ESP_LOGI(TAG, "rate schedule loaded: %u entries, default price %u (rev=%lu)", (unsigned)t->count,
                 (unsigned)t->default_price, (unsigned long)rev);
    } else {
        energy_rates_init_empty(t);
        rev = valid ? rev : 0;
    }
    portENTER_CRITICAL(&s_mux);
    s_rates = *t;
    s_rev = rev;
    s_started = true;
    s_unreadable = (err != ESP_OK);
    portEXIT_CRITICAL(&s_mux);
    free(blob);
    free(t);
    return err;
}

void energy_rates_cfg_get(energy_rates_t *out)
{
    portENTER_CRITICAL(&s_mux);
    if (s_started) {
        *out = s_rates;
    } else {
        energy_rates_init_empty(out);
    }
    portEXIT_CRITICAL(&s_mux);
}

esp_err_t energy_rates_cfg_set(const energy_rates_t *in)
{
    if (in == NULL || !energy_rates_validate(in, NULL, 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t *blob = (uint8_t *)persist_scratch_alloc(ENERGY_RATES_BLOB_BYTES);
    if (blob == NULL) {
        return ESP_ERR_NO_MEM;
    }
    energy_rates_encode(in, blob);
    cfg_save_lock_take(&s_save);
    esp_err_t err;
    if (cfg_save_lock_reset_refused() || s_unreadable) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        uint32_t new_rev = s_rev + 1;
        err = pref_cfg_fs_commit(ENERGY_RATES_FILE_PATH, blob, ENERGY_RATES_BLOB_BYTES, new_rev, "energy rates");
        if (err == ESP_OK) {
            portENTER_CRITICAL(&s_mux);
            s_rates = *in;
            s_rev = new_rev;
            s_started = true;
            portEXIT_CRITICAL(&s_mux);
        }
    }
    cfg_save_lock_give(&s_save);
    free(blob);
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "rate schedule saved: %u entries, default price %u", (unsigned)in->count,
                 (unsigned)in->default_price);
    }
    return err;
}

void energy_rates_cfg_reset_for_test(void)
{
    portENTER_CRITICAL(&s_mux);
    memset(&s_rates, 0, sizeof(s_rates));
    s_started = false;
    s_unreadable = false;
    s_rev = 0;
    portEXIT_CRITICAL(&s_mux);
}
