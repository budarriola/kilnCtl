// See retired_tuner_stores.h for the rationale.
#include "retired_tuner_stores.h"

#include "esp_log.h"

#include "legacy_nvs_erase.h"
#include "nvs_key_check.h"
#include "pref_cfg_fs.h"

static const char *TAG = "retired_tuner";

#define RETIRED_NVS_PARTITION "kiln_nvs"
#define RETIRED_ITER_TUNE_NAMESPACE "iter_tune"
#define RETIRED_ITER_TUNE_KEY_BLOB "ittblob"
#define RETIRED_ITER_TUNE_KEY_REV "ittrev"
#define RETIRED_SHADOW_NAMESPACE "shadow_tune"
#define RETIRED_SHADOW_KEY_BLOB "sdwblob"
NVS_KEY_LEN_CHECK(RETIRED_NVS_PARTITION);
NVS_KEY_LEN_CHECK(RETIRED_ITER_TUNE_NAMESPACE);
NVS_KEY_LEN_CHECK(RETIRED_ITER_TUNE_KEY_BLOB);
NVS_KEY_LEN_CHECK(RETIRED_ITER_TUNE_KEY_REV);
NVS_KEY_LEN_CHECK(RETIRED_SHADOW_NAMESPACE);
NVS_KEY_LEN_CHECK(RETIRED_SHADOW_KEY_BLOB);

/* Probe read-only first: a read-write open CREATES a missing namespace (nvs_open), so a board that never had the tuner,
 * or was just factory reset, would get two dead namespace entries written to flash by the clean-up itself. */
static esp_err_t erase_retired_keys(const char *ns, const char *const *keys, size_t nkeys)
{
    hal_kv_handle_t h;
    hal_status_t st = hal_kv_open(&h, ns, HAL_KV_MODE_READ_ONLY, RETIRED_NVS_PARTITION);
    if (st == HAL_NOT_FOUND) {
        return ESP_OK;
    }
    if (st == HAL_OK) {
        hal_kv_close(&h);
    }
    return legacy_nvs_erase_keys(TAG, RETIRED_NVS_PARTITION, ns, keys, nkeys);
}

esp_err_t retired_tuner_stores_erase(void)
{
    esp_err_t first = ESP_OK;
    static const char *const k_iter[] = {RETIRED_ITER_TUNE_KEY_BLOB, RETIRED_ITER_TUNE_KEY_REV};
    static const char *const k_shadow[] = {RETIRED_SHADOW_KEY_BLOB};
    esp_err_t e = erase_retired_keys(RETIRED_ITER_TUNE_NAMESPACE, k_iter, 2);
    if (e != ESP_OK && first == ESP_OK) {
        first = e;
    }
    e = erase_retired_keys(RETIRED_SHADOW_NAMESPACE, k_shadow, 1);
    if (e != ESP_OK && first == ESP_OK) {
        first = e;
    }
    e = pref_cfg_fs_remove(RETIRED_ITER_TUNE_CFG_FILE);
    if (e != ESP_OK && first == ESP_OK) {
        first = e;
    }
    e = pref_cfg_fs_remove(RETIRED_ITER_TUNE_CFG_BAD_FILE);
    if (e != ESP_OK && first == ESP_OK) {
        first = e;
    }
    if (first != ESP_OK) {
        ESP_LOGW(TAG, "retired tuner data not fully removed (%s) -- retried next boot", esp_err_to_name(first));
    }
    return first;
}
