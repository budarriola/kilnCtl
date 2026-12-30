#include "autotune_az_persist.h"

#include "cfg_fs.h"
#include "esp_log.h"
#include "flash_hop.h"
#include "pref_cfg_fs.h"

_Static_assert(sizeof(az_persist_rec_t) <= PREF_CFG_FS_MAX_LARGE_ITEM, "record must fit the pref_cfg_fs large-item cap");

/* cfg-only runtime record, no NVS side (kiln_scope_cfg_files.c deletes it on a kiln reset); names its partition for check_kiln_scope_cfg_mirrors.ps1 */
#define AZ_PERSIST_CFG_ONLY_PARTITION "kiln_nvs"

static const char *AZP_TAG = "at_az_persist";

typedef struct {
    const az_persist_rec_t *rec; /* write: the record; erase: NULL */
    az_persist_rec_t *out;       /* read: the destination (NULL otherwise) */
    uint32_t gen;                /* write: the generation the caller saw */
    bool ok;
    azp_read_t rd;
} azp_job_t;

/* Bumped by every erase and by a kiln reset's delete, and read by the write job on bx_flash_worker: the worker is serial for callers that hop onto it, so a write that
 * runs after any erase queued before it sees the new generation and is dropped. An inline run from an internal-stack caller is not ordered by the worker: the generation compare and the post-write state re-check cover it. A plain word: written from several tasks, read on the worker. */
static volatile uint32_t s_azp_gen;

static void azp_job(void *arg)
{
    azp_job_t *j = (azp_job_t *)arg;
    if (j->out != NULL) {
        size_t len = 0;
        uint32_t rev = 0;
        bool exists = false;
        if (cfg_fs_exists(AZ_PERSIST_FILE_PATH, &exists) == ESP_OK && !exists) {
            j->rd = AZP_READ_ABSENT;
        } else {
            const esp_err_t le = pref_cfg_fs_load_var_checked(AZ_PERSIST_FILE_PATH, j->out, sizeof(*j->out), &len, &rev);
            if (le == ESP_OK && len == sizeof(*j->out)) j->rd = AZP_READ_OK;
            else if (le == ESP_OK || le == ESP_ERR_NOT_FOUND) j->rd = AZP_READ_BAD; /* another size, or no usable file: structural */
            else j->rd = AZP_READ_RETRY; /* no memory / I/O error: the file's state is unknown, keep it (L2) */
        }
        j->ok = true;
        return;
    }
    if (j->rec == NULL) {
        bool had = false;
        j->rd = (cfg_fs_exists(AZ_PERSIST_FILE_PATH, &had) == ESP_OK && !had) ? AZP_READ_ABSENT : AZP_READ_OK; /* erase: ABSENT = there was no file */
        esp_err_t e = pref_cfg_fs_remove(AZ_PERSIST_FILE_PATH);
        j->ok = e == ESP_OK || e == ESP_ERR_NOT_FOUND;
        return;
    }
    if (j->gen != s_azp_gen) { /* an erase / kiln reset came after the caller built this record: the file stays gone */
        j->ok = true;
        return;
    }
    j->ok = pref_cfg_fs_commit(AZ_PERSIST_FILE_PATH, j->rec, sizeof(*j->rec), 1u, "autotune all-zones result") == ESP_OK;
}

static bool azp_run(azp_job_t *j)
{
    if (flash_hop_run(azp_job, j) != ESP_OK || !j->ok) {
        ESP_LOGW(AZP_TAG, "all-zones result %s failed", j->out ? "read" : j->rec ? "write" : "erase");
        return false;
    }
    return true;
}

uint32_t autotune_az_persist_gen(void)
{
    return s_azp_gen;
}

bool autotune_az_persist_write(const az_persist_rec_t *r, uint32_t gen)
{
    azp_job_t j = {.rec = r, .gen = gen};
    return r != NULL && azp_run(&j);
}

bool autotune_az_persist_erase(void)
{
    s_azp_gen++;
    azp_job_t j = {0};
    return azp_run(&j);
}

esp_err_t autotune_az_persist_erase_for_reset(void)
{
    s_azp_gen++;
    azp_job_t j = {.rd = AZP_READ_OK};
    if (!azp_run(&j)) return ESP_FAIL;
    return j.rd == AZP_READ_ABSENT ? ESP_ERR_NOT_FOUND : ESP_OK;
}

azp_read_t autotune_az_persist_read(az_persist_rec_t *out)
{
    if (out == NULL) return AZP_READ_ABSENT;
    azp_job_t j = {.out = out, .rd = AZP_READ_ABSENT};
    return azp_run(&j) ? j.rd : AZP_READ_BAD;
}
