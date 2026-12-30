// Host tests for witness_offsets_store.c (docs/WITNESS_CONE.md WP8, sec 7.1 / 9.5): validator, file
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

/* The LIVE meaning stamp the store validates against: zones_config_witness_meaning() is stubbed in
 * test_backup_import.c (same executable) and reads this array. */
extern uint32_t g_bi_live_meaning[3];
#define s_live g_bi_live_meaning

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
    memset(s_live, 0, sizeof(s_live));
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

/* A zones save attempt: the live stamps become `m` and the hook reports them. */
static esp_err_t two_report(const uint32_t m[3])
{
    memcpy(s_live, m, sizeof(s_live));
    return witness_offsets_zones_changed(m, 3);
}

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
    t.zone[1].meaning = 9u;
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
    {   /* A1/A2: a tubed zone (tau > 0) carries the heat-work-series salt; tau 0 is the legacy hash bit for bit */
        const uint32_t bits = (uint32_t)(int32_t)lroundf(1.5f * 100.0f);
        for (int tubed = 0; tubed < 2; tubed++) {
            const uint16_t tau = tubed ? 30u : 0u;
            const uint8_t b[8] = { 7, 2, (uint8_t)(tau & 0xFFu), (uint8_t)(tau >> 8), (uint8_t)(bits & 0xFFu), (uint8_t)((bits >> 8) & 0xFFu), (uint8_t)((bits >> 16) & 0xFFu), (uint8_t)((bits >> 24) & 0xFFu) };
            uint32_t h = 2166136261u;
            for (int i = 0; i < 8; i++) { h ^= b[i]; h *= 16777619u; }
            const uint32_t got = witness_offsets_meaning_hash(7, 2, 1.5f, tau);
            TEST_CHECK(got == h, tubed ? "A1/A2: the plain meaning hash of a tubed zone is the pre-A1 hash (the TC-suspect stamp is untouched)" : "A1/A2: the plain meaning hash of an untubed zone is the pre-A1 hash");
            const uint32_t s = witness_offsets_series_salt(h);
            TEST_CHECK(s != h && s != 0u && witness_offsets_series_salt(0u) == 0u, "A1/A2: the witness-only salt changes a stamp, never yields 0, and keeps unknown (0) unknown");
        }
    }
    TEST_CHECK(witness_offsets_meaning_hash(7, 2, 0.0f, 30) == witness_offsets_meaning_hash(7, 2, -0.0f, 30),
               "-0.0 hashes like +0.0");
}

static void test_round_trip_and_one_write_per_change(void)
{
    TEST_SECTION("witness offsets: file round trip, one write per change");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps recorded");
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
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_store_start() == ESP_OK &&
                   witness_offsets_flush() == ESP_OK && s_writes == 3,
               "same stamps after a reboot clear nothing and write nothing");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.5f && n == 2, "zone 0 survives the reload");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -7.25f && n == 5, "zone 2 survives the reload");
    float sl[3];
    int sn[3];
    uint32_t sm[3];
    TEST_CHECK(witness_offsets_snapshot(sl, sn, sm) == 3 && sl[0] == 4.5f && sn[2] == 5 && sl[1] == 0.0f &&
                   sm[0] == kMeaning[0] && sm[2] == kMeaning[2],
               "snapshot reports the table and the meaning stamps");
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
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps recorded");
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
    TEST_SECTION("witness offsets: an unusable file is left untouched by load/flush; an explicit set copies it to .bad and replaces it (WP8b M-b)");
    two_mount_fresh();
    const uint8_t junk[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    TEST_CHECK(cfg_fs_write_atomic(WITNESS_OFFSETS_FILE_PATH, junk, sizeof(junk)) == ESP_OK, "setup: junk file");
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_store_start() != ESP_OK, "start reports the unusable file");
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "a bad file means no offsets");
    TEST_CHECK(!witness_offsets_dirty(), "load never marks the table dirty");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && s_writes == 0, "a flush writes nothing");
    uint8_t buf[200];
    size_t len = 0;
    TEST_CHECK(cfg_fs_read(WITNESS_OFFSETS_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(junk) &&
                   memcmp(buf, junk, sizeof(junk)) == 0,
               "the junk file is untouched");
    TEST_CHECK(witness_offsets_can_persist(), "a bad file does not block persisting (a restore needs this)");
    TEST_CHECK(witness_offsets_set(0, 2.0f, 1) == ESP_OK, "the explicit set overwrites the bad file");
    TEST_CHECK(cfg_fs_read(WITNESS_OFFSETS_BAD_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(junk) &&
                   memcmp(buf, junk, sizeof(junk)) == 0,
               "after one copy to witness_off.bad");
    witness_offsets_reset_for_test();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_store_start() == ESP_OK &&
                   witness_offsets_get(0, &l, &n) && l == 2.0f,
               "the file is good now");
    /* a restore (import) over a bad file */
    TEST_CHECK(cfg_fs_write_atomic(WITNESS_OFFSETS_FILE_PATH, junk, sizeof(junk)) == ESP_OK, "junk again");
    witness_offsets_reset_for_test();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    const float li[3] = { 0.0f, 3.0f, 0.0f };
    const int ni[3] = { 0, 1, 0 };
    const uint32_t mi[3] = { 0u, kMeaning[1], 0u };
    TEST_CHECK(witness_offsets_import(li, ni, mi, NULL) == ESP_OK && witness_offsets_get(1, &l, &n) && l == 3.0f,
               "import overwrites a bad file");
    two_unmount();
}

static void test_newer_version_not_overwritten_by_load_or_flush(void)
{
    TEST_SECTION("witness offsets: a newer-version file is not overwritten by load or flush; an explicit write keeps it as .bad (WP8b M-b)");
    two_mount_fresh();
    witness_offsets_blob_t nb;
    memset(&nb, 0, sizeof(nb));
    nb.version = WITNESS_OFFSETS_VERSION + 1;
    nb.zone_count = WITNESS_OFFSETS_MAX_ZONES;
    uint8_t file[4 + sizeof(nb)];
    memset(file, 0, sizeof(file));
    file[0] = 9; /* rev */
    memcpy(file + 4, &nb, sizeof(nb));
    TEST_CHECK(cfg_fs_write_atomic(WITNESS_OFFSETS_FILE_PATH, file, sizeof(file)) == ESP_OK, "setup: a newer build's file");
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_store_start() != ESP_OK, "start: unusable");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty() && s_writes == 0, "load + flush write nothing");
    TEST_CHECK(witness_offsets_clear_all() == ESP_OK, "an explicit clear_all of an empty table changes nothing");
    TEST_CHECK(s_writes == 0, "still no write (nothing to clear)");
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_OK && s_writes == 1, "an explicit set writes");
    uint8_t buf[200];
    size_t len = 0;
    TEST_CHECK(cfg_fs_read(WITNESS_OFFSETS_BAD_FILE_PATH, buf, sizeof(buf), &len) == ESP_OK && len == sizeof(file) &&
                   memcmp(buf, file, sizeof(file)) == 0,
               "the newer file survives as witness_off.bad");
    two_unmount();
}

static void test_read_error_never_wipes(void)
{
    TEST_SECTION("witness offsets: a read/open error never counts as an unusable file: unread, serves nothing, writes nothing (WP8b M-b)");
    two_mount_fresh();
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", TWO_SCRATCH_BASE, WITNESS_OFFSETS_FILE_PATH);
    TWO_MKDIR(path);
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    for (int i = 0; i < 6; i++) {
        TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_ERR_INVALID_STATE && !s_started && !s_file_bad,
                   "every attempt stays unread, never marked bad");
    }
    TEST_CHECK(witness_offsets_flush() != ESP_OK && !witness_offsets_can_persist() && s_writes == 0, "no write, cannot persist");
    TWO_RMDIR(path);
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_OK && s_started && !s_file_bad, "after the error clears the store works");
    two_unmount();
}

static void test_clear_all_pending_before_first_read(void)
{
    TEST_SECTION("witness offsets: clear_all before the file was read is held pending and applied by the first read (WP8b M-a)");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 4.0f, 2) == ESP_OK && witness_offsets_set(2, -8.0f, 3) == ESP_OK,
               "setup: two learned zones on file");
    witness_offsets_reset_for_test();
    cfg_fs_deinit(); /* reboot with cfg_fs not mounted */
    TEST_CHECK(witness_offsets_clear_all() == ESP_ERR_INVALID_STATE && !s_started, "clear_all on an unread store reports it and goes pending");
    TEST_CHECK(cfg_fs_init(TWO_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty(), "the first read applies the pending clear and persists it");
    float l = 0;
    int n = 0;
    witness_offsets_reset_for_test();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_store_start() == ESP_OK &&
                   !witness_offsets_get(0, &l, &n) && !witness_offsets_get(2, &l, &n),
               "the file holds nothing");
    two_unmount();
}

static void test_wp8b_hash_quantisation_and_validator(void)
{
    TEST_SECTION("witness offsets: calibration quantised to 0.01 C in the stamp (L2); n > 0 needs a stamp in a blob (L4)");
    TEST_CHECK(witness_offsets_meaning_hash(7, 2, 1.004f, 30) == witness_offsets_meaning_hash(7, 2, 1.0041f, 30),
               "1.004 and 1.0041 are the same stamp");
    TEST_CHECK(witness_offsets_meaning_hash(7, 2, 1.00f, 30) != witness_offsets_meaning_hash(7, 2, 1.02f, 30),
               "1.00 and 1.02 differ");
    witness_offsets_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = WITNESS_OFFSETS_VERSION;
    b.zone_count = WITNESS_OFFSETS_MAX_ZONES;
    b.zone[0].l = 1.0f;
    b.zone[0].n = 1;
    b.zone[0].meaning = 0u;
    TEST_CHECK(!witness_offsets_blob_validate(&b, sizeof(b)), "n > 0 with meaning 0 is refused");
    b.zone[0].meaning = 5u;
    TEST_CHECK(witness_offsets_blob_validate(&b, sizeof(b)), "n > 0 with a stamp passes");
}

static int s_requests;
static void two_flush_requester(void)
{
    s_requests++;
}

static void test_wp8b_set_ex_and_retry(void)
{
    TEST_SECTION("witness offsets: set_ex reports RAM-changed-but-write-failed and queues a flush retry (WP8b M3)");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    witness_offsets_set_flush_requester(two_flush_requester);
    s_requests = 0;
    bool ram = true;
    TEST_CHECK(witness_offsets_set_ex(0, 3.0f, 1, &ram) == ESP_OK && ram && s_requests == 0, "good write: changed, no retry");
    TEST_CHECK(witness_offsets_set_ex(0, 3.0f, 1, &ram) == ESP_OK && !ram, "identical value: nothing changed");
    s_live[2] = 0u;
    TEST_CHECK(witness_offsets_set_ex(2, 3.0f, 1, &ram) == ESP_ERR_INVALID_STATE && !ram && s_requests == 0,
               "unknown stamp: refused, RAM untouched, no retry");
    s_live[2] = kMeaning[2];
    pref_cfg_fs_set_write_fn(two_failing_write);
    esp_err_t e = witness_offsets_set_ex(1, 9.0f, 1, &ram);
    TEST_CHECK(e != ESP_OK && ram, "failed write: error AND ram_changed");
    TEST_CHECK(s_requests == 1 && witness_offsets_dirty(), "a flush retry was queued and the table stays dirty");
    e = witness_offsets_clear_all();
    TEST_CHECK(e != ESP_OK && s_requests == 2, "a failed clear_all queues a retry too");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n) && !witness_offsets_get(1, &l, &n), "clear_all cleared the RAM table");
    pref_cfg_fs_set_write_fn(two_counting_write);
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty(), "the retry persists the clear");
    witness_offsets_reset_for_test();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_store_start() == ESP_OK && !witness_offsets_get(0, &l, &n),
               "the file holds nothing");
    two_unmount();
}

static void test_import_skips_unknown_stamp_zone_only(void)
{
    TEST_SECTION("witness offsets: import skips only the zone whose stamp is unknown (WP8b LOW-4)");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    const float li[3] = { 5.0f, 6.0f, 7.0f };
    const int ni[3] = { 1, 1, 1 };
    s_live[1] = 0u; /* zone 1: no TC / J7 values pending */
    uint32_t cleared = 0;
    TEST_CHECK(witness_offsets_import(li, ni, kMeaning, &cleared) == ESP_OK && cleared == 0x2u, "zone 1 skipped, reported");
    float l = 0;
    int n = 0;
    s_live[1] = kMeaning[1];
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 5.0f && witness_offsets_get(2, &l, &n) && l == 7.0f && !witness_offsets_get(1, &l, &n),
               "zones 0 and 2 imported, zone 1 not");
    two_unmount();
}

static void test_wp8b_gone_zones_and_mask0(void)
{
    TEST_SECTION("witness offsets: a disabled (gone) zone loses its offset; clear_all clears every zone (WP8b M1)");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_OK && witness_offsets_set(2, 2.0f, 2) == ESP_OK, "two learned");
    TEST_CHECK(witness_offsets_zones_changed_ex(kMeaning, 3, 0x4u) == ESP_OK && witness_offsets_dirty(), "zone 2 gone: cleared");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(0, &l, &n) && !witness_offsets_get(2, &l, &n), "zone 0 kept, zone 2 lost it");
    TEST_CHECK(witness_offsets_zones_changed_ex(kMeaning, 3, 0u) == ESP_OK && !witness_offsets_get(2, &l, &n),
               "re-enabled: it does not come back");
    TEST_CHECK(witness_offsets_flush() == ESP_OK, "persist");
    TEST_CHECK(witness_offsets_clear_all() == ESP_OK && !witness_offsets_get(0, &l, &n), "clear_all clears zone 0");
    witness_offsets_reset_for_test();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_store_start() == ESP_OK && !witness_offsets_get(0, &l, &n),
               "and it reached the file");
    /* mask-0 zone: the live stamp is unknown (0): set refuses */
    s_live[1] = 0u;
    TEST_CHECK(witness_offsets_set(1, 1.0f, 1) == ESP_ERR_INVALID_STATE, "a zone with no TC refuses set");
    two_unmount();
}

static void test_invalidation_by_meaning(void)
{
    TEST_SECTION("witness offsets: a changed meaning stamp clears that zone only; the hook is RAM-only, the flush persists");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps recorded");
    TEST_CHECK(witness_offsets_set(0, 4.0f, 2) == ESP_OK && witness_offsets_set(1, -6.0f, 3) == ESP_OK &&
                   witness_offsets_set(2, 8.0f, 1) == ESP_OK,
               "three zones learned");
    int w = s_writes;
    TEST_CHECK(two_report(kMeaning) == ESP_OK && !witness_offsets_dirty() &&
                   witness_offsets_flush() == ESP_OK && s_writes == w,
               "an unchanged zones save marks nothing and writes nothing");
    uint32_t changed[3] = { kMeaning[0], kMeaning[1] + 1u, kMeaning[2] };
    TEST_CHECK(two_report(changed) == ESP_OK, "zone 1 calibration changed");
    TEST_CHECK(s_writes == w, "the hook itself wrote nothing (no file I/O in the hook)");
    TEST_CHECK(witness_offsets_dirty(), "the clear is marked dirty");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(1, &l, &n), "zone 1 already lost its offset in RAM");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.0f && n == 2, "zone 0 keeps its offset");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == 8.0f && n == 1, "zone 2 keeps its offset");
    witness_offsets_reset_for_test(); /* a reboot BEFORE the deferred persist: the file still holds zone 1 */
    TEST_CHECK(two_report(changed) == ESP_OK && witness_offsets_store_start() == ESP_OK,
               "reboot before the flush: start reconciles the stamps");
    TEST_CHECK(!witness_offsets_get(1, &l, &n), "the stale file entry is never served");
    TEST_CHECK(witness_offsets_dirty(), "and the clear is pending again");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty() && s_writes == w + 1,
               "the deferred persist happens: one write");
    witness_offsets_reset_for_test();
    TEST_CHECK(two_report(changed) == ESP_OK && witness_offsets_store_start() == ESP_OK,
               "reboot after the deferred persist");
    TEST_CHECK(!witness_offsets_get(1, &l, &n) && !witness_offsets_dirty(), "the clear survived the reboot");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.0f, "zone 0 still there after the reboot");
    TEST_CHECK(witness_offsets_set(1, 2.0f, 1) == ESP_OK, "relearn zone 1 under the new stamp");
    TEST_CHECK(two_report(changed) == ESP_OK && witness_offsets_get(1, &l, &n) && l == 2.0f,
               "the relearned value matches the current stamp and stays");
    /* A failed deferred write leaves it dirty and never serves the old value. */
    pref_cfg_fs_set_write_fn(two_failing_write);
    uint32_t again[3] = { kMeaning[0] + 5u, changed[1], changed[2] };
    TEST_CHECK(two_report(again) == ESP_OK, "the hook itself cannot fail on I/O");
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
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 5.0f, 1) == ESP_OK,
               "setup: a learned zone on file");
    witness_offsets_reset_for_test();
    uint32_t changed[3] = { kMeaning[0] + 1u, kMeaning[1], kMeaning[2] };
    TEST_CHECK(two_report(changed) == ESP_OK, "hook before start");
    TEST_CHECK(!s_started && !witness_offsets_dirty(), "the hook did not load the file");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "nothing is served before start");
    TEST_CHECK(witness_offsets_store_start() == ESP_OK && s_started, "start loads");
    TEST_CHECK(witness_offsets_dirty() && !witness_offsets_get(0, &l, &n), "start applied the earlier stamps");
    two_unmount();
}

static void test_unknown_stamp_serves_and_accepts_nothing(void)
{
    TEST_SECTION("witness offsets: an unknown live stamp (0) serves nothing and refuses set/import");
    two_mount_fresh();
    TEST_CHECK(witness_offsets_set(0, 6.0f, 2) == ESP_ERR_INVALID_STATE, "set refused: no stamp known yet");
    const float li[3] = { 0.0f, 3.0f, 0.0f };
    const int ni[3] = { 0, 1, 0 };
    const uint32_t mi[3] = { 0u, kMeaning[1], 0u };
    uint32_t skipped = 0;
    TEST_CHECK(witness_offsets_import(li, ni, mi, &skipped) == ESP_OK && (skipped & 0x2u),
               "WP8b LOW-4: import skips the zone whose stamp is unknown (no all-or-nothing refusal)");
    TEST_CHECK(s_writes == 0 && !witness_offsets_dirty(), "nothing was written or marked");
    TEST_CHECK(witness_offsets_set(0, 0.0f, 0) == ESP_OK, "clearing needs no stamp");
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 6.0f, 2) == ESP_OK, "set works once stamped");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(0, &l, &n), "served while the stamp is known");
    s_live[0] = 0u; /* the stamp becomes unknown */
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "an entry is NOT served while the live stamp is unknown");
    two_unmount();
}

static void test_live_stamp_refuses_unsaved_meaning_change(void)
{
    TEST_SECTION("witness offsets: a zone meaning change that never reached a successful save still refuses the offset");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 4.0f, 2) == ESP_OK, "learned under stamp A");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(0, &l, &n), "served");
    s_live[0] = kMeaning[0] + 7u; /* calibration changed in RAM; the save failed so the hook never ran */
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "a changed live meaning refuses the stale offset");
    TEST_CHECK(witness_offsets_get(0, NULL, NULL) == false, "also with NULL outputs");
    s_live[0] = kMeaning[0]; /* the change was reverted: the same entry is valid again */
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.0f, "reverting the change serves the entry again");
    s_live[0] = kMeaning[0] + 7u;
    const uint32_t cur[3] = { s_live[0], kMeaning[1], kMeaning[2] };
    TEST_CHECK(two_report(cur) == ESP_OK && witness_offsets_dirty(), "the hook after the attempt clears and marks dirty");
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "still refused");
    two_unmount();
}

static void test_unmounted_at_boot_never_overwrites(void)
{
    TEST_SECTION("witness offsets: cfg_fs unmounted at boot, mounted later: the file is read first, never overwritten");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 4.0f, 2) == ESP_OK &&
                   witness_offsets_set(2, -8.0f, 3) == ESP_OK,
               "setup: two learned zones on file");
    witness_offsets_reset_for_test(); /* reboot ... */
    cfg_fs_deinit();                  /* ... with cfg_fs not mounted */
    TEST_CHECK(witness_offsets_store_start() == ESP_ERR_INVALID_STATE && !s_started, "start reports it and stays unstarted");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "nothing served");
    TEST_CHECK(!witness_offsets_ready(), "ready is false while the file was never read (get reports nothing, not no-offset)");
    int w = s_writes;
    TEST_CHECK(witness_offsets_set(1, 1.0f, 1) == ESP_ERR_INVALID_STATE && s_writes == w, "set refused, no write");
    TEST_CHECK(witness_offsets_flush() == ESP_ERR_INVALID_STATE && s_writes == w, "flush refused, no write");
    TEST_CHECK(!witness_offsets_can_persist(), "cannot persist while unmounted");
    TEST_CHECK(cfg_fs_init(TWO_SCRATCH_BASE, NULL) == ESP_OK, "cfg_fs mounts later");
    TEST_CHECK(witness_offsets_set(1, 1.0f, 1) == ESP_OK && s_started, "set reads the file first, then writes");
    TEST_CHECK(witness_offsets_ready(), "ready after the real read");
    witness_offsets_reset_for_test();
    TEST_CHECK(witness_offsets_store_start() == ESP_OK, "reboot, mounted");
    TEST_CHECK(witness_offsets_get(0, &l, &n) && l == 4.0f && n == 2, "zone 0 from the original file survived");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -8.0f && n == 3, "zone 2 from the original file survived");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 1.0f, "and the new zone is there");
    /* flush retries the read too */
    witness_offsets_reset_for_test();
    cfg_fs_deinit();
    TEST_CHECK(witness_offsets_flush() == ESP_ERR_INVALID_STATE, "flush while unmounted");
    TEST_CHECK(cfg_fs_init(TWO_SCRATCH_BASE, NULL) == ESP_OK && witness_offsets_flush() == ESP_OK && s_started,
               "flush after the mount reads the file");
    two_unmount();
}

static void test_transient_read_error_is_not_a_bad_file(void)
{
    TEST_SECTION("witness offsets: a transient read error stays unstarted and retries; it never marks the file bad");
    two_mount_fresh();
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", TWO_SCRATCH_BASE, WITNESS_OFFSETS_FILE_PATH);
    TWO_MKDIR(path); /* opening a directory as the file fails with something other than NOT_FOUND */
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps");
    TEST_CHECK(witness_offsets_store_start() == ESP_ERR_INVALID_STATE && !s_started && !s_file_bad,
               "start: unstarted, not bad");
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_ERR_INVALID_STATE && s_writes == 0, "set refused, no write");
    TWO_RMDIR(path);
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_OK && s_started && !s_file_bad, "after the error clears, set works");
    two_unmount();
}

static esp_err_t two_racing_write(const char *rel_path, const void *data, size_t len)
{
    s_writes++;
    esp_err_t e = cfg_fs_write_atomic(rel_path, data, len);
    portENTER_CRITICAL(&s_mux); /* another task changes the table during the commit */
    s_zone[1].l = 7.0f;
    s_zone[1].n = 1;
    s_zone[1].meaning = kMeaning[1];
    mark_dirty_locked();
    portEXIT_CRITICAL(&s_mux);
    return e;
}

static void test_dirty_flag_survives_change_during_commit(void)
{
    TEST_SECTION("witness offsets: a change made during the commit stays dirty (generation counter)");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 4.0f, 2) == ESP_OK, "setup");
    portENTER_CRITICAL(&s_mux);
    s_zone[0].l = 5.0f; /* make the table dirty for the flush */
    mark_dirty_locked();
    portEXIT_CRITICAL(&s_mux);
    pref_cfg_fs_set_write_fn(two_racing_write);
    TEST_CHECK(witness_offsets_flush() == ESP_OK, "the flush commits");
    TEST_CHECK(witness_offsets_dirty(), "the change made during the commit is still dirty");
    pref_cfg_fs_set_write_fn(two_counting_write);
    TEST_CHECK(witness_offsets_flush() == ESP_OK && !witness_offsets_dirty(), "the next flush persists it");
    witness_offsets_reset_for_test();
    TEST_CHECK(witness_offsets_store_start() == ESP_OK, "reload");
    float l = 0;
    int n = 0;
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 7.0f, "the racing change reached the file");
    two_unmount();
}

static void test_boot_order_and_autosave_flush(void)
{
    TEST_SECTION("witness offsets: nvs_load boot order (start, hook, flush) and the autosave flush");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 4.0f, 2) == ESP_OK &&
                   witness_offsets_set(1, 5.0f, 1) == ESP_OK,
               "setup: two learned zones");
    /* boot 1: same zones */
    witness_offsets_reset_for_test();
    int w = s_writes;
    TEST_CHECK(witness_offsets_store_start() == ESP_OK && two_report(kMeaning) == ESP_OK && witness_offsets_flush() == ESP_OK &&
                   s_writes == w,
               "unchanged zones: no write at boot");
    /* a zone changed while the board was off: boot order start -> hook -> flush clears and persists once */
    witness_offsets_reset_for_test();
    const uint32_t moved[3] = { kMeaning[0], kMeaning[1] + 3u, kMeaning[2] };
    TEST_CHECK(witness_offsets_store_start() == ESP_OK && two_report(moved) == ESP_OK && witness_offsets_dirty(),
               "start then hook: the clear is pending");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && s_writes == w + 1 && !witness_offsets_dirty(), "boot flush: one write");
    /* a later zones save (hook) and the autosave job's flush */
    const uint32_t moved2[3] = { kMeaning[0] + 9u, moved[1], moved[2] };
    TEST_CHECK(two_report(moved2) == ESP_OK && witness_offsets_dirty() && s_writes == w + 1, "hook is RAM only");
    TEST_CHECK(witness_offsets_flush() == ESP_OK && s_writes == w + 2 && !witness_offsets_dirty(), "autosave flush: one write");
    witness_offsets_reset_for_test();
    TEST_CHECK(witness_offsets_store_start() == ESP_OK && two_report(moved2) == ESP_OK && !witness_offsets_dirty(),
               "both clears reached the file");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n) && !witness_offsets_get(1, &l, &n), "nothing is served");
    two_unmount();
}

static void test_factory_erase_under_the_lock(void)
{
    TEST_SECTION("witness offsets: the factory-reset erase deletes the file and the RAM table under the save lock");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK && witness_offsets_set(0, 4.0f, 2) == ESP_OK, "setup");
    portENTER_CRITICAL(&s_mux);
    mark_dirty_locked();
    portEXIT_CRITICAL(&s_mux);
    TEST_CHECK(witness_offsets_erase_for_reset() == ESP_OK, "erase");
    uint8_t buf[64];
    size_t len = 0;
    TEST_CHECK(cfg_fs_read(WITNESS_OFFSETS_FILE_PATH, buf, sizeof(buf), &len) == ESP_ERR_NOT_FOUND, "file gone");
    int w = s_writes;
    TEST_CHECK(witness_offsets_flush() == ESP_OK && s_writes == w, "a following flush does not recreate it");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "RAM table cleared");
    two_unmount();
}

static void test_import_entry_point(void)
{
    TEST_SECTION("witness offsets: import replaces every zone in one write, refuses bad values whole, keeps only matching stamps");
    two_mount_fresh();
    TEST_CHECK(two_report(kMeaning) == ESP_OK, "stamps recorded");
    TEST_CHECK(witness_offsets_set(0, 1.0f, 1) == ESP_OK, "an existing offset");
    int w = s_writes;
    const float li[3] = { 0.0f, 12.0f, -50.0f };
    const int ni[3] = { 0, 4, 9 };
    uint32_t cleared = 99;
    TEST_CHECK(witness_offsets_import(li, ni, kMeaning, &cleared) == ESP_OK && s_writes == w + 1 && cleared == 0u, "one write");
    float l = 0;
    int n = 0;
    TEST_CHECK(!witness_offsets_get(0, &l, &n), "zone 0 cleared by n 0");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 12.0f && n == 4, "zone 1 imported");
    TEST_CHECK(witness_offsets_get(2, &l, &n) && l == -50.0f && n == 9, "zone 2 imported at the hard limit");
    const float bad[3] = { 5.0f, 50.5f, 0.0f };
    const int nb[3] = { 1, 1, 0 };
    TEST_CHECK(witness_offsets_import(bad, nb, kMeaning, NULL) == ESP_ERR_INVALID_ARG, "one bad zone refuses the whole import");
    TEST_CHECK(witness_offsets_get(1, &l, &n) && l == 12.0f && !witness_offsets_get(0, &l, &n),
               "nothing changed after the refusal");
    TEST_CHECK(witness_offsets_import(li, ni, kMeaning, NULL) == ESP_OK && s_writes == w + 1, "an identical import writes nothing");
    /* stamps: zone 1's backup stamp differs from the live one, zone 2 has none (old backup) */
    const uint32_t bm[3] = { 0u, kMeaning[1] + 1u, 0u };
    TEST_CHECK(witness_offsets_import(li, ni, bm, &cleared) == ESP_OK && cleared == 0x6u, "zones 1 and 2 reported cleared");
    TEST_CHECK(!witness_offsets_get(1, &l, &n) && !witness_offsets_get(2, &l, &n), "mismatching offsets are cleared, not imported");
    TEST_CHECK(witness_offsets_import(li, ni, NULL, &cleared) == ESP_OK && cleared == 0x6u, "NULL stamps clear everything learned");
    two_unmount();
}

void run_test_witness_offsets_store(void)
{
    test_validator_and_values();
    test_round_trip_and_one_write_per_change();
    test_write_failure_keeps_ram();
    test_bad_file_left_alone();
    test_newer_version_not_overwritten_by_load_or_flush();
    test_read_error_never_wipes();
    test_clear_all_pending_before_first_read();
    test_wp8b_hash_quantisation_and_validator();
    test_wp8b_set_ex_and_retry();
    test_import_skips_unknown_stamp_zone_only();
    test_wp8b_gone_zones_and_mask0();
    test_invalidation_by_meaning();
    test_hook_never_loads();
    test_unknown_stamp_serves_and_accepts_nothing();
    test_live_stamp_refuses_unsaved_meaning_change();
    test_unmounted_at_boot_never_overwrites();
    test_transient_read_error_is_not_a_bad_file();
    test_dirty_flag_survives_change_during_commit();
    test_boot_order_and_autosave_flush();
    test_factory_erase_under_the_lock();
    test_import_entry_point();
}
