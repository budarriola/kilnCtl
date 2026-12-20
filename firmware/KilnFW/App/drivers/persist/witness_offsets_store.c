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
static bool s_started; /* the file was really read (or confirmed absent on a mounted cfg_fs); under s_mux */
static bool s_dirty; /* RAM table differs from the file: a clear/set not yet persisted; under s_mux */
static uint32_t s_gen; /* bumped under s_mux every time s_dirty is set: a persist clears dirty only if unchanged */
static bool s_file_bad; /* an unusable file existed: treated as empty, overwritten by the next write (WP8b M2) */
/* Bytes of the unusable file seen at load, kept so persist_locked can write the .bad copy without re-reading the file (the run-end path
 * on the executor stack must not gain a cfg_fs_read frame). s_bad_len 0 = nothing to copy (too big, or not read). */
static uint8_t s_bad_raw[4 + sizeof(witness_offsets_blob_t) + 64];
static size_t s_bad_len;
static bool s_clear_all_pending; /* clear_all ran before the file was read: applied (and marked dirty) by load_locked */
static uint8_t s_gone_mask; /* zones the zones config no longer enables (thermo_count lowered): their offset is cleared */
static witness_offsets_zone_t s_zone[WITNESS_OFFSETS_MAX_ZONES];
static uint32_t s_cur_meaning[WITNESS_OFFSETS_MAX_ZONES]; /* 0 = no stamp reported yet */
static uint32_t s_rev;
/* Both locks are zero-initialised (.bss, not .data: portMUX_INITIALIZER_UNLOCKED and CFG_SAVE_LOCK_INIT carry a
 * non-zero spinlock value) and set up from the const initialisers by lock_init_once(), which EVERY public entry
 * calls first. WP8b L1: witness_offsets_store_init() is called UNCONDITIONALLY from nvs_load (zones_config_store.c) before
 * the trustworthy branch, on the boot task before any other task can reach the store, so the lazy path below never runs
 * concurrently in production; the flag (set only after both locks are built) just keeps it idempotent. */
static portMUX_TYPE s_mux;
static cfg_save_lock_t s_save;
static volatile int s_lock_state; /* 0 = uninitialised, 2 = ready */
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

void witness_offsets_store_init(void)
{
    lock_init_once();
}

/* WP8b M3: a failed write queues a flush retry on the flash worker (registered by zones_config_store.c nvs_load; NULL in
 * host tests that do not care). Never called under s_save. */
static void (*volatile s_flush_requester)(void);
void witness_offsets_set_flush_requester(void (*fn)(void))
{
    s_flush_requester = fn;
}
static void request_flush_retry(void)
{
    void (*fn)(void) = s_flush_requester;
    if (fn != NULL) {
        fn();
    }
}

/* The live meaning stamp of a zone from the zones config in RAM (zones_config_witness_meaning()); false when
 * unknown (no such zone or stamp 0). */
static bool live_meaning(uint8_t zone, uint32_t *out)
{
    uint32_t m = 0;
    if (!zones_config_witness_offsets_meaning(zone, &m) || m == 0u) {
        return false;
    }
    *out = m;
    return true;
}

/* s_dirty = true with the generation bump. Caller holds s_mux. */
static void mark_dirty_locked(void)
{
    s_dirty = true;
    s_gen++;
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
        if (b.zone[z].reserved != 0u || !witness_offsets_values_ok(b.zone[z].l, (int)b.zone[z].n) ||
            (b.zone[z].n > 0 && b.zone[z].meaning == 0u)) { /* WP8b L4: a learned zone always carries a stamp */
            return false;
        }
    }
    return true;
}

uint32_t witness_offsets_meaning_hash(uint8_t thermo_mask, uint8_t tc_type, float cal_offset_c, uint16_t tau_s)
{
    /* WP8b L2: the calibration is quantised to 0.01 C (raw float bits made 1.004 and 1.0041 different meanings). */
    int32_t q;
    if (cal_offset_c != cal_offset_c) {
        q = INT32_MIN;
    } else {
        float c = cal_offset_c * 100.0f;
        if (c > 1.0e6f) c = 1.0e6f;
        if (c < -1.0e6f) c = -1.0e6f;
        q = (int32_t)lroundf(c);
    }
    const uint32_t bits = (uint32_t)q;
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

/* A1/A2: heat-work now integrates the measured series, so offsets learned on a tubed zone under the old lag-compensated heat-work mean something
 * else. Applied ONLY to the witness-offsets stamp (zones_config_witness_offsets_meaning()); the TC-suspect latch keeps the plain meaning hash. */
uint32_t witness_offsets_series_salt(uint32_t meaning)
{
    if (meaning == 0u) return 0u;
    uint32_t h = meaning ^ 0xA2u;
    h *= 16777619u;
    return h == 0u ? 1u : h;
}

/* Copies the RAM table into a blob and reports the dirty generation it represents. */
static void blob_from_ram(witness_offsets_blob_t *out, uint32_t *gen)
{
    memset(out, 0, sizeof(*out));
    out->version = WITNESS_OFFSETS_VERSION;
    out->zone_count = WITNESS_OFFSETS_MAX_ZONES;
    portENTER_CRITICAL(&s_mux);
    memcpy(out->zone, s_zone, sizeof(s_zone));
    *gen = s_gen;
    portEXIT_CRITICAL(&s_mux);
}

/* Caller holds s_save. RAM is already updated; this only persists. Never writes before a real read of the file. */
static esp_err_t persist_locked(void)
{
    if (!s_started || cfg_save_lock_reset_refused()) { /* unread file or reset in flight (a bad file is overwritten, WP8b M2) */
        return ESP_ERR_INVALID_STATE;
    }
    if (s_file_bad) {
        /* WP8b M-b: an unusable (or newer build's) file is replaced only by this explicit write, after one copy to
         * witness_off.bad (replacing any older .bad). A file too big to copy is replaced with a warning. */
        if (s_bad_len > 0) {
            if (cfg_fs_write_atomic(WITNESS_OFFSETS_BAD_FILE_PATH, s_bad_raw, s_bad_len) != ESP_OK) {
                ESP_LOGW(TAG, "could not keep a copy of the unusable file as %s", WITNESS_OFFSETS_BAD_FILE_PATH);
            }
        } else {
            ESP_LOGW(TAG, "unusable file not copied (unreadable or too big): replacing it anyway");
        }
    }
    witness_offsets_blob_t blob;
    uint32_t gen = 0;
    blob_from_ram(&blob, &gen);
    uint32_t new_rev = s_rev + 1;
    esp_err_t err = pref_cfg_fs_commit(WITNESS_OFFSETS_FILE_PATH, &blob, sizeof(blob), new_rev, "witness offsets");
    if (err == ESP_OK) {
        s_rev = new_rev;
        s_file_bad = false;
        portENTER_CRITICAL(&s_mux);
        if (s_gen == gen) { /* a change made during the commit stays dirty */
            s_dirty = false;
        }
        portEXIT_CRITICAL(&s_mux);
    } else {
        ESP_LOGE(TAG, "learned offsets NOT saved: %s -- RAM value kept for this firing", esp_err_to_name(err));
    }
    return err;
}

/* Caller holds s_save. The ONLY place the file is read. Latches s_started only after a real read (or a confirmed
 * absent file on a mounted cfg_fs); an unmounted cfg_fs leaves it unstarted so the next set/flush/start retries
 * and nothing is ever written over an unread file. */
static esp_err_t load_locked(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (!cfg_fs_is_available()) {
        return ESP_ERR_INVALID_STATE;
    }
    witness_offsets_blob_t blob;
    uint32_t rev = 0;
    bool valid = false;
    esp_err_t err = ESP_OK;
    uint8_t fbuf[4 + sizeof(witness_offsets_blob_t) + 64];
    size_t flen = 0;
    esp_err_t ferr = cfg_fs_read(WITNESS_OFFSETS_FILE_PATH, fbuf, sizeof(fbuf), &flen);
    if (ferr != ESP_ERR_NOT_FOUND && ferr != ESP_OK && ferr != ESP_ERR_INVALID_SIZE) {
        /* WP8b M-b: a read/open error says nothing about the content (a transient ENOMEM/EMFILE gives ESP_FAIL, a newer
         * build's file may sit behind it): stay unstarted, serve nothing, write nothing, retry on the next flush/set. Only
         * content that was READ and fails to parse or validate counts as unusable. */
        ESP_LOGW(TAG, "learned-offset file read failed (%s): staying unread, retrying on the next flush/set",
                 esp_err_to_name(ferr));
        return ESP_ERR_INVALID_STATE;
    }
    if (ferr != ESP_ERR_NOT_FOUND &&
        (ferr != ESP_OK || flen != 4 + sizeof(blob) || !witness_offsets_blob_validate(fbuf + 4, sizeof(blob)))) {
        /* Unparseable, invalid or newer-version content: no offsets this boot, the file is left UNTOUCHED (never marked
         * dirty here). It is replaced only by an explicit set / import / clear, which first copies it to witness_off.bad. */
        ESP_LOGE(TAG, "learned-offset file %s exists but is unusable (read=%s, %u bytes) -- no offsets; kept until an explicit write",
                 WITNESS_OFFSETS_FILE_PATH, esp_err_to_name(ferr), (unsigned)flen);
        err = ESP_ERR_INVALID_RESPONSE;
        s_file_bad = true;
        s_bad_len = (ferr == ESP_OK && flen > 0 && flen <= sizeof(s_bad_raw)) ? flen : 0;
        if (s_bad_len > 0) memcpy(s_bad_raw, fbuf, s_bad_len);
    } else if (ferr == ESP_OK) {
        memcpy(&blob, fbuf + 4, sizeof(blob));
        memcpy(&rev, fbuf, sizeof(rev));
        valid = true;
    }
    portENTER_CRITICAL(&s_mux);
    if (valid) {
        memcpy(s_zone, blob.zone, sizeof(s_zone));
    } else {
        memset(s_zone, 0, sizeof(s_zone));
    }
    s_started = true;
    if (s_clear_all_pending) { /* WP8b M-a: a clear_all that ran before the file was read applies now */
        s_clear_all_pending = false;
        memset(s_zone, 0, sizeof(s_zone));
        mark_dirty_locked();
    }
    portEXIT_CRITICAL(&s_mux);
    s_rev = rev;
    return err;
}

/* RAM only: no file I/O, no save lock (s_mux only). Compares the REPORTED stamps with the table: a learned zone
 * whose stamp differs (a stamp of 0 in the file never matches) is cleared in RAM and the table marked dirty
 * (persisted by witness_offsets_flush()). */
static void reconcile_ram(size_t count)
{
    uint32_t cleared = 0;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        if (s_zone[z].n > 0 &&
            ((s_cur_meaning[z] != 0u && s_zone[z].meaning != s_cur_meaning[z]) || (s_gone_mask & (1u << z)))) {
            memset(&s_zone[z], 0, sizeof(s_zone[z]));
            cleared |= 1u << z;
            mark_dirty_locked();
        }
    }
    portEXIT_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        if (cleared & (1u << z)) {
            ESP_LOGW(TAG, "z%u cal: learned offset cleared (thermocouple, type, calibration or lag changed, or zone disabled)",
                     (unsigned)(z + 1));
        }
    }
}

esp_err_t witness_offsets_store_start(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (s_started) {
        reconcile_ram(WITNESS_OFFSETS_MAX_ZONES); /* stamps reported before the load */
    }
    cfg_save_lock_give(&s_save);
    return err;
}

bool witness_offsets_get(uint8_t zone, float *l, int *n)
{
    if (zone >= WITNESS_OFFSETS_MAX_ZONES) {
        return false;
    }
    lock_init_once();
    witness_offsets_zone_t z;
    bool started;
    portENTER_CRITICAL(&s_mux);
    started = s_started;
    z = s_zone[zone];
    portEXIT_CRITICAL(&s_mux);
    uint32_t live = 0;
    /* Never loads (callable from the executor). Validates against the LIVE zones config, not the last reported
     * stamp, so a zone change that never reached a successful save still refuses a stale offset. */
    if (!started || z.n == 0 || !live_meaning(zone, &live) || z.meaning != live) {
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

esp_err_t witness_offsets_set_ex(uint8_t zone, float l, int n, bool *ram_changed)
{
    if (ram_changed != NULL) {
        *ram_changed = false;
    }
    if (zone >= WITNESS_OFFSETS_MAX_ZONES || !witness_offsets_values_ok(l, n)) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_init_once();
    uint32_t live = 0;
    if (n > 0 && !live_meaning(zone, &live)) {
        return ESP_ERR_INVALID_STATE; /* the zone's meaning stamp is not known (no TC, or J7 Pico values pending) */
    }
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (!s_started) {
        cfg_save_lock_give(&s_save);
        return err; /* the file was not read: never write over it */
    }
    err = ESP_OK;
    bool dirty;
    portENTER_CRITICAL(&s_mux);
    witness_offsets_zone_t nz = { .l = l, .meaning = n > 0 ? live : 0u, .n = (uint16_t)n, .reserved = 0u };
    if (memcmp(&nz, &s_zone[zone], sizeof(nz)) != 0) {
        s_zone[zone] = nz;
        mark_dirty_locked();
        if (ram_changed != NULL) {
            *ram_changed = true;
        }
    }
    dirty = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    if (dirty) {
        err = persist_locked();
    }
    cfg_save_lock_give(&s_save);
    if (err != ESP_OK) {
        request_flush_retry(); /* RAM changed but the write failed: retry on the flash worker */
    }
    return err;
}

esp_err_t witness_offsets_set(uint8_t zone, float l, int n)
{
    return witness_offsets_set_ex(zone, l, n, NULL);
}

static uint32_t s_clear_all_calls; /* host tests: how many times clear_all ran */
uint32_t witness_offsets_clear_all_calls_for_test(void)
{
    return s_clear_all_calls;
}

esp_err_t witness_offsets_clear_all(void)
{
    s_clear_all_calls++;
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked();
    if (!s_started) {
        portENTER_CRITICAL(&s_mux);
        s_clear_all_pending = true; /* WP8b M-a: applied right after the first real read */
        portEXIT_CRITICAL(&s_mux);
        cfg_save_lock_give(&s_save);
        return err;
    }
    err = ESP_OK;
    bool dirty;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        if (s_zone[z].n != 0u || s_zone[z].l != 0.0f || s_zone[z].meaning != 0u) {
            memset(&s_zone[z], 0, sizeof(s_zone[z]));
            mark_dirty_locked();
        }
    }
    dirty = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    if (dirty) {
        err = persist_locked();
    }
    cfg_save_lock_give(&s_save);
    if (err != ESP_OK) {
        request_flush_retry();
    }
    return err;
}

esp_err_t witness_offsets_zones_changed(const uint32_t *meaning, size_t count)
{
    return witness_offsets_zones_changed_ex(meaning, count, 0u);
}

esp_err_t witness_offsets_zones_changed_ex(const uint32_t *meaning, size_t count, uint8_t gone_mask)
{
    if (meaning == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (count > WITNESS_OFFSETS_MAX_ZONES) {
        count = WITNESS_OFFSETS_MAX_ZONES;
    }
    lock_init_once();
    bool started;
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < count; z++) {
        s_cur_meaning[z] = meaning[z];
    }
    s_gone_mask = gone_mask; /* reconcile_ram clears a disabled zone's offset (now, or once the file is read) */
    started = s_started;
    portEXIT_CRITICAL(&s_mux);
    if (started) {
        reconcile_ram(count);
    }
    return ESP_OK;
}

esp_err_t witness_offsets_flush(void)
{
    lock_init_once();
    bool started, dirty;
    portENTER_CRITICAL(&s_mux);
    started = s_started;
    dirty = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    if (started && !dirty) {
        return ESP_OK;
    }
    cfg_save_lock_take(&s_save);
    esp_err_t err = load_locked(); /* retries a read that an unmounted cfg_fs skipped at boot */
    if (s_started) {
        reconcile_ram(WITNESS_OFFSETS_MAX_ZONES);
        bool d;
        portENTER_CRITICAL(&s_mux);
        d = s_dirty;
        portEXIT_CRITICAL(&s_mux);
        err = d ? persist_locked() : ESP_OK;
    }
    cfg_save_lock_give(&s_save);
    return err;
}

bool witness_offsets_dirty(void)
{
    lock_init_once();
    bool d;
    portENTER_CRITICAL(&s_mux);
    d = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    return d;
}

/* True only once a real read of the file (or a confirmed absent file on a mounted cfg_fs) happened. Never loads. Before that, witness_offsets_get
 * answers "nothing" for every zone, which a caller must not read as "no learned offset". */
bool witness_offsets_ready(void)
{
    lock_init_once();
    bool started;
    portENTER_CRITICAL(&s_mux);
    started = s_started;
    portEXIT_CRITICAL(&s_mux);
    return started;
}

bool witness_offsets_can_persist(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    (void)load_locked();
    bool ok = s_started && cfg_fs_is_available() && !cfg_save_lock_reset_refused();
    cfg_save_lock_give(&s_save);
    return ok;
}

esp_err_t witness_offsets_erase_for_reset(void)
{
    lock_init_once();
    cfg_save_lock_take(&s_save);
    esp_err_t err = cfg_fs_delete(WITNESS_OFFSETS_FILE_PATH);
    (void)cfg_fs_delete(WITNESS_OFFSETS_BAD_FILE_PATH); /* the kept copy of an unusable file goes with it */
    portENTER_CRITICAL(&s_mux);
    memset(s_zone, 0, sizeof(s_zone));
    s_dirty = false;
    s_file_bad = false;
    s_clear_all_pending = false;
    portEXIT_CRITICAL(&s_mux);
    cfg_save_lock_give(&s_save);
    return err;
}

size_t witness_offsets_snapshot(float l_out[WITNESS_OFFSETS_MAX_ZONES], int n_out[WITNESS_OFFSETS_MAX_ZONES],
                                uint32_t meaning_out[WITNESS_OFFSETS_MAX_ZONES])
{
    lock_init_once();
    portENTER_CRITICAL(&s_mux);
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        l_out[z] = s_zone[z].n > 0 ? s_zone[z].l : 0.0f;
        n_out[z] = (int)s_zone[z].n;
        meaning_out[z] = s_zone[z].n > 0 ? s_zone[z].meaning : 0u;
    }
    portEXIT_CRITICAL(&s_mux);
    return WITNESS_OFFSETS_MAX_ZONES;
}

esp_err_t witness_offsets_import(const float l[WITNESS_OFFSETS_MAX_ZONES], const int n[WITNESS_OFFSETS_MAX_ZONES],
                                 const uint32_t backup_meaning[WITNESS_OFFSETS_MAX_ZONES], uint32_t *cleared_mask)
{
    if (cleared_mask != NULL) {
        *cleared_mask = 0;
    }
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        if (!witness_offsets_values_ok(l[z], n[z])) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    lock_init_once();
    uint32_t live[WITNESS_OFFSETS_MAX_ZONES] = { 0 };
    bool keep[WITNESS_OFFSETS_MAX_ZONES] = { false };
    bool skip[WITNESS_OFFSETS_MAX_ZONES] = { false };
    uint32_t cleared = 0;
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        if (n[z] <= 0) {
            continue;
        }
        if (!live_meaning((uint8_t)z, &live[z])) {
            skip[z] = true; /* WP8b LOW-4: this zone's stamp is unknown (no TC / J7 Pico values pending): skip it, keep the rest */
            cleared |= 1u << z;
            continue;
        }
        /* The backup's stamp must equal the RESTORED zone's meaning; an old backup (no stamp) never matches. */
        keep[z] = backup_meaning != NULL && backup_meaning[z] == live[z];
        if (!keep[z]) {
            cleared |= 1u << z;
        }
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
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        witness_offsets_zone_t nz = { .l = keep[z] ? l[z] : 0.0f,
                                      .meaning = keep[z] ? live[z] : 0u,
                                      .n = keep[z] ? (uint16_t)n[z] : 0u,
                                      .reserved = 0u };
        if (!skip[z] && memcmp(&nz, &s_zone[z], sizeof(nz)) != 0) {
            s_zone[z] = nz;
            mark_dirty_locked();
        }
    }
    dirty = s_dirty;
    portEXIT_CRITICAL(&s_mux);
    if (dirty) {
        err = persist_locked();
    }
    cfg_save_lock_give(&s_save);
    if (err != ESP_OK) {
        request_flush_retry();
    }
    if (cleared_mask != NULL) {
        *cleared_mask = cleared;
    }
    for (size_t z = 0; z < WITNESS_OFFSETS_MAX_ZONES; z++) {
        if (cleared & (1u << z)) {
            ESP_LOGW(TAG, "z%u: backup learned offset cleared (its meaning stamp does not match the restored zone)",
                     (unsigned)(z + 1));
        }
    }
    return err;
}

void witness_offsets_reset_for_test(void)
{
    lock_init_once();
    s_started = false;
    s_dirty = false;
    s_gen = 0;
    s_lock_state = 0;
    s_file_bad = false;
    s_clear_all_pending = false;
    s_gone_mask = 0;
    s_clear_all_calls = 0;
    s_flush_requester = NULL;
    s_rev = 0;
    memset(s_zone, 0, sizeof(s_zone));
    memset(s_cur_meaning, 0, sizeof(s_cur_meaning));
}
