#include "autotune_az_persist.h"

#include "esp_log.h"
#include "flash_hop.h"
#include "pref_cfg_fs.h"

_Static_assert(sizeof(az_persist_rec_t) <= PREF_CFG_FS_MAX_LARGE_ITEM, "record must fit the pref_cfg_fs large-item cap");

/* cfg-only runtime record, no NVS side (kiln_scope_cfg_files.c deletes it on a kiln reset); names its partition for check_kiln_scope_cfg_mirrors.ps1 */
#define AZ_PERSIST_CFG_ONLY_PARTITION "kiln_nvs"

static const char *AZP_TAG = "at_az_persist";

typedef struct {
    const az_persist_rec_t *rec; /* NULL = erase */
    bool ok;
} azp_job_t;

static void azp_job(void *arg)
{
    azp_job_t *j = (azp_job_t *)arg;
    if (j->rec == NULL) {
        j->ok = pref_cfg_fs_remove(AZ_PERSIST_FILE_PATH) == ESP_OK;
        return;
    }
    j->ok = pref_cfg_fs_commit(AZ_PERSIST_FILE_PATH, j->rec, sizeof(*j->rec), 1u, "autotune all-zones result") == ESP_OK;
}

static bool azp_run(const az_persist_rec_t *r)
{
    azp_job_t j = {.rec = r, .ok = false};
    if (flash_hop_run(azp_job, &j) != ESP_OK || !j.ok) {
        ESP_LOGW(AZP_TAG, "all-zones result %s failed", r ? "write" : "erase");
        return false;
    }
    return true;
}

bool autotune_az_persist_write(const az_persist_rec_t *r)
{
    return r != NULL && azp_run(r);
}

bool autotune_az_persist_erase(void)
{
    return azp_run(NULL);
}

bool autotune_az_persist_read(az_persist_rec_t *out)
{
    size_t len = 0;
    uint32_t rev = 0;
    if (out == NULL || !pref_cfg_fs_load_var(AZ_PERSIST_FILE_PATH, out, sizeof(*out), &len, &rev)) return false;
    return len == sizeof(*out);
}
