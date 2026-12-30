// tc_suspect_store -- see tc_suspect_store.h. Same shape as witness_offsets_store.c (RAM truth, pure validator,
// cfg_save_lock_t, pref_cfg_fs_commit), minus the learned-value logic.
#include "tc_suspect_store.h"

#include <stdio.h>
#include <string.h>

#include "cfg_fs.h"
#include "cfg_save_lock.h"
#include "esp_log.h"
#include "pref_cfg_fs.h"
#include "witness_offsets_store.h" /* zones_config_witness_meaning() */

static const char *TAG = "tc_suspect";

/* tools/check_kiln_scope_cfg_mirrors.ps1: cfg-only, owned by the kiln-scope reset. */
#define TC_SUSPECT_CFG_ONLY_PARTITION "kiln_nvs"

_Static_assert(sizeof(tc_suspect_blob_t) <= PREF_CFG_FS_MAX_ITEM, "tc suspect blob must fit pref_cfg_fs");

static bool s_started;
static bool s_dirty;
static uint32_t s_gen;
static bool s_file_bad;
/* Bytes of the unusable file seen at load (see witness_offsets_store.c): the .bad copy needs no cfg_fs_read on the executor's run-end path. */
static uint8_t s_bad_raw[4 + sizeof(tc_suspect_blob_t) + 32];
static size_t s_bad_len;
static tc_suspect_zone_t s_zone[TC_SUSPECT_MAX_ZONES];
static uint32_t s_cur_meaning[TC_SUSPECT_MAX_ZONES];
static uint8_t s_pend_block, s_pend_warn; /* executor-noted, not yet persisted */
static uint32_t s_pend_meaning[TC_SUSPECT_MAX_ZONES]; /* the stamp each pending mark was noted under (0 = not known then) */
static uint32_t s_rev;
static uint8_t s_gone_mask; /* zones the zones config no longer enables (thermo_count lowered): their latch is cleared */
static portMUX_TYPE s_mux;
static cfg_save_lock_t s_save;
static volatile int s_lock_state; /* 0 = uninitialised, 1 = initialising, 2 = ready (WP8b L1: tc_suspect_store_init() runs from nvs_load before any task can reach the store) */
static void lock_init_once(void)
{
    if (s_lock_state != 2) {
        /* Reached only if nobody called the store's init yet: witness_offsets_store_init() runs from nvs_load on the boot task
         * before any other task can reach the store (WP8b L1), so this fallback is single-threaded in production. */
        static const portMUX_TYPE k_mux = portMUX_INITIALIZER_UNLOCKED;
        static const cfg_save_lock_t k_init = CFG_SAVE_LOCK_INIT;
        s_mux = k_mux;
        s_save = k_init;
        s_lock_state = 2;
    }
}

static bool live_meaning(uint8_t zone, uint32_t *out)
{
    uint32_t m = 0;
    if (!zones_config_witness_meaning(zone, &m) || m == 0u) return false;
    *out = m;
    return true;
}

static void mark_dirty_locked(void)
{
    s_dirty = true;
    s_gen++;
}

bool tc_suspect_blob_validate(const void *bytes, size_t len)
{
    if (bytes == NULL || len != sizeof(tc_suspect_blob_t)) return false;
    tc_suspect_blob_t b;
    memcpy(&b, bytes, sizeof(b));
    if (b.version != TC_SUSPECT_VERSION || b.zone_count != TC_SUSPECT_MAX_ZONES) return false;
    if (b.reserved[0] != 0u || b.reserved[1] != 0u) return false;
    for (size_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        const tc_suspect_zone_t *e = &b.zone[z];
        if (e->pad[0] != 0u || e->pad[1] != 0u || e->pad[2] != 0u) return false;
        if (e->state > TC_SUSPECT_BLOCK) return false;
        if ((e->state == TC_SUSPECT_NONE) != (e->meaning == 0u)) return false;
    }
    return true;
}

static esp_err_t persist_locked(void)
{
    if (!s_started || cfg_save_lock_reset_refused()) return ESP_ERR_INVALID_STATE;
    if (s_file_bad) { /* WP8b M-b: keep one copy of the unusable file before the explicit write replaces it */
        if (s_bad_len > 0) {
            if (cfg_fs_write_atomic(TC_SUSPECT_BAD_FILE_PATH, s_bad_raw, s_bad_len) != ESP_OK)
                ESP_LOGW(TAG, "could not keep a copy of the unusable file as %s", TC_SUSPECT_BAD_FILE_PATH);
        }
    }
    tc_suspect_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.version = TC_SUSPECT_VERSION;
    blob.zone_count = TC_SUSPECT_MAX_ZONES;
    uint32_t gen;
    portENTER_CRITICAL(&s_mux);
    memcpy(blob.zone, s_zone, sizeof(s_zone));
    gen = s_gen;
    portEXIT_CRITICAL(&s_mux);
    uint32_t new_rev = s_rev + 1;
    esp_err_t err = pref_cfg_fs_commit(TC_SUSPECT_FILE_PATH, &blob, sizeof(blob), new_rev, "tc suspect");
    if (err == ESP_OK) {
        s_rev = new_rev;
        s_file_bad = false;
        portENTER_CRITICAL(&s_mux);
        if (s_gen == gen) s_dirty = false;
        portEXIT_CRITICAL(&s_mux);
    } else {
        ESP_LOGE(TAG, "thermocouple-suspect latch NOT saved: %s -- RAM value kept", esp_err_to_name(err));
    }
    return err;
}

static esp_err_t load_locked(void)
{
    if (s_started) return ESP_OK;
    if (!cfg_fs_is_available()) return ESP_ERR_INVALID_STATE;
    tc_suspect_blob_t blob;
    uint32_t rev = 0;
    bool valid = false;
    esp_err_t err = ESP_OK;
    uint8_t fbuf[4 + sizeof(tc_suspect_blob_t) + 32];
    size_t flen = 0;
    esp_err_t ferr = cfg_fs_read(TC_SUSPECT_FILE_PATH, fbuf, sizeof(fbuf), &flen);
    if (ferr != ESP_ERR_NOT_FOUND && ferr != ESP_OK && ferr != ESP_ERR_INVALID_SIZE) {
        ESP_LOGW(TAG, "suspect file read failed (%s): retrying later", esp_err_to_name(ferr));
        return ESP_ERR_INVALID_STATE;
    }
    if (ferr != ESP_ERR_NOT_FOUND &&
        (ferr != ESP_OK || flen != 4 + sizeof(blob) || !tc_suspect_blob_validate(fbuf + 4, sizeof(blob)))) {
        /* WP8b M-b: unparseable / invalid / newer-version content: no latch this boot, the file is left UNTOUCHED (never marked
         * dirty here); the next explicit write copies it to tc_suspect.bad and replaces it. A read/open error never gets here
         * (it stays unstarted above). */
        ESP_LOGE(TAG, "suspect file %s exists but is unusable (%s, %u bytes) -- treated as empty; kept until an explicit write", TC_SUSPECT_FILE_PATH,
                 esp_err_to_name(ferr), (unsigned)flen);
        s_file_bad = true;
        s_bad_len = (ferr == ESP_OK && flen > 0 && flen <= sizeof(s_bad_raw)) ? flen : 0;
        if (s_bad_len > 0) memcpy(s_bad_raw, fbuf, s_bad_len);
    } else if (ferr == ESP_OK) {
        memcpy(&blob, fbuf + 4, sizeof(blob));
        memcpy(&rev, fbuf, sizeof(rev));
        valid = true;
    }
    portENTER_CRITICAL(&s_mux);
    if (valid) memcpy(s_zone, blob.zone, sizeof(s_zone));
    else memset(s_zone, 0, sizeof(s_zone));
    s_started = true;
    portEXIT_CRITICAL(&s_mux);
    s_rev = rev;
    return err;
}

static void reconcile_ram(size_t count)
{
    uint32_t cleared = 0;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        if (s_zone[z].state != TC_SUSPECT_NONE &&
            ((s_cur_meaning[z] != 0u && s_zone[z].meaning != s_cur_meaning[z]) || (s_gone_mask & (1u << z)))) {
            memset(&s_zone[z], 0, sizeof(s_zone[z]));
            cleared |= 1u << z;
            mark_dirty_locked();
        }
    }
    portEXIT_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++)
        if (cleared & (1u << z))
            ESP_LOGW(TAG, "z%u: suspect-thermocouple latch cleared (thermocouple, type, calibration or lag changed, or zone disabled)", (unsigned)(z + 1));
}

/* Applies the pending run-end marks with the live stamps. Caller holds s_save and has s_started. A zone whose stamp is
 * unknown stays pending. A BLOCK is never downgraded by a later WARN. */
static void apply_pending_locked(void)
{
    uint8_t pb, pw;
    portENTER_CRITICAL(&s_mux);
    pb = s_pend_block;
    pw = s_pend_warn;
    portEXIT_CRITICAL(&s_mux);
    for (uint8_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        const uint8_t bit = (uint8_t)(1u << z);
        if (!((pb | pw) & bit)) continue;
        if (s_gone_mask & bit) { /* disabled zone: nothing to mark */
            portENTER_CRITICAL(&s_mux);
            s_pend_block = (uint8_t)(s_pend_block & ~bit);
            s_pend_warn = (uint8_t)(s_pend_warn & ~bit);
            s_pend_meaning[z] = 0u;
            portEXIT_CRITICAL(&s_mux);
            continue;
        }
        uint32_t live;
        if (!live_meaning(z, &live)) continue;
        if (s_pend_meaning[z] != 0u && s_pend_meaning[z] != live) { /* the thermocouple changed since the mark: it is about the old one */
            portENTER_CRITICAL(&s_mux);
            s_pend_block = (uint8_t)(s_pend_block & ~bit);
            s_pend_warn = (uint8_t)(s_pend_warn & ~bit);
            s_pend_meaning[z] = 0u;
            portEXIT_CRITICAL(&s_mux);
            continue;
        }
        const uint8_t want = (pb & bit) ? TC_SUSPECT_BLOCK : TC_SUSPECT_WARN;
        portENTER_CRITICAL(&s_mux);
        if (s_zone[z].state < want || s_zone[z].meaning != live) {
            s_zone[z].state = (s_zone[z].meaning == live && s_zone[z].state > want) ? s_zone[z].state : want;
            s_zone[z].meaning = live;
            mark_dirty_locked();
        }
        s_pend_block = (uint8_t)(s_pend_block & ~bit);
        s_pend_warn = (uint8_t)(s_pend_warn & ~bit);
        s_pend_meaning[z] = 0u;
        portEXIT_CRITICAL(&s_mux);
    }
}

void tc_suspect_store_init(void)
{
    lock_init_once();
}

esp_err_t tc_suspect_store_start(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (s_started) reconcile_ram(TC_SUSPECT_MAX_ZONES);
    cfg_save_lock_give(&s_save);
    return err;
}

uint8_t tc_suspect_get(uint8_t zone)
{
    if (zone >= TC_SUSPECT_MAX_ZONES) return TC_SUSPECT_NONE;
    lock_init_once();
    tc_suspect_zone_t z;
    bool started;
    uint8_t pend;
    portENTER_CRITICAL(&s_mux);
    started = s_started;
    z = s_zone[zone];
    pend = (s_pend_block & (1u << zone)) ? TC_SUSPECT_BLOCK : ((s_pend_warn & (1u << zone)) ? TC_SUSPECT_WARN : 0u);
    portEXIT_CRITICAL(&s_mux);
    uint8_t st = TC_SUSPECT_NONE;
    uint32_t live = 0;
    /* WP8b H1: an UNKNOWN live stamp (J7 Pico values not fetched yet, no TC) holds the latch (fail closed: a BLOCK must not
     * stop refusing a start because the stamp is momentarily unknown); only a KNOWN, different stamp releases it. */
    if (started && z.state != TC_SUSPECT_NONE && (!live_meaning(zone, &live) || z.meaning == live)) st = z.state;
    return pend > st ? pend : st;
}

void tc_suspect_note_run_end(uint8_t block_mask, uint8_t warn_mask)
{
    lock_init_once();
    portENTER_CRITICAL(&s_mux);
    const uint8_t all = (uint8_t)((1u << TC_SUSPECT_MAX_ZONES) - 1u);
    for (uint8_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) /* stamp: the thermocouple the cones were read against (0 = not known yet) */
        if (((block_mask | warn_mask) & all) & (1u << z)) s_pend_meaning[z] = s_cur_meaning[z];
    s_pend_block = (uint8_t)(s_pend_block | (block_mask & all));
    s_pend_warn = (uint8_t)(s_pend_warn | (warn_mask & all));
    portEXIT_CRITICAL(&s_mux);
}

esp_err_t tc_suspect_flush(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (s_started) {
        reconcile_ram(TC_SUSPECT_MAX_ZONES);
        apply_pending_locked();
        bool d;
        portENTER_CRITICAL(&s_mux);
        d = s_dirty;
        portEXIT_CRITICAL(&s_mux);
        err = d ? persist_locked() : ESP_OK;
    }
    cfg_save_lock_give(&s_save);
    return err;
}

esp_err_t tc_suspect_clear(uint8_t zone)
{
    if (zone >= TC_SUSPECT_MAX_ZONES) return ESP_ERR_INVALID_ARG;
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (!s_started) {
        cfg_save_lock_give(&s_save);
        return err;
    }
    err = ESP_OK;
    bool dirty;
    portENTER_CRITICAL(&s_mux);
    s_pend_block = (uint8_t)(s_pend_block & ~(1u << zone));
    s_pend_warn = (uint8_t)(s_pend_warn & ~(1u << zone));
    s_pend_meaning[zone] = 0u;
    if (s_zone[zone].state != TC_SUSPECT_NONE) {
        memset(&s_zone[zone], 0, sizeof(s_zone[zone]));
        mark_dirty_locked();
    }
    dirty = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    if (dirty) err = persist_locked();
    cfg_save_lock_give(&s_save);
    return err;
}

esp_err_t tc_suspect_zones_changed(const uint32_t *meaning, size_t count, uint8_t gone_mask)
{
    if (meaning == NULL) return ESP_ERR_INVALID_ARG;
    if (count > TC_SUSPECT_MAX_ZONES) count = TC_SUSPECT_MAX_ZONES;
    lock_init_once();
    bool started;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        s_cur_meaning[z] = meaning[z];
        const uint8_t bit = (uint8_t)(1u << z);
        /* a changed stamp voids a pending mark noted under the old one; a disabled zone loses every mark */
        if ((s_pend_meaning[z] != 0u && meaning[z] != 0u && s_pend_meaning[z] != meaning[z]) || (gone_mask & bit)) {
            s_pend_block = (uint8_t)(s_pend_block & ~bit);
            s_pend_warn = (uint8_t)(s_pend_warn & ~bit);
            s_pend_meaning[z] = 0u;
        }
    }
    s_gone_mask = gone_mask; /* reconcile_ram clears a disabled zone's latch (now, or once the file is read) */
    started = s_started;
    portEXIT_CRITICAL(&s_mux);
    if (started) reconcile_ram(count);
    return ESP_OK;
}

bool tc_suspect_pending_block(uint8_t consider_mask, char *msg, size_t cap)
{
    lock_init_once();
    uint8_t pb;
    portENTER_CRITICAL(&s_mux);
    pb = (uint8_t)(s_pend_block & consider_mask);
    portEXIT_CRITICAL(&s_mux);
    for (uint8_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        if (pb & (1u << z)) {
            if (msg != NULL && cap > 0)
                snprintf(msg, cap, "zone %u thermocouple read far high on the last firing's cones: check or replace it, then mark it checked "
                                   "on the zones page (/settings/zones), or disable it", (unsigned)(z + 1));
            return true;
        }
    }
    return false;
}

bool tc_suspect_start_refusal(uint8_t consider_mask, char *msg, size_t cap)
{
    for (uint8_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        if (!(consider_mask & (1u << z))) continue;
        if (tc_suspect_get(z) == TC_SUSPECT_BLOCK) {
            if (msg != NULL && cap > 0)
                snprintf(msg, cap,
                         "zone %u thermocouple read far high on the last firing's cones: check or replace it, then mark it checked "
                         "on the zones page (/settings/zones), or disable it",
                         (unsigned)(z + 1));
            return true;
        }
    }
    return false;
}

bool tc_suspect_dirty(void)
{
    lock_init_once();
    bool d;
    portENTER_CRITICAL(&s_mux);
    d = s_dirty || s_pend_block || s_pend_warn;
    portEXIT_CRITICAL(&s_mux);
    return d;
}

bool tc_suspect_ready(void)
{
    lock_init_once();
    bool r;
    portENTER_CRITICAL(&s_mux);
    r = s_started;
    portEXIT_CRITICAL(&s_mux);
    return r;
}

bool tc_suspect_can_persist(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    (void)load_locked();
    bool ok = s_started && cfg_fs_is_available() && !cfg_save_lock_reset_refused();
    cfg_save_lock_give(&s_save);
    return ok;
}

esp_err_t tc_suspect_erase_for_reset(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = cfg_fs_delete(TC_SUSPECT_FILE_PATH);
    (void)cfg_fs_delete(TC_SUSPECT_BAD_FILE_PATH);
    portENTER_CRITICAL(&s_mux);
    memset(s_zone, 0, sizeof(s_zone));
    s_pend_block = s_pend_warn = 0;
    memset(s_pend_meaning, 0, sizeof(s_pend_meaning));
    s_dirty = false;
    s_file_bad = false;
    s_started = false; /* the next flush / clear / start re-reads the (now absent) file */
    portEXIT_CRITICAL(&s_mux);
    cfg_save_lock_give(&s_save);
    return err;
}

size_t tc_suspect_snapshot(uint8_t state_out[TC_SUSPECT_MAX_ZONES], uint32_t meaning_out[TC_SUSPECT_MAX_ZONES])
{
    lock_init_once();
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        state_out[z] = s_zone[z].state;
        meaning_out[z] = s_zone[z].state != TC_SUSPECT_NONE ? s_zone[z].meaning : 0u;
    }
    portEXIT_CRITICAL(&s_mux);
    return TC_SUSPECT_MAX_ZONES;
}

esp_err_t tc_suspect_import(const uint8_t state[TC_SUSPECT_MAX_ZONES], const uint32_t backup_meaning[TC_SUSPECT_MAX_ZONES],
                            uint32_t *cleared_mask)
{
    if (cleared_mask != NULL) *cleared_mask = 0;
    for (size_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++)
        if (state[z] > TC_SUSPECT_BLOCK) return ESP_ERR_INVALID_ARG;
    lock_init_once();
    uint32_t live[TC_SUSPECT_MAX_ZONES] = { 0 };
    bool keep[TC_SUSPECT_MAX_ZONES] = { false };
    bool skip[TC_SUSPECT_MAX_ZONES] = { false };
    uint32_t cleared = 0;
    for (size_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        if (state[z] == TC_SUSPECT_NONE) continue;
        if (!live_meaning((uint8_t)z, &live[z])) { /* WP8b LOW-4: unknown stamp: skip this zone, keep the rest */
            skip[z] = true;
            cleared |= 1u << z;
            continue;
        }
        keep[z] = backup_meaning != NULL && backup_meaning[z] == live[z];
        if (!keep[z]) cleared |= 1u << z;
    }
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (!s_started) {
        cfg_save_lock_give(&s_save);
        return err;
    }
    err = ESP_OK;
    bool dirty;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < TC_SUSPECT_MAX_ZONES; z++) {
        tc_suspect_zone_t nz;
        memset(&nz, 0, sizeof(nz));
        if (keep[z]) {
            nz.state = state[z];
            nz.meaning = live[z];
        }
        /* P1: a restore never replaces a current latch with a weaker state (or NONE): keep the stricter state per zone. A
         * pending run-end mark is kept too (it is not a backup's to wipe). */
        if (skip[z] || s_zone[z].state > nz.state) continue;
        if (memcmp(&nz, &s_zone[z], sizeof(nz)) != 0) {
            s_zone[z] = nz;
            mark_dirty_locked();
        }
    }
    dirty = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    if (dirty) err = persist_locked();
    cfg_save_lock_give(&s_save);
    if (cleared_mask != NULL) *cleared_mask = cleared;
    return err;
}

void tc_suspect_reset_for_test(void)
{
    lock_init_once();
    s_started = false;
    s_dirty = false;
    s_gen = 0;
    s_lock_state = 0;
    s_file_bad = false;
    s_rev = 0;
    s_pend_block = s_pend_warn = 0;
    s_gone_mask = 0;
    memset(s_pend_meaning, 0, sizeof(s_pend_meaning));
    memset(s_zone, 0, sizeof(s_zone));
    memset(s_cur_meaning, 0, sizeof(s_cur_meaning));
}
