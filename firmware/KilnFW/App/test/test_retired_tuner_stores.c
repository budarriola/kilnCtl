// Host test for retired_tuner_stores.c: the saved data of the removed trial-and-error tuner (iter_tune) and its
// scorer (firing_shadow) is removed on boot, exactly the named NVS keys and cfg files and nothing else; running it
// again, or with cfg unmounted, is harmless.
#ifdef _WIN32
#include <direct.h>
#define RTS_MKDIR(p) _mkdir(p)
#define RTS_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define RTS_MKDIR(p) mkdir(p, 0755)
#define RTS_RMDIR(p) rmdir(p)
#endif

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"
#include "fake_kv.h"

#include "cfg_fs.h"

#include "../drivers/persist/retired_tuner_stores.c"

#define RTS_SCRATCH "cfg_fs_test_retired_tuner"

static void rts_scratch_clean(void)
{
    static const char *const names[] = {"iter_tune.bin", "iter_tune.bin.bad", "witness_off.bin", "decoy_other.dat"};
    char path[600];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/.tmp/%s", RTS_SCRATCH, names[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", RTS_SCRATCH, names[i]);
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/.tmp", RTS_SCRATCH);
    RTS_RMDIR(path);
    RTS_RMDIR(RTS_SCRATCH);
}

static void rts_seed_kv(const char *ns, const char *key)
{
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, ns, HAL_KV_MODE_READ_WRITE, "kiln_nvs") == HAL_OK, "open to seed");
    const uint8_t blob[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    TEST_CHECK(hal_kv_set_blob(&h, key, blob, sizeof(blob)) == HAL_OK, "seed key");
    hal_kv_commit(&h);
    hal_kv_close(&h);
}

static bool rts_kv_has(const char *ns, const char *key)
{
    hal_kv_handle_t h;
    if (hal_kv_open(&h, ns, HAL_KV_MODE_READ_ONLY, "kiln_nvs") != HAL_OK) {
        return false;
    }
    bool has = hal_kv_key_exists(&h, key) == HAL_OK;
    hal_kv_close(&h);
    return has;
}

static bool rts_ns_exists(const char *ns)
{
    hal_kv_handle_t h;
    if (hal_kv_open(&h, ns, HAL_KV_MODE_READ_ONLY, "kiln_nvs") != HAL_OK) {
        return false;
    }
    hal_kv_close(&h);
    return true;
}

static bool rts_file_has(const char *name)
{
    uint8_t buf[16];
    size_t len = 0;
    return cfg_fs_read(name, buf, sizeof(buf), &len) == ESP_OK;
}

static void rts_seed_all(void)
{
    fake_kv_reset_all();
    hal_kv_init_partition("kiln_nvs");
    rts_seed_kv("iter_tune", "ittblob");
    rts_seed_kv("iter_tune", "ittrev");
    rts_seed_kv("shadow_tune", "sdwblob");
    rts_seed_kv("iter_tune", "keep_me");    /* a key this module does not own, in the same namespace */
    rts_seed_kv("adaptive_tune", "ittblob"); /* the same key name in another namespace */
}

void run_test_retired_tuner_stores(void)
{
    TEST_SECTION("retired tuner stores: the named NVS keys and cfg files go, everything else stays, "
                 "a second pass and an unmounted cfg are harmless");
    const uint8_t payload[8] = {9, 9, 9, 9, 9, 9, 9, 9};

    /* An updated board: all five retired items present beside neighbours that must survive. */
    rts_scratch_clean();
    RTS_MKDIR(RTS_SCRATCH);
    TEST_CHECK(cfg_fs_init(RTS_SCRATCH, NULL) == ESP_OK, "cfg_fs mounts");
    rts_seed_all();
    TEST_CHECK(cfg_fs_write_atomic("iter_tune.bin", payload, sizeof(payload)) == ESP_OK, "seed iter_tune.bin");
    TEST_CHECK(cfg_fs_write_atomic("iter_tune.bin.bad", payload, sizeof(payload)) == ESP_OK, "seed the .bad copy");
    TEST_CHECK(cfg_fs_write_atomic("witness_off.bin", payload, sizeof(payload)) == ESP_OK, "seed a neighbour file");
    TEST_CHECK(cfg_fs_write_atomic("decoy_other.dat", payload, sizeof(payload)) == ESP_OK, "seed a decoy file");

    TEST_CHECK(retired_tuner_stores_erase() == ESP_OK, "the erase reports success");
    TEST_CHECK(!rts_kv_has("iter_tune", "ittblob") && !rts_kv_has("iter_tune", "ittrev"), "iter_tune NVS keys gone");
    TEST_CHECK(!rts_kv_has("shadow_tune", "sdwblob"), "shadow_tune NVS key gone");
    TEST_CHECK(!rts_file_has("iter_tune.bin") && !rts_file_has("iter_tune.bin.bad"), "retired cfg files gone");
    TEST_CHECK(rts_kv_has("iter_tune", "keep_me"), "a key not named here, in the same namespace, is untouched");
    TEST_CHECK(rts_kv_has("adaptive_tune", "ittblob"), "the same key name in another namespace is untouched");
    TEST_CHECK(rts_file_has("witness_off.bin") && rts_file_has("decoy_other.dat"), "other cfg files are untouched");

    TEST_CHECK(retired_tuner_stores_erase() == ESP_OK, "a second pass finds nothing and still succeeds");
    TEST_CHECK(rts_kv_has("iter_tune", "keep_me") && rts_file_has("witness_off.bin"), "second pass touched nothing else");

    /* A board that never had the tuner (no namespaces, no files). */
    fake_kv_reset_all();
    hal_kv_init_partition("kiln_nvs");
    TEST_CHECK(retired_tuner_stores_erase() == ESP_OK, "a board without the retired data succeeds");
    TEST_CHECK(!rts_ns_exists("iter_tune") && !rts_ns_exists("shadow_tune"),
               "the clean-up does not create the namespaces it is there to retire");

    cfg_fs_delete("witness_off.bin");
    cfg_fs_delete("decoy_other.dat");
    cfg_fs_deinit();

    /* cfg unmounted at that moment: the NVS keys still go, the call reports the miss so it is retried next boot. */
    TEST_CHECK(!cfg_fs_is_available(), "cfg_fs is unmounted");
    rts_seed_all();
    TEST_CHECK(retired_tuner_stores_erase() != ESP_OK, "an unmounted cfg is reported, not hidden");
    TEST_CHECK(!rts_kv_has("iter_tune", "ittblob") && !rts_kv_has("shadow_tune", "sdwblob"),
               "the NVS side is erased even when the file side could not be");
    TEST_CHECK(rts_kv_has("iter_tune", "keep_me"), "neighbour key survives here too");
    rts_scratch_clean();
    fake_kv_reset_all();
}
