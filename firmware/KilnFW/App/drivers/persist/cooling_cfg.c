// cooling_cfg -- see cooling_cfg.h.
#include "cooling_cfg.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg_save_lock.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "esp_log.h"
#include "pref_cfg_fs.h"
#include "profile_executor_run_limit.h" /* TIMELIMIT: the longest-firing limit shares this record */

static const char *TAG = "cooling_cfg";

/* tools/check_kiln_scope_cfg_mirrors.ps1: cfg-only, owned by the kiln-scope reset. */
#define COOLING_CFG_ONLY_PARTITION "kiln_nvs"

#define COOLING_CFG_VERSION 1u

/* Record: [0] version, [1] model source (0 none, 2 measured), [2..3] safe_open_dc LE, [4..7] a_per_h f32, [8..11] b f32, [12] longest firing in whole hours (TIMELIMIT; 0 = the default, a file from before it reads as 0), [13..15] 0. */
typedef struct {
    int16_t safe_dc;
    uint8_t limit_h; /* 0 = RUN_LIMIT_DEFAULT_H */
    bool have_model;
    cooling_model_t model;
} cooling_cfg_state_t;

/* Zero-initialised (.bss / PSRAM): an initialised object would sit in .data (internal DRAM, budget full). The lock is set up by
 * start(); nothing takes it before (set refuses until s_started). Before start the safe temperature reads as the default. */
static EXT_RAM_BSS_ATTR cooling_cfg_state_t s_state;
static bool s_started;
static uint32_t s_rev;
static volatile uint32_t s_generation;
static cfg_save_lock_t s_save;
static void (*s_limit_listener)(uint8_t h);
static portMUX_TYPE s_state_mux; /* readers of s_state (the executor task, the page); set up by start() (zero is not 'free' on the target) */

static void encode(const cooling_cfg_state_t *st, uint8_t out[COOLING_CFG_BLOB_BYTES])
{
    memset(out, 0, COOLING_CFG_BLOB_BYTES);
    out[0] = COOLING_CFG_VERSION;
    out[1] = st->have_model ? (uint8_t)COOLING_SRC_MEASURED : 0u;
    out[2] = (uint8_t)((uint16_t)st->safe_dc & 0xffu);
    out[3] = (uint8_t)(((uint16_t)st->safe_dc >> 8) & 0xffu);
    out[12] = st->limit_h;
    if (st->have_model) {
        memcpy(out + 4, &st->model.a_per_h, 4);
        memcpy(out + 8, &st->model.b_per_h_c, 4);
    }
}

static bool decode(const uint8_t *b, size_t len, cooling_cfg_state_t *st)
{
    if (len != COOLING_CFG_BLOB_BYTES || b[0] != COOLING_CFG_VERSION) return false;
    const int16_t dc = (int16_t)(uint16_t)((uint16_t)b[2] | ((uint16_t)b[3] << 8));
    if (dc < COOLING_SAFE_OPEN_MIN_DC || dc > COOLING_SAFE_OPEN_MAX_DC) return false;
    if (b[1] != 0u && b[1] != (uint8_t)COOLING_SRC_MEASURED) return false;
    if (b[12] != 0u && !run_limit_valid_h(b[12])) return false;
    cooling_cfg_state_t t;
    memset(&t, 0, sizeof(t));
    t.safe_dc = dc;
    t.limit_h = b[12];
    if (b[1] != 0u) {
        memcpy(&t.model.a_per_h, b + 4, 4);
        memcpy(&t.model.b_per_h_c, b + 8, 4);
        t.model.src = COOLING_SRC_MEASURED;
        if (!cooling_model_valid(&t.model)) return false;
        t.have_model = true;
    }
    *st = t;
    return true;
}

bool cooling_cfg_file_validate(const void *bytes, size_t len)
{
    cooling_cfg_state_t t;
    return decode((const uint8_t *)bytes, len, &t);
}

esp_err_t cooling_cfg_start(void)
{
    if (s_started) {
        return pref_cfg_fs_rev_unknown(COOLING_CFG_FILE_PATH) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
    }
    memset(&s_save, 0, sizeof(s_save));
    s_state_mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    s_save.mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    uint8_t blob[COOLING_CFG_BLOB_BYTES];
    memset(blob, 0, sizeof(blob));
    uint32_t rev = 0;
    bool used_file = false;
    const bool have = pref_cfg_fs_resolve_nvs_retired(COOLING_CFG_FILE_PATH, blob, COOLING_CFG_BLOB_BYTES, false, 0,
                                                      cooling_cfg_file_validate, blob, &rev, &used_file);
    cooling_cfg_state_t st;
    memset(&st, 0, sizeof(st));
    st.safe_dc = COOLING_SAFE_OPEN_DEFAULT_DC;
    if (have && decode(blob, COOLING_CFG_BLOB_BYTES, &st)) {
        ESP_LOGI(TAG, "cooling settings loaded: safe opening %d (tenths of a degree C), model %s (rev=%lu)", (int)st.safe_dc,
                 st.have_model ? "stored" : "none", (unsigned long)rev);
    } else {
        st.safe_dc = COOLING_SAFE_OPEN_DEFAULT_DC;
        st.have_model = false;
        rev = 0;
    }
    s_state = st;
    s_rev = rev;
    s_started = true;
    if (s_limit_listener != NULL) s_limit_listener(cooling_cfg_firing_limit_h());
    return pref_cfg_fs_rev_unknown(COOLING_CFG_FILE_PATH) ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
}

int16_t cooling_cfg_safe_open_dc(void)
{
    return s_started ? s_state.safe_dc : (int16_t)COOLING_SAFE_OPEN_DEFAULT_DC; /* one aligned 16-bit read: never torn */
}

/* L1: the change is applied to the CURRENT state INSIDE the save lock (a copy taken before it would let a model save and a settings save
 * overlap and lose one of them, e.g. the user's temperature reverting). set_dc: 0 = leave the temperature; set_model: NULL = leave the
 * model. Saved only on change (the equality tests are inside the lock too). */
static esp_err_t commit_change(int16_t set_dc, const cooling_model_t *set_model, uint8_t set_limit_h)
{
    cfg_save_lock_take(&s_save);
    esp_err_t err = ESP_OK;
    cooling_cfg_state_t next = s_state; /* writers all hold s_save: no torn read here */
    bool changed = false;
    if (set_dc != 0 && set_dc != next.safe_dc) {
        next.safe_dc = set_dc;
        changed = true;
    }
    if (set_limit_h != 0u && set_limit_h != (next.limit_h != 0u ? next.limit_h : (uint8_t)RUN_LIMIT_DEFAULT_H)) {
        next.limit_h = set_limit_h;
        changed = true;
    }
    if (set_model != NULL &&
        !(next.have_model && fabsf(set_model->a_per_h - next.model.a_per_h) < 0.005f &&
          fabsf((set_model->b_per_h_c - next.model.b_per_h_c) * 1000.0f) < 0.005f)) {
        next.have_model = true;
        next.model = *set_model;
        next.model.src = COOLING_SRC_MEASURED;
        changed = true;
    }
    if (changed) {
        if (cfg_save_lock_reset_refused()) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            uint8_t blob[COOLING_CFG_BLOB_BYTES];
            encode(&next, blob);
            const uint32_t new_rev = s_rev + 1u;
            err = pref_cfg_fs_commit(COOLING_CFG_FILE_PATH, blob, COOLING_CFG_BLOB_BYTES, new_rev, "cooling settings");
            if (err == ESP_OK) {
                portENTER_CRITICAL(&s_state_mux);
                s_state = next;
                portEXIT_CRITICAL(&s_state_mux);
                s_rev = new_rev;
                s_generation++;
            }
        }
    }
    if (err == ESP_OK && set_limit_h != 0u && s_limit_listener != NULL) s_limit_listener(set_limit_h); /* inside the save lock: two changes at once leave the executor's copy (a byte store) at the value stored last */
    cfg_save_lock_give(&s_save);
    return err;
}

esp_err_t cooling_cfg_set_safe_open_dc(int16_t dc)
{
    if (dc < COOLING_SAFE_OPEN_MIN_DC || dc > COOLING_SAFE_OPEN_MAX_DC) return ESP_ERR_INVALID_ARG;
    if (!s_started) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = commit_change(dc, NULL, 0u);
    if (err == ESP_OK) ESP_LOGW(TAG, "safe opening temperature saved: %d tenths of a degree C", (int)dc);
    return err;
}

bool cooling_cfg_parse_safe_open_c(const char *text, int16_t *out_dc)
{
    if (text == NULL || *text == '\0') return false;
    char *end = NULL;
    const float v = strtof(text, &end);
    if (end == text || *end != '\0' || !isfinite(v) || v < (float)COOLING_SAFE_OPEN_MIN_DC / 10.0f - 0.05f ||
        v > (float)COOLING_SAFE_OPEN_MAX_DC / 10.0f + 0.05f) {
        return false;
    }
    int dc = (int)lroundf(v * 10.0f);
    if (dc < COOLING_SAFE_OPEN_MIN_DC) dc = COOLING_SAFE_OPEN_MIN_DC;
    if (dc > COOLING_SAFE_OPEN_MAX_DC) dc = COOLING_SAFE_OPEN_MAX_DC;
    *out_dc = (int16_t)dc;
    return true;
}

uint32_t cooling_cfg_generation(void)
{
    return s_generation;
}

bool cooling_cfg_get_model(cooling_model_t *out)
{
    if (!s_started) return false;
    cooling_cfg_state_t copy;
    portENTER_CRITICAL(&s_state_mux);
    copy = s_state;
    portEXIT_CRITICAL(&s_state_mux);
    if (!copy.have_model) return false;
    *out = copy.model;
    return true;
}

esp_err_t cooling_cfg_set_model(const cooling_model_t *m)
{
    if (!cooling_model_valid(m)) return ESP_ERR_INVALID_ARG;
    if (!s_started) return ESP_ERR_INVALID_STATE;
    return commit_change(0, m, 0u);
}

uint8_t cooling_cfg_firing_limit_h(void)
{
    const uint8_t h = s_started ? s_state.limit_h : 0u; /* one aligned byte read: never torn */
    return h != 0u ? h : (uint8_t)RUN_LIMIT_DEFAULT_H;
}

esp_err_t cooling_cfg_set_firing_limit_h(uint8_t h)
{
    if (!run_limit_valid_h(h)) return ESP_ERR_INVALID_ARG;
    if (!s_started) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = commit_change(0, NULL, h);
    if (err == ESP_OK) ESP_LOGW(TAG, "longest firing saved: %u h", (unsigned)h);
    return err;
}

void cooling_cfg_set_limit_listener(void (*fn)(uint8_t h))
{
    s_limit_listener = fn;
}

bool cooling_cfg_parse_firing_limit_h(const char *text, uint8_t *out_h)
{
    if (text == NULL || *text == '\0') return false;
    char *end = NULL;
    const long v = strtol(text, &end, 10);
    if (end == text || *end != '\0' || !run_limit_valid_h((uint32_t)v) || v < 0) return false;
    *out_h = (uint8_t)v;
    return true;
}

void cooling_cfg_reset_for_test(void)
{
    memset(&s_state, 0, sizeof(s_state));
    s_started = false;
    s_limit_listener = NULL;
    s_rev = 0;
    s_generation = 0;
}
