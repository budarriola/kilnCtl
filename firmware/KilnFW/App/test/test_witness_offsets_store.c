// Host tests for witness_offsets_store.c (docs/WITNESS_CONE_PLAN.md WP8, sec 7.1 / 9.5): validator, file
// round trip, one write per change, write failure keeps RAM, bad file left alone, invalidation by meaning
// stamp (calibration / TC type / assignment / lag tau), backup-import entry point, kiln-scope list.
// The driver is #included so the static state is reachable, same convention as test_iter_tune_store.c.
#ifdef _WIN32
#include <direct.h>
#define TWO_RMDIR(p) _rmdir(p)
#define TWO_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TWO_RMDIR(p) rmdir(p)
#define TWO_MKDIR(p) mkdir((p), 0755)
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"

#include "cfg_fs.h"
#include "pref_cfg_fs.h"

#include "../drivers/persist/witness_offsets_store.c"

#define TWO_SCRATCH_BASE "cfg_fs_test_witness_offsets"

static int s_writes;

static esp_err_t two_counting_write(const char *rel_path, const void *data, size_t len)
{
    s_writes++;
    return cfg_fs_write_atomic(rel_path, data, len);
}

static esp_err_t two_failing_write(const char *rel_path, const void *data, size_t len)
{
    (void)rel_path;
    (void)data;
    (void)len;
    s_writes++;
    return ESP_FAIL;
}

static void two_scratch_clean(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", TWO_SCRATCH_BASE, WITNESS_OFFSETS_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", TWO_SCRATCH_BASE, WITNESS_OFFSETS_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", TWO_SCRATCH_BASE);
    TWO_RMDIR(path);
    TWO_RMDIR(TWO_SCRATCH_BASE);
}

static void two_mount_fresh(void)
{
    cfg_fs_deinit();
    two_scratch_clean();
    TWO_MKDIR(TWO_SCRATCH_BASE);
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(cfg_fs_init(TWO_SCRATCH_BASE, NULL) == ESP_OK, "setup: the scratch cfg mounts");
    witness_offsets_reset_for_test();
    s_writes = 0;
    pref_cfg_fs_set_write_fn(two_counting_write);
}

static void two_unmount(void)
{
    pref_cfg_fs_reset_write_fn_for_test();
    cfg_fs_deinit();
    two_scratch_clean();
    witness_offsets_reset_for_test();
}

static const uint32_t kMeaning[3] = { 0x1111u, 0x2222u, 0x3333u };

static void test_validator_and_values(void)
{
    TEST_SECTION("witness offsets: validator and value rules");
    witness_offsets_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = WITNESS_OFFSETS_VERSION;
    b.zone_count = WITNESS_OFFSETS_MAX_ZONES;
    b.zone[0].l = 12.5f;
    b.zone[0].n = 3;
    b.zone[0].meaning = 7u;
    TEST_CHECK(witness_offsets_blob_validate(&b, sizeof(b)), "a good blob validates");
    TEST_CHECK(!witness_offsets_blob_validate(&b, sizeof(b) - 1), "wrong size is refused");
    TEST_CHECK(!witness_offsets_blob_validate(NULL, sizeof(b)), "NULL is refused");
    witness_offsets_blob_t t = b;
    t.version = 2;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "unknown version is refused");
    t = b;
    t.zone_count = 2;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "wrong zone_count is refused");
    t = b;
    t.reserved[1] = 1;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "nonzero reserved is refused");
    t = b;
    t.zone[2].reserved = 1;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "nonzero zone reserved is refused");
    t = b;
    t.zone[1].l = NAN;
    t.zone[1].n = 1;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "NaN l is refused");
    t = b;
    t.zone[1].l = 50.5f;
    t.zone[1].n = 1;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "|l| over the 50 C hard limit is refused");
    t = b;
    t.zone[1].l = -50.0f;
    t.zone[1].n = 1;
    TEST_CHECK(witness_offsets_blob_validate(&t, sizeof(t)), "-50 C exactly is the hard limit and passes");
    t = b;
    t.zone[1].l = 3.0f;
    t.zone[1].n = 0;
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "n 0 with l != 0 is refused");
    t = b;
    t.zone[1].n = (uint16_t)(WITNESS_OFFSETS_MAX_N + 1);
    TEST_CHECK(!witness_offsets_blob_validate(&t, sizeof(t)), "n over the cap is refused");
    TEST_CHECK(witness_offsets_values_ok(0.0f, 1), "l 0 with n 1 is a learned zero offset");
    TEST_CHECK(!witness_offsets_values_ok(1.0f, 0), "l != 0 with n 0 is refused");
    TEST_CHECK(!witness_offsets_values_ok(0.0f, -1), "negative n is refused");

    uint32_t base = witness_offsets_meaning_hash(7, 2, 1.5f, 30);
    TEST_CHECK(base != 0u, "the hash is never 0");
    TEST_CHECK(witness_offsets_meaning_hash(6, 2, 1.5f, 30) != base, "thermocouple assignment changes the hash");
    TEST_CHECK(witness_offsets_meaning_hash(7, 3, 1.5f, 30) != base, "TC type changes the hash");
    TEST_CHECK(witness_offsets_meaning_hash(7, 2, 1.6f, 30) != base, "calibration offset changes the hash");
    TEST_CHECK(witness_offsets_meaning_hash(7, 2, 1.5f, 31) != base, "sheath lag tau changes the hash");
    TEST_CHECK(witness_offsets_meaning_hash(7, 2, 0.0f, 30) == witness_offsets_meaning_hash(7, 2, -0.0f, 30),
               "-0.0 hashes like +0.0");
}

static void test_round_trip_and_one_write_per_change(void)
{
    TEST_SECTION("witness offsets: file round trip, one write per change");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK, "stamps recorded");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "nothing learned at first");
    TEST_CHECK(witness_offsets_set(0, 4.5f, 2) == ESP_OK, "set zone 0");
    TEST_CHECK(s_writes == 1, "one write for one change");
    TEST_CHECK(witness_offsets_set(0, 4.5f, 2) == ESP_OK && s_writes == 1, "an identical set writes nothing");
    TEST_CHECK(witness_offsets_set(2, -7.25f, 5) == ESP_OK && s_writes == 2, "zone 2 is its own change");
    TEST_CHECK(witness_offsets_set(1, 0.0f, 1) == ESP_OK && s_writes == 3, "a learned zero offset is stored (n 1)");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 0.0f && n == 1, "a learned zero is has_learned");

    witness_offsets_reset_for_test(); /* reboot: forget RAM */
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "before start nothing is served (get never loads)");
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK && witness_offsets_store_start() == ESP_OK &&
                   witness_offsets_flush() == ESP_OK && s_writes == 3,
               "same stamps after a reboot clear nothing and write nothing");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.5f && n == 2, "zone 0 survives the reload");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -7.25f && n == 5, "zone 2 survives the reload");
    float sl[3];
    int sn[3];
    TEST_CHECK(witness_offsets_snapshot(sl, sn) == 3 && sl[0] == 4.5f && sn[2] == 5 && sl[1] == 0.0f,
               "snapshot reports the table");
    TEST_CHECK(witness_offsets_set(0, 0.0f, 0) == ESP_OK, "clearing a zone");
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "a cleared zone has no offset");
    TEST_CHECK(witness_offsets_set(3, 1.0f, 1) == ESP_ERR_INVALID_ARG, "zone out of range refused");
    TEST_CHECK(witness_offsets_set(0, 60.0f, 1) == ESP_ERR_INVALID_ARG, "over the hard limit refused");
    TEST_CHECK(witness_offsets_set(0, 1.0f, 0) == ESP_ERR_INVALID_ARG, "l != 0 with n 0 refused");
    two_unmount();
}

static void test_write_failure_keeps_ram(void)
{
    TEST_SECTION("witness offsets: a failed write keeps the RAM value and reports it");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK, "stamps recorded");
    pref_cfg_fs_set_write_fn(two_failing_write);
    esp_err_t err = witness_offsets_set(1, 9.0f, 1);
    TEST_CHECK(err != ESP_OK, "the write error is returned (saved:false)");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 9.0f && n == 1, "the RAM value serves this firing");
    pref_cfg_fs_set_write_fn(two_counting_write);
    witness_offsets_reset_for_test();
    TEST_CHECK(witness_offsets_store_start() == ESP_OK && !witness_offsets_get(1, &l, &n), "nothing reached the file");
    two_unmount();
}

static void test_bad_file_left_alone(void)
{
    TEST_SECTION("witness offsets: an unusable file reads as no offsets and is never overwritten");
    two_mount_fresh();
    const uint8_t junk[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    TEST_CHECK(cfg_fs_write_atomic(WITNESS_OFFSETS_FILE_PATH, junk, sizeof(junk)) == ESP_OK, "setup: junk file");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_store_start() != ESP_OK, "start reports the unusable file");
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "a bad file means no offsets");
    TEST_CHECK(witness_offsets_set(0, 2.0f, 1) == ESP_ERR_INVALID_STATE, "the save refuses to overwrite it");
    TEST_CHECK(s_writes == 0, "no write was attempted");
    uint8_t buf[16];
    size_t len = 0;
    TEST_CHECK(cfg_fs_read(WITNESS_OFFSETS_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(junk) &&
                   memcmp(buf, junk, sizeof(junk)) == 0,
               "the junk file is untouched");
    two_unmount();
}

static void test_invalidation_by_meaning(void)
{
    TEST_SECTION("witness offsets: a changed meaning stamp clears that zone only; the hook is RAM-only, the flush persists");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK, "stamps recorded");
    TEST_CHECK(witness_offsets_set(0, 4.0f, 2) == ESP_OK && witness_offsets_set(1, -6.0f, 3) == ESP_OK &&
                   witness_offsets_set(2, 8.0f, 1) == ESP_OK,
               "three zones learned");
    int w = s_writes;
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK && !witness_offsets_dirty() &&
                   witness_offsets_flush() == ESP_OK && s_writes == w,
               "an unchanged zones save marks nothing and writes nothing");
    uint32_t changed[3] = { kMeaning[0], kMeaning[1] + 1u, kMeaning[2] };
    TEST_CHECK(witness_offsets_zones_changed(changed, 3) == ESP_OK, "zone 1 calibration changed");
    TEST_CHECK(s_writes == w, "the hook itself wrote nothing (no file I/O in the hook)");
    TEST_CHECK(witness_offsets_dirty(), "the clear is marked dirty");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(1, &l, &n), "zone 1 already lost its offset in RAM");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.0f && n == 2, "zone 0 keeps its offset");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == 8.0f && n == 1, "zone 2 keeps its offset");
    witness_offsets_reset_for_test(); /* a reboot BEFORE the deferred persist: the file still holds zone 1 */
    TEST_CHECK(witness_offsets_zones_changed(changed, 3) == ESP_OK && witness_offsets_store_start() == ESP_OK,
               "reboot before the flush: start reconciles the stamps");
    TEST_CHECK(!witness_offsets_get(1, &l, &n), "the stale file entry is never served");
    TEST_CHECK(witness_offsets_dirty(), "and the clear is pending again");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty() && s_writes == w + 1,
               "the deferred persist happens: one write");
    witness_offsets_reset_for_test();
    TEST_CHECK(witness_offsets_zones_changed(changed, 3) == ESP_OK && witness_offsets_store_start() == ESP_OK,
               "reboot after the deferred persist");
    TEST_CHECK(!witness_offsets_get(1, &l, &n) && !witness_offsets_dirty(), "the clear survived the reboot");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.0f, "zone 0 still there after the reboot");
    TEST_CHECK(witness_offsets_set(1, 2.0f, 1) == ESP_OK, "relearn zone 1 under the new stamp");
    TEST_CHECK(witness_offsets_zones_changed(changed, 3) == ESP_OK && witness_offsets_get(1, &l, &n) && l == 2.0f,
               "the relearned value matches the current stamp and stays");
    /* A failed deferred write leaves it dirty and never serves the old value. */
    pref_cfg_fs_set_write_fn(two_failing_write);
    uint32_t again[3] = { kMeaning[0] + 5u, changed[1], changed[2] };
    TEST_CHECK(witness_offsets_zones_changed(again, 3) == ESP_OK, "the hook itself cannot fail on I/O");
    TEST_CHECK(witness_offsets_flush() != ESP_OK && witness_offsets_dirty(), "a failed flush is reported and stays dirty");
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "the stale offset is not served");
    pref_cfg_fs_set_write_fn(two_counting_write);
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty(), "the next flush retries and succeeds");
    two_unmount();
}

static void test_hook_never_loads(void)
{
    TEST_SECTION("witness offsets: the hook before start only records stamps (no file read), start reconciles");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK && witness_offsets_set(0, 5.0f, 1) == ESP_OK,
               "setup: a learned zone on file");
    witness_offsets_reset_for_test();
    uint32_t changed[3] = { kMeaning[0] + 1u, kMeaning[1], kMeaning[2] };
    TEST_CHECK(witness_offsets_zones_changed(changed, 3) == ESP_OK, "hook before start");
    TEST_CHECK(!s_started && !witness_offsets_dirty(), "the hook did not load the file");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "nothing is served before start");
    TEST_CHECK(witness_offsets_store_start() == ESP_OK && s_started, "start loads");
    TEST_CHECK(witness_offsets_dirty() && !witness_offsets_get(0, &l, &n), "start applied the earlier stamps");
    two_unmount();
}

static void test_set_before_first_hook_is_adopted(void)
{
    TEST_SECTION("witness offsets: a set/import made before the first zones hook is adopted, not cleared");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_set(0, 6.0f, 2) == ESP_OK, "set before any stamp is known");
    const float li[3] = { 0.0f, 3.0f, 0.0f };
    const int ni[3] = { 0, 1, 0 };
    TEST_CHECK(witness_offsets_import(li, ni) == ESP_OK, "import before any stamp is known");
    TEST_CHECK(witness_offsets_set(0, 6.0f, 2) == ESP_OK, "zone 0 learned again");
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK, "first hook");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 6.0f && n == 2, "zone 0 kept");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 3.0f && n == 1, "zone 1 kept");
    uint32_t changed[3] = { kMeaning[0] + 1u, kMeaning[1], kMeaning[2] };
    TEST_CHECK(witness_offsets_flush() == ESP_OK, "the adopted stamp is persisted by the flush");
    TEST_CHECK(witness_offsets_zones_changed(changed, 3) == ESP_OK && !witness_offsets_get(0, &l, &n),
               "after adoption a real change still clears the zone");
    witness_offsets_reset_for_test();
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK && witness_offsets_store_start() == ESP_OK &&
                   witness_offsets_get(1, &l, &n) && l == 3.0f,
               "the adopted stamp reached the file");
    two_unmount();
}

static void test_import_entry_point(void)
{
    TEST_SECTION("witness offsets: import replaces every zone in one write, refuses bad values whole");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_zones_changed(kMeaning, 3) == ESP_OK, "stamps recorded");
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_OK, "an existing offset");
    int w = s_writes;
    const float li[3] = { 0.0f, 12.0f, -50.0f };
    const int ni[3] = { 0, 4, 9 };
    TEST_CHECK(witness_offsets_import(li, ni) == ESP_OK && s_writes == w + 1, "one write");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "zone 0 cleared by n 0");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 12.0f && n == 4, "zone 1 imported");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -50.0f && n == 9, "zone 2 imported at the hard limit");
    const float bad[3] = { 5.0f, 50.5f, 0.0f };
    const int nb[3] = { 1, 1, 0 };
    TEST_CHECK(witness_offsets_import(bad, nb) == ESP_ERR_INVALID_ARG, "one bad zone refuses the whole import");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 12.0f && !witness_offsets_get(0, &l, &n),
               "nothing changed after the refusal");
    TEST_CHECK(witness_offsets_import(li, ni) == ESP_OK && s_writes == w + 1, "an identical import writes nothing");
    two_unmount();
}

void run_test_witness_offsets_store(void)
{
    test_validator_and_values();
    test_round_trip_and_one_write_per_change();
    test_write_failure_keeps_ram();
    test_bad_file_left_alone();
    test_invalidation_by_meaning();
    test_hook_never_loads();
    test_set_before_first_hook_is_adopted();
    test_import_entry_point();
}
