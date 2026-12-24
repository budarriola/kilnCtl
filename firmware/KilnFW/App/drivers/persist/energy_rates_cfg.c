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
static uint32_t s_rev;
/* Zero-initialised (.bss) and set up by energy_rates_cfg_init_locks() at start: initialised spinlocks and the save
 * lock would sit in .data (internal DRAM, 108 bytes, budget full). Nothing takes them before start (get/set check
 * s_started first). */
static portMUX_TYPE s_mux;
static cfg_save_lock_t s_save;

/* Unprotected on purpose: energy_rates_cfg_start() is the only writer and runs single-threaded on the main task
 * before any HTTP route (and so any other caller) exists; get()/set() refuse until s_started. Same pattern as
 * tc_suspect_store.c:36. */
static bool s_locks_ready;

static void energy_rates_cfg_init_locks(void)
{
    if (s_locks_ready) { /* once: the save lock registers itself with the factory-reset barrier */
        return;
    }
    s_locks_ready = true;
    s_mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    memset(&s_save, 0, sizeof(s_save));
    s_save.mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
}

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
    if (s_started) { /* idempotent: a second call touches nothing (the first one ran before any reader existed) */
        return pref_cfg_fs_rev_unknown(ENERGY_RATES_FILE_PATH) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
    }
    energy_rates_cfg_init_locks();
    uint8_t *blob = (uint8_t *)persist_scratch_alloc(ENERGY_RATES_BLOB_BYTES);
    energy_rates_t *t = (energy_rates_t *)persist_scratch_alloc(sizeof(*t));
    if (blob == NULL || t == NULL) {
        free(blob);
        free(t);
        /* The file's state is unknown: refuse saves (as an unreadable file would), the empty schedule stands. */
        pref_cfg_fs_mark_rev_unknown(ENERGY_RATES_FILE_PATH);
        ESP_LOGE(TAG, "no memory to read the rate schedule -- the empty schedule stands this boot, saves refused");
        portENTER_CRITICAL(&s_mux);
        energy_rates_init_empty(&s_rates);
        s_rev = 0;
        s_started = true;
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_NO_MEM;
    }
    /* Cfg-only store, like the neighbours whose NVS writer never existed or was retired: no NVS candidate
     * (nvs_valid=false). A present but rejected file is copied to .bad, saves are refused and the store is listed
     * degraded in /api/cfgfs; an absent file is simply the empty schedule. */
    uint32_t rev = 0;
    bool used_file = false;
    bool have = pref_cfg_fs_resolve_nvs_retired(ENERGY_RATES_FILE_PATH, blob, ENERGY_RATES_BLOB_BYTES, false, 0,
                                                energy_rates_cfg_file_validate, blob, &rev, &used_file);
    /* Decode into scratch, then publish under the spinlock (a failed decode leaves t zeroed; use the empty record). */
    bool ok = have && energy_rates_decode(blob, ENERGY_RATES_BLOB_BYTES, t);
    if (ok) {
        ESP_LOGI(TAG, "rate schedule loaded: %u entries, default price %u (rev=%lu)", (unsigned)t->count,
                 (unsigned)t->default_price, (unsigned long)rev);
    } else {
        energy_rates_init_empty(t);
        rev = 0;
    }
    portENTER_CRITICAL(&s_mux);
    s_rates = *t;
    s_rev = rev;
    s_started = true;
    portEXIT_CRITICAL(&s_mux);
    free(t);
    free(blob);
    return pref_cfg_fs_rev_unknown(ENERGY_RATES_FILE_PATH) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
}

void energy_rates_cfg_get(energy_rates_t *out)
{
    if (!s_started) { /* before start the locks are not initialised yet */
        energy_rates_init_empty(out);
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_rates;
    portEXIT_CRITICAL(&s_mux);
}

esp_err_t energy_rates_cfg_set(const energy_rates_t *in)
{
    if (in == NULL || !energy_rates_validate(in, NULL, 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_started) { /* before start() the rejected-file refusal is not known yet: never save */
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *blob = (uint8_t *)persist_scratch_alloc(ENERGY_RATES_BLOB_BYTES);
    if (blob == NULL) {
        return ESP_ERR_NO_MEM;
    }
    energy_rates_encode(in, blob);
    cfg_save_lock_take(&s_save);
    esp_err_t err;
    if (cfg_save_lock_reset_refused()) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        uint32_t new_rev = s_rev + 1;
        err = pref_cfg_fs_commit(ENERGY_RATES_FILE_PATH, blob, ENERGY_RATES_BLOB_BYTES, new_rev, "energy rates");
        if (err == ESP_OK) {
            portENTER_CRITICAL(&s_mux);
            s_rates = *in;
            s_rev = new_rev;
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
    s_rev = 0;
    portEXIT_CRITICAL(&s_mux);
}
