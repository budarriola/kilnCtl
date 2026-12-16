// witness_offsets_store -- see witness_offsets_store.h. Modelled on ct_verify_store.c (cfg file only,
// pref_cfg_fs rev-prefixed record, pure validator) with the save serialised by a cfg_save_lock_t.
#include "witness_offsets_store.h"

#include <math.h>
#include <string.h>

#include "cfg_fs.h"
#include "cfg_save_lock.h"
#include "esp_log.h"
#include "pref_cfg_fs.h"
#include "witness_cone.h" /* WITNESS_DT_HARD_C */

static const char *TAG = "witness_offsets";

/* Cfg-only store (no NVS twin). Names the NVS partition whose factory reset owns the file, for
 * tools/check_kiln_scope_cfg_mirrors.ps1 (kKilnScopeFiles in kiln_scope_cfg_files.c). */
#define WITNESS_OFFSETS_CFG_ONLY_PARTITION "kiln_nvs"

_Static_assert(WITNESS_OFFSETS_HARD_C == WITNESS_DT_HARD_C, "learned-offset hard limit must match witness_cone.h");
_Static_assert(sizeof(witness_offsets_blob_t) <= PREF_CFG_FS_MAX_ITEM, "witness offsets blob must fit pref_cfg_fs");

/* RAM truth. Zero-initialised statics only (the .dram0.data budget is tight). `s_mux` protects the table and
 * the stamps for short copies; `s_save` serialises persist (rev read .. commit .. rev publish). */
static bool s_started;
static bool s_dirty; /* RAM table differs from the file: a clear/adoption not yet persisted */
static bool s_file_bad; /* an unusable file exists: never overwrite it (may be a newer build's) */
static witness_offsets_zone_t s_zone[WITNESS_OFFSETS_MAX_ZONES];
static uint32_t s_cur_meaning[WITNESS_OFFSETS_MAX_ZONES]; /* 0 = no stamp reported yet */
static uint32_t s_rev;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
/* Zero-initialised (.bss, not .data: CFG_SAVE_LOCK_INIT carries a non-zero spinlock value); set up from the
 * const initialiser on first use. The first use is the zones load hook at boot, before any other task writes. */
static cfg_save_lock_t s_save;
static bool s_lock_ready;
static void lock_init_once(void)
{
    if (!s_lock_ready) {
        static const cfg_save_lock_t k_init = CFG_SAVE_LOCK_INIT;
        s_save = k_init;
        s_lock_ready = true;
    }
}

bool witness_offsets_values_ok(float l, int n)
{
    if (!isfinite(l) || fabsf(l) > WITNESS_OFFSETS_HARD_C) {
        return false;
    }
    if (n < 0 || n > WITNESS_OFFSETS_MAX_N) {
        return false;
    }
    return n > 0 || l == 0.0f;
}

bool witness_offsets_blob_validate(const void *bytes, size_t len)
{
    if (bytes == NULL || len != sizeof(witness_offsets_blob_t)) {
        return false;
    }
    witness_offsets_blob_t b;
    memcpy(&b, bytes, sizeof(b));
    if (b.version != WITNESS_OFFSETS_VERSION || b.zone_count != WITNESS_OFFSETS_MAX_ZONES) {
        return false;
    }
    if (b.reserved[0] != 0u || b.reserved[1] != 0u) {
        return false;
    }
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        if (b.zone[z].reserved != 0u || !witness_offsets_values_ok(b.zone[z].l, (int)b.zone[z].n)) {
            return false;
        }
    }
    return true;
}

uint32_t witness_offsets_meaning_hash(uint8_t thermo_mask, uint8_t tc_type, float cal_offset_c, uint16_t tau_s)
{
    uint32_t bits;
    if (cal_offset_c != cal_offset_c) {
        bits = 0x7FC00000u;
    } else if (cal_offset_c == 0.0f) {
        bits = 0u;
    } else {
        memcpy(&bits, &cal_offset_c, sizeof(bits));
    }
    const uint8_t b[8] = { thermo_mask,
                           tc_type,
                           (uint8_t)(tau_s & 0xFFu),
                           (uint8_t)(tau_s >> 8),
                           (uint8_t)(bits & 0xFFu),
                           (uint8_t)((bits >> 8) & 0xFFu),
                           (uint8_t)((bits >> 16) & 0xFFu),
                           (uint8_t)((bits >> 24) & 0xFFu) };
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(b); i++) {
        h ^= b[i];
        h *= 16777619u;
    }
    return h == 0u ? 1u : h;
}

/* Copies the RAM table into a blob. */
static void blob_from_ram(witness_offsets_blob_t *out)
{
    memset(out, 0, sizeof(*out));
    out->version = WITNESS_OFFSETS_VERSION;
    out->zone_count = WITNESS_OFFSETS_MAX_ZONES;
    portENTER_CRITICAL(&s_mux);
    memcpy(out->zone, s_zone, sizeof(s_zone));
    portEXIT_CRITICAL(&s_mux);
}

/* Caller holds s_save. RAM is already updated; this only persists. */
static esp_err_t persist_locked(void)
{
    if (cfg_save_lock_reset_refused() || s_file_bad) { /* factory reset in flight, or file left for inspection */
        return ESP_ERR_INVALID_STATE;
    }
    witness_offsets_blob_t blob;
    blob_from_ram(&blob);
    uint32_t new_rev = s_rev + 1;
    esp_err_t err = pref_cfg_fs_commit(WITNESS_OFFSETS_FILE_PATH, &blob, sizeof(blob), new_rev, "witness offsets");
    if (err == ESP_OK) {
        s_rev = new_rev;
        s_dirty = false;
    } else {
        ESP_LOGE(TAG, "learned offsets NOT saved: %s -- RAM value kept for this firing", esp_err_to_name(err));
    }
    return err;
}

/* Caller holds s_save, or is the single boot task. The ONLY place the file is read. */
static esp_err_t load_locked(void)
{
    if (s_started) {
        return ESP_OK;
    }
    witness_offsets_blob_t blob;
    uint32_t rev = 0;
    bool valid = false;
    esp_err_t err = ESP_OK;
    if (cfg_fs_is_available()) {
        uint8_t fbuf[4 + sizeof(witness_offsets_blob_t) + 64];
        size_t flen = 0;
        esp_err_t ferr = cfg_fs_read(WITNESS_OFFSETS_FILE_PATH, fbuf, sizeof(fbuf), &flen);
        if (ferr != ESP_ERR_NOT_FOUND &&
            (ferr != ESP_OK || flen != 4 + sizeof(blob) || !witness_offsets_blob_validate(fbuf + 4, sizeof(blob)))) {
            ESP_LOGE(TAG, "learned-offset file %s exists but is unusable (read=%s, %u bytes) -- no offsets this boot",
                     WITNESS_OFFSETS_FILE_PATH, esp_err_to_name(ferr), (unsigned)flen);
            err = ESP_ERR_INVALID_RESPONSE;
            s_file_bad = true;
        } else if (ferr == ESP_OK) {
            memcpy(&blob, fbuf + 4, sizeof(blob));
            memcpy(&rev, fbuf, sizeof(rev));
            valid = true;
        }
    }
    portENTER_CRITICAL(&s_mux);
    if (valid) {
        memcpy(s_zone, blob.zone, sizeof(s_zone));
    } else {
        memset(s_zone, 0, sizeof(s_zone));
    }
    portEXIT_CRITICAL(&s_mux);
    s_rev = rev;
    s_started = true;
    return err;
}

/* RAM only: no file I/O, no save lock (s_mux only). Compares the recorded stamps with the table: a learned zone
 * whose stamp differs is cleared in RAM and the table marked dirty (persisted by witness_offsets_flush()); a zone
 * stamped 0 (set/import before the first stamp was known) adopts the live stamp. */
static void reconcile_ram(size_t count)
{
    uint32_t cleared = 0;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        if (s_cur_meaning[z] != 0u && s_zone[z].n > 0 && s_zone[z].meaning != s_cur_meaning[z]) {
            if (s_zone[z].meaning == 0u) {
                s_zone[z].meaning = s_cur_meaning[z];
            } else {
                memset(&s_zone[z], 0, sizeof(s_zone[z]));
                cleared |= 1u << z;
            }
            s_dirty = true;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        if (cleared & (1u << z)) {
            ESP_LOGW(TAG, "z%u cal: learned offset cleared (thermocouple, type, calibration or lag changed)",
                     (unsigned)(z + 1));
        }
    }
}

esp_err_t witness_offsets_store_start(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    reconcile_ram(WITNESS_OFFSETS_MAX_ZONES); /* stamps reported before the load */
    cfg_save_lock_give(&s_save);
    return err;
}

bool witness_offsets_get(uint8_t zone, float *l, int *n)
{
    if (zone >= WITNESS_OFFSETS_MAX_ZONES || !s_started) { /* never loads: callable from the executor */
        return false;
    }
    witness_offsets_zone_t z;
    uint32_t cur;
    portENTER_CRITICAL(&s_mux);
    z = s_zone[zone];
    cur = s_cur_meaning[zone];
    portEXIT_CRITICAL(&s_mux);
    if (z.n == 0 || (cur != 0u && z.meaning != cur)) {
        return false;
    }
    if (l != NULL) {
        *l = z.l;
    }
    if (n != NULL) {
        *n = (int)z.n;
    }
    return true;
}

esp_err_t witness_offsets_set(uint8_t zone, float l, int n)
{
    if (zone >= WITNESS_OFFSETS_MAX_ZONES || !witness_offsets_values_ok(l, n)) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_init_once();
    cfg_save_lock_take(&s_save);
    (void)load_locked();
    esp_err_t err = ESP_OK;
    bool changed;
    portENTER_CRITICAL(&s_mux);
    witness_offsets_zone_t nz = { .l = l, .meaning = n > 0 ? s_cur_meaning[zone] : 0u, .n = (uint16_t)n, .reserved = 0u };
    changed = memcmp(&nz, &s_zone[zone], sizeof(nz)) != 0;
    if (changed) {
        s_zone[zone] = nz;
        s_dirty = true;
    }
    portEXIT_CRITICAL(&s_mux);
    if (s_dirty) {
        err = persist_locked();
    }
    cfg_save_lock_give(&s_save);
    return err;
}

esp_err_t witness_offsets_zones_changed(const uint32_t *meaning, size_t count)
{
    if (meaning == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (count > WITNESS_OFFSETS_MAX_ZONES) {
        count = WITNESS_OFFSETS_MAX_ZONES;
    }
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        s_cur_meaning[z] = meaning[z];
    }
    portEXIT_CRITICAL(&s_mux);
    if (s_started) {
        reconcile_ram(count);
    }
    return ESP_OK;
}

esp_err_t witness_offsets_flush(void)
{
    if (!s_dirty) {
        return ESP_OK;
    }
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = s_dirty ? persist_locked() : ESP_OK;
    cfg_save_lock_give(&s_save);
    return err;
}

bool witness_offsets_dirty(void)
{
    return s_dirty;
}

size_t witness_offsets_snapshot(float l_out[WITNESS_OFFSETS_MAX_ZONES], int n_out[WITNESS_OFFSETS_MAX_ZONES])
{
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        l_out[z] = s_zone[z].n > 0 ? s_zone[z].l : 0.0f;
        n_out[z] = (int)s_zone[z].n;
    }
    portEXIT_CRITICAL(&s_mux);
    return WITNESS_OFFSETS_MAX_ZONES;
}

esp_err_t witness_offsets_import(const float l[WITNESS_OFFSETS_MAX_ZONES], const int n[WITNESS_OFFSETS_MAX_ZONES])
{
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        if (!witness_offsets_values_ok(l[z], n[z])) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    lock_init_once();
    cfg_save_lock_take(&s_save);
    (void)load_locked();
    bool changed = false;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        witness_offsets_zone_t nz = { .l = n[z] > 0 ? l[z] : 0.0f,
                                      .meaning = n[z] > 0 ? s_cur_meaning[z] : 0u,
                                      .n = (uint16_t)n[z],
                                      .reserved = 0u };
        if (memcmp(&nz, &s_zone[z], sizeof(nz)) != 0) {
            s_zone[z] = nz;
            s_dirty = true;
            changed = true;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    (void)changed;
    esp_err_t err = s_dirty ? persist_locked() : ESP_OK;
    cfg_save_lock_give(&s_save);
    return err;
}

void witness_offsets_reset_for_test(void)
{
    s_started = false;
    s_dirty = false;
    s_lock_ready = false;
    s_file_bad = false;
    s_rev = 0;
    memset(s_zone, 0, sizeof(s_zone));
    memset(s_cur_meaning, 0, sizeof(s_cur_meaning));
}
