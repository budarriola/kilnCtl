// witness_run_store -- see witness_run_store.h.
#include "witness_run_store.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "persist_scratch.h"
#include "pref_cfg_fs.h"

static const char *TAG = "witness_run_store";

/* tools/check_kiln_scope_cfg_mirrors.ps1: cfg-only, owned by the profiles-scope reset. */
#define WITNESS_RUN_CFG_ONLY_PARTITION "profiles_nvs"

_Static_assert(sizeof(witness_run_ring_t) <= PREF_CFG_FS_MAX_LARGE_ITEM, "the ring must fit one cfg file image");

static int16_t to10(float c)
{
    if (!isfinite(c) || c <= 0.0f) return 0;
    const float v = c * 10.0f + 0.5f;
    return v >= (float)WITNESS_RUN_STORE_MAX_C10 ? (int16_t)WITNESS_RUN_STORE_MAX_C10 : (int16_t)v;
}

static float from10(int16_t v) { return (float)v / 10.0f; }

void witness_run_ring_init(witness_run_ring_t *r)
{
    memset(r, 0, sizeof(*r));
    r->magic = WITNESS_RUN_STORE_MAGIC;
    r->version = WITNESS_RUN_STORE_VERSION;
}

static bool entry_ok(const witness_run_entry_t *e)
{
    if (e->used != 1u || e->started_unix_s == 0u || e->reserved != 0u || e->reserved2 != 0 || e->differ > 1u) return false;
    for (int z = 0; z < WITNESS_RUN_STORE_ZONES; z++) {
        if (e->behind10[z] < 0 || e->behind10[z] > WITNESS_RUN_STORE_MAX_C10 || e->ahead10[z] < 0 || e->ahead10[z] > WITNESS_RUN_STORE_MAX_C10 ||
            e->lbehind10[z] < 0 || e->lbehind10[z] > WITNESS_RUN_STORE_MAX_C10 || e->lahead10[z] < 0 || e->lahead10[z] > WITNESS_RUN_STORE_MAX_C10)
            return false;
    }
    return e->differ10 >= 0 && e->differ10 <= WITNESS_RUN_STORE_MAX_C10;
}

bool witness_run_ring_validate(const void *bytes, size_t len)
{
    /* A version bump or a size mismatch is NOT migrated: the file reads as an empty ring and the next write replaces it (the data is a 8-run
     * convenience summary, a lost entry costs nothing safety relevant). Read through a const pointer (no stack copy; the caller passes a ring-aligned buffer). */
    if (bytes == NULL || len != sizeof(witness_run_ring_t)) return false;
    const witness_run_ring_t *r = (const witness_run_ring_t *)bytes;
    if (r->magic != WITNESS_RUN_STORE_MAGIC || r->version != WITNESS_RUN_STORE_VERSION || r->count > WITNESS_RUN_STORE_RING || r->reserved[0] != 0u ||
        r->reserved[1] != 0u)
        return false;
    for (int i = 0; i < WITNESS_RUN_STORE_RING; i++) {
        if (i < (int)r->count) {
            if (!entry_ok(&r->e[i])) return false;
        } else {
            static const witness_run_entry_t zero;
            if (memcmp(&r->e[i], &zero, sizeof(zero)) != 0) return false; /* an unused slot is all zero */
        }
    }
    return true;
}

bool witness_run_ring_insert(witness_run_ring_t *r, uint8_t profile_id, uint32_t started_unix_s, const witness_tc_sum_t *run)
{
    if (started_unix_s == 0u || run == NULL) return false;
    witness_run_entry_t n;
    memset(&n, 0, sizeof(n));
    n.started_unix_s = started_unix_s;
    n.profile_id = profile_id;
    n.used = 1u;
    n.differ = run->differ ? 1u : 0u;
    for (int z = 0; z < WITNESS_RUN_STORE_ZONES; z++) {
        n.reason[z] = run->reason[z];
        n.behind10[z] = to10(run->behind_c[z]);
        n.ahead10[z] = to10(run->ahead_c[z]);
        n.lbehind10[z] = to10(run->lbehind_c[z]);
        n.lahead10[z] = to10(run->lahead_c[z]);
    }
    n.differ10 = to10(run->differ_c);
    /* drop the same run's older entry, then shift down (the oldest falls off a full ring) */
    int keep = 0;
    witness_run_entry_t tmp[WITNESS_RUN_STORE_RING];
    for (int i = 0; i < (int)r->count; i++) {
        if (r->e[i].profile_id == profile_id && r->e[i].started_unix_s == started_unix_s) continue;
        tmp[keep++] = r->e[i];
    }
    if (keep > WITNESS_RUN_STORE_RING - 1) keep = WITNESS_RUN_STORE_RING - 1;
    memset(r->e, 0, sizeof(r->e));
    r->e[0] = n;
    for (int i = 0; i < keep; i++) r->e[i + 1] = tmp[i];
    r->count = (uint8_t)(keep + 1);
    return true;
}

bool witness_run_ring_find(const witness_run_ring_t *r, uint8_t profile_id, uint32_t started_unix_s, witness_tc_sum_t *out)
{
    if (started_unix_s == 0u) return false;
    for (int i = 0; i < (int)r->count && i < WITNESS_RUN_STORE_RING; i++) {
        const witness_run_entry_t *e = &r->e[i];
        if (e->profile_id != profile_id || e->started_unix_s != started_unix_s) continue;
        if (out) {
            memset(out, 0, sizeof(*out));
            for (int z = 0; z < WITNESS_RUN_STORE_ZONES; z++) {
                out->reason[z] = e->reason[z];
                out->behind_c[z] = from10(e->behind10[z]);
                out->ahead_c[z] = from10(e->ahead10[z]);
                out->lbehind_c[z] = from10(e->lbehind10[z]);
                out->lahead_c[z] = from10(e->lahead10[z]);
            }
            out->differ = e->differ != 0u;
            out->differ_c = from10(e->differ10);
        }
        return true;
    }
    return false;
}

/* A file that does not validate is an empty ring (never an error). */
static esp_err_t load_ring(witness_run_ring_t *r, uint32_t *rev)
{
    size_t len = 0;
    uint32_t rv = 0;
    esp_err_t err = pref_cfg_fs_load_var_checked(WITNESS_RUN_STORE_FILE_PATH, r, sizeof(*r), &len, &rv);
    if (err == ESP_OK && witness_run_ring_validate(r, len)) {
        *rev = rv;
        return ESP_OK;
    }
    witness_run_ring_init(r);
    *rev = (err == ESP_OK) ? rv : 0u;
    /* ESP_ERR_NOT_FOUND, or a file that is corrupt/foreign: an empty ring. An undeterminable state (I/O, no memory) is reported to the writer. */
    return (err == ESP_OK || err == ESP_ERR_NOT_FOUND) ? ESP_OK : err;
}

witness_run_ring_t *witness_run_store_load(void)
{
    witness_run_ring_t *r = persist_scratch_alloc(sizeof(*r)); /* heap: the caller is an httpd handler with little stack to spare */
    if (r == NULL) return NULL;
    uint32_t rev;
    if (load_ring(r, &rev) != ESP_OK) witness_run_ring_init(r); /* unreadable: nothing to show */
    return r;
}

bool witness_run_store_get(uint8_t profile_id, uint32_t started_unix_s, witness_tc_sum_t *out)
{
    if (started_unix_s == 0u) return false;
    witness_run_ring_t *r = witness_run_store_load();
    if (r == NULL) return false;
    const bool ok = witness_run_ring_find(r, profile_id, started_unix_s, out);
    free(r);
    return ok;
}

esp_err_t witness_run_store_record(uint8_t profile_id, uint32_t started_unix_s, const witness_tc_sum_t *run)
{
    witness_run_ring_t *r = persist_scratch_alloc(sizeof(*r));
    if (r == NULL) return ESP_ERR_NO_MEM;
    uint32_t rev;
    esp_err_t err = load_ring(r, &rev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "run summary not saved: the ring file could not be read (%s)", esp_err_to_name(err));
    } else if (!witness_run_ring_insert(r, profile_id, started_unix_s, run)) {
        err = ESP_ERR_INVALID_ARG;
    } else {
        err = pref_cfg_fs_commit(WITNESS_RUN_STORE_FILE_PATH, r, sizeof(*r), rev + 1u, "witness runs");
        if (err != ESP_OK) ESP_LOGW(TAG, "run summary not saved: %s", esp_err_to_name(err));
    }
    free(r);
    return err;
}

int witness_run_ring_remove_profile(witness_run_ring_t *r, uint8_t profile_id)
{
    int keep = 0, removed = 0;
    for (int i = 0; i < (int)r->count && i < WITNESS_RUN_STORE_RING; i++) {
        if (r->e[i].profile_id == profile_id) {
            removed++;
            continue;
        }
        if (keep != i) r->e[keep] = r->e[i];
        keep++;
    }
    for (int i = keep; i < WITNESS_RUN_STORE_RING; i++) memset(&r->e[i], 0, sizeof(r->e[i]));
    r->count = (uint8_t)keep;
    return removed;
}

esp_err_t witness_run_store_erase_profile(uint8_t profile_id)
{
    witness_run_ring_t *r = persist_scratch_alloc(sizeof(*r));
    if (r == NULL) return ESP_ERR_NO_MEM;
    uint32_t rev;
    esp_err_t err = load_ring(r, &rev);
    if (err == ESP_OK && witness_run_ring_remove_profile(r, profile_id) > 0) {
        err = pref_cfg_fs_commit(WITNESS_RUN_STORE_FILE_PATH, r, sizeof(*r), rev + 1u, "witness runs");
        if (err != ESP_OK) ESP_LOGW(TAG, "profile %u summaries not removed: %s", (unsigned)profile_id, esp_err_to_name(err));
    }
    free(r);
    return err;
}

size_t witness_run_store_items_json(const witness_tc_sum_t *run, char *out, size_t cap)
{
    static const char *const names[] = {"", "behind", "ahead", "behind_at_least", "learned_behind", "learned_ahead"};
    if (cap < 3) {
        if (cap) out[0] = 0;
        return 0;
    }
    witness_tc_item_t it[WITNESS_REC_TC_ITEMS]; /* 8 x 8 B */
    const int n = run ? witness_rec_tc_items(run, it, WITNESS_REC_TC_ITEMS) : 0;
    size_t o = 0;
    out[o++] = '[';
    for (int i = 0; i < n; i++) {
        const unsigned r = it[i].reason <= WITNESS_TC_ITEM_LEARNED_AHEAD ? it[i].reason : 0u;
        /* straight into out: an item that does not fit (with room kept for "]" and the NUL) is dropped whole */
        const int k = snprintf(out + o, cap - o, "%s{\"zone\":%u,\"reason\":\"%s\",\"excess_c\":%.1f}", i ? "," : "", (unsigned)it[i].zone, names[r],
                               (double)it[i].excess_c);
        if (k < 0 || o + (size_t)k + 2 > cap) break;
        o += (size_t)k;
    }
    out[o++] = ']';
    out[o] = 0;
    return o;
}

esp_err_t witness_run_store_erase(void)
{
    return pref_cfg_fs_remove(WITNESS_RUN_STORE_FILE_PATH);
}
