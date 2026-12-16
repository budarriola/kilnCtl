// Host tests for witness_run_store.c (WP10, docs/WITNESS_CONE_PLAN.md sec 7.2): ring validator, insert / find, ring wrap, the file round trip, a corrupt
// or foreign file reading as empty (and being replaced by the next write), and a run id that does not match. The driver is #included (static state,
// same convention as test_witness_offsets_store.c).
#ifdef _WIN32
#include <direct.h>
#define TWR_RMDIR(p) _rmdir(p)
#define TWR_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define TWR_RMDIR(p) rmdir(p)
#define TWR_MKDIR(p) mkdir((p), 0755)
#endif

#include <stdio.h>
#include <string.h>

#include "test_common.h"

#include "cfg_fs.h"
#include "pref_cfg_fs.h"

#include "../drivers/persist/witness_run_store.c"

#define TWR_SCRATCH_BASE "cfg_fs_test_witness_runs"

static void twr_clean(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", TWR_SCRATCH_BASE, WITNESS_RUN_STORE_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", TWR_SCRATCH_BASE, WITNESS_RUN_STORE_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", TWR_SCRATCH_BASE);
    TWR_RMDIR(path);
    TWR_RMDIR(TWR_SCRATCH_BASE);
}

static void twr_mount_fresh(void)
{
    cfg_fs_deinit();
    twr_clean();
    TWR_MKDIR(TWR_SCRATCH_BASE);
    pref_cfg_fs_reset_write_fn_for_test();
    TEST_CHECK(cfg_fs_init(TWR_SCRATCH_BASE, NULL) == ESP_OK, "setup: the scratch cfg mounts");
}

static void twr_unmount(void)
{
    pref_cfg_fs_reset_write_fn_for_test();
    cfg_fs_deinit();
    twr_clean();
}

static witness_tc_sum_t twr_sum(float behind1, float ahead2)
{
    witness_tc_sum_t s;
    memset(&s, 0, sizeof(s));
    s.reason[1] = 1u;
    s.behind_c[1] = behind1;
    s.reason[2] = 2u;
    s.ahead_c[2] = ahead2;
    s.lbehind_c[0] = 3.5f;
    s.differ = true;
    s.differ_c = 41.0f;
    return s;
}

static void test_ring_pure(void)
{
    TEST_SECTION("witness run ring: insert, find, wrap, id mismatch");
    witness_run_ring_t r;
    witness_run_ring_init(&r);
    TEST_CHECK(witness_run_ring_validate(&r, sizeof(r)), "an empty ring validates");
    const witness_tc_sum_t a = twr_sum(14.3f, 22.0f);
    TEST_CHECK(witness_run_ring_insert(&r, 5, 1000u, &a) && r.count == 1, "insert one");
    witness_tc_sum_t out;
    TEST_CHECK(witness_run_ring_find(&r, 5, 1000u, &out), "found by (profile, started)");
    TEST_CHECK(out.reason[1] == 1u && out.reason[2] == 2u && out.behind_c[1] > 14.2f && out.behind_c[1] < 14.4f && out.ahead_c[2] > 21.9f &&
                   out.ahead_c[2] < 22.1f && out.lbehind_c[0] > 3.4f && out.differ && out.differ_c > 40.9f,
               "the summary round trips (tenths of a degree)");
    TEST_CHECK(!witness_run_ring_find(&r, 6, 1000u, &out), "a different profile id never matches");
    TEST_CHECK(!witness_run_ring_find(&r, 5, 1001u, &out), "a different run start never matches");
    TEST_CHECK(!witness_run_ring_find(&r, 5, 0u, &out), "start 0 (no clock) never matches");
    TEST_CHECK(!witness_run_ring_insert(&r, 5, 0u, &a), "a run without a clock is not stored");
    for (uint32_t i = 1; i <= 10; i++) witness_run_ring_insert(&r, 5, 2000u + i, &a);
    TEST_CHECK(r.count == WITNESS_RUN_STORE_RING, "the ring holds at most 8 runs");
    TEST_CHECK(r.e[0].started_unix_s == 2010u && r.e[7].started_unix_s == 2003u, "newest first, oldest dropped on wrap");
    TEST_CHECK(!witness_run_ring_find(&r, 5, 1000u, &out) && !witness_run_ring_find(&r, 5, 2002u, &out) && witness_run_ring_find(&r, 5, 2003u, &out),
               "the dropped runs are gone, the eighth newest is kept");
    TEST_CHECK(witness_run_ring_validate(&r, sizeof(r)), "a full ring validates");
    const witness_tc_sum_t b = twr_sum(30.0f, 0.0f);
    witness_run_ring_insert(&r, 5, 2005u, &b);
    TEST_CHECK(r.count == WITNESS_RUN_STORE_RING && r.e[0].started_unix_s == 2005u && witness_run_ring_find(&r, 5, 2005u, &out) && out.behind_c[1] > 29.9f,
               "the same run replaces its entry (no duplicate), and moves to the front");
    witness_run_ring_t q;
    witness_run_ring_init(&q);
    witness_run_ring_insert(&q, 5, 3000u, &a);
    witness_run_ring_insert(&q, 5, 3001u, &a);
    witness_run_ring_insert(&q, 5, 3000u, &b);
    TEST_CHECK(q.count == 2 && q.e[0].started_unix_s == 3000u && q.e[1].started_unix_s == 3001u, "a repeated run on a part-filled ring leaves two entries, not three");
}

static void test_validator(void)
{
    TEST_SECTION("witness run ring: the validator refuses every malformed image");
    witness_run_ring_t r;
    witness_run_ring_init(&r);
    const witness_tc_sum_t a = twr_sum(1.0f, 2.0f);
    witness_run_ring_insert(&r, 1, 77u, &a);
    TEST_CHECK(witness_run_ring_validate(&r, sizeof(r)), "baseline validates");
    TEST_CHECK(!witness_run_ring_validate(&r, sizeof(r) - 1) && !witness_run_ring_validate(NULL, sizeof(r)), "wrong size / NULL refused");
    witness_run_ring_t t = r;
    t.magic ^= 1u;
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "bad magic refused");
    t = r;
    t.version = 2;
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "unknown version refused");
    t = r;
    t.count = WITNESS_RUN_STORE_RING + 1;
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "count over the ring refused");
    t = r;
    t.e[0].behind10[0] = -1;
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "a negative excess refused");
    t = r;
    t.e[0].ahead10[3] = (int16_t)(WITNESS_RUN_STORE_MAX_C10 + 1);
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "an absurd excess refused");
    t = r;
    t.e[0].started_unix_s = 0;
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "a used entry without a start refused");
    t = r;
    t.e[3].used = 1;
    TEST_CHECK(!witness_run_ring_validate(&t, sizeof(t)), "stray bytes in an unused slot refused");
}

static void test_file(void)
{
    TEST_SECTION("witness run store: file round trip, corrupt file reads empty and is replaced, unmounted is a safe empty state");
    twr_unmount();
    const witness_tc_sum_t a = twr_sum(14.3f, 22.0f);
    witness_tc_sum_t out;
    TEST_CHECK(!witness_run_store_get(5, 1000u, &out), "an unmounted cfg reads as empty");
    twr_mount_fresh();
    TEST_CHECK(!witness_run_store_get(5, 1000u, &out), "a missing file reads as empty");
    TEST_CHECK(witness_run_store_record(5, 1000u, &a) == ESP_OK, "record writes the file");
    TEST_CHECK(witness_run_store_get(5, 1000u, &out) && out.reason[1] == 1u && out.behind_c[1] > 14.2f, "the file round trips");
    TEST_CHECK(witness_run_store_record(5, 1001u, &a) == ESP_OK && witness_run_store_get(5, 1000u, &out) && witness_run_store_get(5, 1001u, &out), "a second run is added next to the first");
    TEST_CHECK(!witness_run_store_get(5, 1002u, &out) && !witness_run_store_get(6, 1000u, &out), "a run id that does not match returns nothing");
    /* corrupt the file: same rev prefix, garbage payload */
    uint8_t junk[sizeof(witness_run_ring_t)];
    memset(junk, 0xA5, sizeof(junk));
    TEST_CHECK(pref_cfg_fs_commit(WITNESS_RUN_STORE_FILE_PATH, junk, sizeof(junk), 99u, "test") == ESP_OK, "setup: a corrupt file of the right size");
    TEST_CHECK(!witness_run_store_get(5, 1000u, &out), "a corrupt file reads as empty");
    TEST_CHECK(witness_run_store_record(5, 3000u, &a) == ESP_OK && witness_run_store_get(5, 3000u, &out) && !witness_run_store_get(5, 1000u, &out),
               "the next write replaces a corrupt file with a fresh ring");
    uint8_t shortb[7] = {1, 2, 3, 4, 5, 6, 7};
    TEST_CHECK(pref_cfg_fs_commit(WITNESS_RUN_STORE_FILE_PATH, shortb, sizeof(shortb), 200u, "test") == ESP_OK && !witness_run_store_get(5, 3000u, &out),
               "a short file reads as empty");
    TEST_CHECK(witness_run_store_erase() == ESP_OK && !witness_run_store_get(5, 3000u, &out), "erase removes the file");
    // a firing-history slot delete takes that profile's summaries with it and leaves the others
    TEST_CHECK(witness_run_store_record(5, 4000u, &a) == ESP_OK && witness_run_store_record(6, 4000u, &a) == ESP_OK && witness_run_store_record(5, 4001u, &a) == ESP_OK,
               "setup: runs of two profiles");
    TEST_CHECK(witness_run_store_erase_profile(5) == ESP_OK, "erase_profile succeeds");
    TEST_CHECK(!witness_run_store_get(5, 4000u, &out) && !witness_run_store_get(5, 4001u, &out) && witness_run_store_get(6, 4000u, &out), "profile 5's entries are gone, profile 6's remain");
    uint32_t rev_a = 0, rev_b = 0;
    size_t l = 0;
    witness_run_ring_t chk;
    (void)pref_cfg_fs_load_var_checked(WITNESS_RUN_STORE_FILE_PATH, &chk, sizeof(chk), &l, &rev_a);
    TEST_CHECK(witness_run_store_erase_profile(5) == ESP_OK, "erase_profile of a profile with no entries is fine");
    (void)pref_cfg_fs_load_var_checked(WITNESS_RUN_STORE_FILE_PATH, &chk, sizeof(chk), &l, &rev_b);
    TEST_CHECK(rev_a == rev_b, "and writes nothing");
    witness_run_ring_t *whole = witness_run_store_load();
    TEST_CHECK(whole != NULL && whole->count == 1 && witness_run_ring_find(whole, 6, 4000u, &out), "load returns the whole ring in one go");
    free(whole);
    twr_unmount();
}

static void test_remove_profile(void)
{
    TEST_SECTION("witness run ring: removing a profile keeps the others in order and zeroes the tail");
    witness_run_ring_t r;
    witness_run_ring_init(&r);
    const witness_tc_sum_t a = twr_sum(14.3f, 22.0f);
    witness_run_ring_insert(&r, 5, 100u, &a);
    witness_run_ring_insert(&r, 6, 101u, &a);
    witness_run_ring_insert(&r, 5, 102u, &a);
    witness_run_ring_insert(&r, 7, 103u, &a);
    TEST_CHECK(witness_run_ring_remove_profile(&r, 5) == 2 && r.count == 2 && r.e[0].started_unix_s == 103u && r.e[1].started_unix_s == 101u, "two removed, order kept");
    TEST_CHECK(witness_run_ring_validate(&r, sizeof(r)), "the result still validates (the tail is zeroed)");
    TEST_CHECK(witness_run_ring_remove_profile(&r, 9) == 0 && r.count == 2, "an absent profile removes nothing");
}

static void test_items_json(void)
{
    TEST_SECTION("witness run store: the summary JSON is a bounded array and an empty run is []");
    char buf[512];
    witness_tc_sum_t none;
    memset(&none, 0, sizeof none);
    TEST_CHECK(witness_run_store_items_json(&none, buf, sizeof buf) == 2u && strcmp(buf, "[]") == 0, "nothing flagged is []");
    const witness_tc_sum_t a = twr_sum(14.3f, 22.0f);
    const size_t n = witness_run_store_items_json(&a, buf, sizeof buf);
    TEST_CHECK(n == strlen(buf) && buf[0] == '[' && buf[n - 1] == ']' && strstr(buf, "\"zone\":1") != NULL && strstr(buf, "\"excess_c\":14.3") != NULL, "a flagged zone is listed with its excess");
    char tiny[4];
    const size_t m = witness_run_store_items_json(&a, tiny, sizeof tiny);
    TEST_CHECK(m < sizeof tiny && strlen(tiny) == m, "a small buffer is never overrun and stays NUL terminated");
}

void run_test_witness_run_store(void)
{
    test_items_json();
    test_remove_profile();
    test_ring_pure();
    test_validator();
    test_file();
}
