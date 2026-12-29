#include "element_watch_store.h"

#include <stdlib.h>

#include "cfg_fs.h"
#include "element_watch_state.h"
#include "esp_log.h"
#include "flash_hop.h"
#include "persist_scratch.h" /* persist_scratch_alloc(): PSRAM first */
#include "pref_cfg_fs.h"

_Static_assert(sizeof(ew_rec_t) <= PREF_CFG_FS_MAX_LARGE_ITEM, "record must fit the pref_cfg_fs large-item cap");

/* cfg-only runtime record, no NVS side (kiln_scope_cfg_files.c deletes it on a kiln reset); names its partition for check_kiln_scope_cfg_mirrors.ps1 */
#define ELEMENT_WATCH_CFG_ONLY_PARTITION "kiln_nvs"

static const char *EWS_TAG = "element_watch";

typedef struct {
    const ew_rec_t *rec; /* write: the record; erase: NULL */
    ew_rec_t *out;       /* read: the destination */
    uint32_t gen;
    bool ok;
    bool existed;
    ews_read_t rd;
} ews_job_t;

static void ews_job(void *arg)
{
    ews_job_t *j = (ews_job_t *)arg;
    if (j->out != NULL) {
        size_t len = 0;
        uint32_t rev = 0;
        bool exists = false;
        if (cfg_fs_exists(ELEMENT_WATCH_FILE_PATH, &exists) != ESP_OK) {
            j->rd = EWS_READ_RETRY; /* the store is not mounted: unknown, a good record may be there */
        } else if (!exists) {
            j->rd = EWS_READ_ABSENT;
        } else {
            const esp_err_t le = pref_cfg_fs_load_var_checked(ELEMENT_WATCH_FILE_PATH, j->out, sizeof(*j->out), &len, &rev);
            if (le == ESP_OK && element_watch_rec_valid(j->out, len)) j->rd = EWS_READ_OK;
            else if (le == ESP_OK || le == ESP_ERR_NOT_FOUND || le == ESP_ERR_INVALID_SIZE) j->rd = EWS_READ_BAD;
            else j->rd = EWS_READ_RETRY; /* no memory / I/O error: the file's state is unknown, keep it */
        }
        j->ok = true;
        return;
    }
    if (j->rec == NULL) {
        bool had = false;
        j->existed = cfg_fs_exists(ELEMENT_WATCH_FILE_PATH, &had) == ESP_OK && had;
        const esp_err_t e = pref_cfg_fs_remove(ELEMENT_WATCH_FILE_PATH);
        j->ok = e == ESP_OK || e == ESP_ERR_NOT_FOUND;
        return;
    }
    if (j->gen != element_watch_state_gen()) { /* a clear or a factory reset came after the record was built: the file stays as it is */
        j->ok = true;
        return;
    }
    j->ok = pref_cfg_fs_commit(ELEMENT_WATCH_FILE_PATH, j->rec, sizeof(*j->rec), 1u, "element watch") == ESP_OK;
}

#if defined(__GNUC__)
#define EWS_NOINLINE __attribute__((noinline))
#else
#define EWS_NOINLINE __declspec(noinline)
#endif
/* The job runs on bx_flash_worker's stack, never on the caller's (the telemetry task's PSRAM stack always dispatches): the call through `fn` stays out of line
 * so the stack walk of the calling task ends at the dispatch, as the walk of every other flash_hop caller does. */
static EWS_NOINLINE esp_err_t ews_hop(void (*fn)(void *arg), void *arg)
{
    return flash_hop_run(fn, arg);
}

/* The job address is handed out by a function that never calls through it: the stack walk reads an address literal that a later callx could reuse as a call
 * edge, which would put cfg_fs_read on the telemetry task's walk although the job runs on bx_flash_worker. */
static EWS_NOINLINE void (*ews_job_ptr(void))(void *arg)
{
    return ews_job;
}

static bool ews_run(ews_job_t *j)
{
    if (ews_hop(ews_job_ptr(), j) != ESP_OK || !j->ok) {
        ESP_LOGW(EWS_TAG, "element record %s failed", j->out ? "read" : j->rec ? "write" : "erase");
        return false;
    }
    return true;
}

bool element_watch_store_write(const ew_rec_t *rec, uint32_t gen)
{
    ews_job_t j = {.rec = rec, .gen = gen};
    return rec != NULL && ews_run(&j);
}

ews_read_t element_watch_store_read(ew_rec_t *out)
{
    if (out == NULL) return EWS_READ_ABSENT;
    ews_job_t j = {.out = out, .rd = EWS_READ_ABSENT};
    return ews_run(&j) ? j.rd : EWS_READ_RETRY;
}

bool element_watch_store_erase(void)
{
    ews_job_t j = {0};
    return ews_run(&j);
}

esp_err_t element_watch_store_erase_for_reset(void)
{
    element_watch_request_clear(); /* bumps the generation: a write built before the reset is dropped */
    ews_job_t j = {0};
    if (!ews_run(&j)) return ESP_FAIL;
    return j.existed ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void *element_watch_store_set_aside(void)
{
    ew_rec_t *copy = (ew_rec_t *)persist_scratch_alloc(sizeof(*copy));
    if (copy != NULL && element_watch_store_read(copy) != EWS_READ_OK) {
        free(copy);
        copy = NULL;
    }
    (void)element_watch_store_erase();
    return copy;
}

void element_watch_store_settle(void *aside, bool forget)
{
    if (forget) {
        (void)element_watch_store_erase_for_reset(); /* also what the feed task wrote or still holds */
    } else if (aside != NULL) {
        (void)element_watch_store_write((const ew_rec_t *)aside, element_watch_state_gen());
    }
    free(aside);
}
