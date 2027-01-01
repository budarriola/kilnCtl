// Host tests for App/drivers/persist/setup_wizard_progress.c -- the whole-
// kiln setup wizard's thin, versioned NVS progress record
// (docs/SETUP_WIZARD.md implementation step 1).
//
// THE LOAD-BEARING PROPERTY THIS FILE EXISTS TO PROVE: readiness is
// authoritative over the stored record. A step recorded DONE whose
// readiness item is not ready must render REGRESSED, never DONE -- see
// test_readiness_overrides_stored_regressed() and, above all,
// test_NEGATIVE_stored_state_must_not_win_over_readiness() below.
#include <stdio.h>
#include <string.h>

#include "test_common.h"

#include "esp_err.h"
#include "fake_kv.h"

#include "../drivers/persist/setup_wizard_progress.c"

#ifdef _WIN32
#include <direct.h>
#define SWP_MKDIR(p) _mkdir(p)
#define SWP_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define SWP_MKDIR(p) mkdir((p), 0755)
#define SWP_RMDIR(p) rmdir(p)
#endif
#include "cfg_fs.h"

static const char *SWP_SCRATCH = "cfg_fs_test_setup_wizard_progress";

/* Progress saves are cfg-only (owner decision 2026-10-07), so a test that
 * saves needs a freshly mounted, empty cfg scratch directory. */
static void mount_fresh_cfg(void)
{
    cfg_fs_deinit();
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", SWP_SCRATCH, SETUP_WIZARD_PROGRESS_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", SWP_SCRATCH, SETUP_WIZARD_PROGRESS_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", SWP_SCRATCH);
    SWP_RMDIR(path);
    SWP_RMDIR(SWP_SCRATCH);
    SWP_MKDIR(SWP_SCRATCH);
    (void)cfg_fs_init(SWP_SCRATCH, NULL);
}

static void reset(void)
{
    fake_kv_reset_all();
    hal_kv_init_partition(NVS_PARTITION);
    mount_fresh_cfg();
}

// ---------------------------------------------------------------------
// Round trip + defaults
// ---------------------------------------------------------------------

static void test_defaults_on_empty_nvs(void)
{
    reset();
    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "setup_wizard_progress_start() succeeds against an empty stub");
    for (uint8_t i = 0; i < SETUP_WIZARD_STEP_COUNT; i++) {
        setup_wizard_step_t s;
        TEST_CHECK(setup_wizard_progress_get_step(i, &s) == ESP_OK, "get_step succeeds for a valid index");
        TEST_CHECK(s.state == SETUP_WIZ_STEP_PENDING, "empty NVS: every step defaults to PENDING");
        TEST_CHECK(s.ts == 0, "empty NVS: ts defaults to 0");
        TEST_CHECK(s.note[0] == '\0', "empty NVS: note defaults to empty");
    }
}

static void test_round_trip(void)
{
    reset();
    setup_wizard_progress_start();

    esp_err_t err = setup_wizard_progress_set_step(6, SETUP_WIZ_STEP_DONE, NULL);
    TEST_CHECK(err == ESP_OK, "set_step(6, DONE) succeeds");
    err = setup_wizard_progress_set_step(7, SETUP_WIZ_STEP_SKIPPED, "deferred until owner present");
    TEST_CHECK(err == ESP_OK, "set_step(7, SKIPPED, note) succeeds");

    /* Simulate reboot: reset in-RAM state, reload from the stubbed flash. */
    apply_defaults();
    err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "reload after simulated reboot succeeds");

    setup_wizard_step_t s6, s7;
    setup_wizard_progress_get_step(6, &s6);
    setup_wizard_progress_get_step(7, &s7);
    TEST_CHECK(s6.state == SETUP_WIZ_STEP_DONE, "step 6 survives the round trip as DONE");
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_SKIPPED, "step 7 survives the round trip as SKIPPED");
    TEST_CHECK(strcmp(s7.note, "deferred until owner present") == 0, "step 7's note survives the round trip");

    /* Every OTHER step must still read PENDING -- proves set_step() only
     * ever touches the one index it was called with. */
    for (uint8_t i = 0; i < SETUP_WIZARD_STEP_COUNT; i++) {
        if (i == 6 || i == 7) continue;
        setup_wizard_step_t s;
        setup_wizard_progress_get_step(i, &s);
        TEST_CHECK(s.state == SETUP_WIZ_STEP_PENDING, "untouched steps stay PENDING after a sibling's set_step");
    }
}

// ---------------------------------------------------------------------
// cfg-only storage (owner decision 2026-10-07)
// ---------------------------------------------------------------------

static bool swp_file_exists(void)
{
    bool e = false;
    return cfg_fs_exists(SETUP_WIZARD_PROGRESS_FILE_PATH, &e) == ESP_OK && e;
}

static bool nvs_has_progress(void)
{
    setup_wizard_progress_blob_t b;
    setup_wizard_progress_v3_legacy_t raw;
    return nvs_current_read_quiet(&b, &raw);
}

static void test_save_goes_to_cfg_file_not_nvs(void)
{
    reset();
    setup_wizard_progress_start();
    TEST_CHECK(setup_wizard_progress_set_step(4, SETUP_WIZ_STEP_DONE, "note") == ESP_OK, "save succeeds with cfg mounted");
    TEST_CHECK(swp_file_exists(), "the progress file now exists in cfg");
    TEST_CHECK(!nvs_has_progress(), "NO NVS record was written (cfg-only)");
    bool fv = false, nv = true, div = true;
    uint32_t fr = 0, nr = 9;
    setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
    TEST_CHECK(fv && fr == 1 && !nv && !div, "status: file valid at rev 1, no NVS side, not diverged");
}

extern bool g_test_reset_in_flight;
static void test_set_step_refused_in_reset_leaves_ram_unchanged(void)
{
    reset();
    setup_wizard_progress_start();
    g_test_reset_in_flight = true;
    esp_err_t err = setup_wizard_progress_set_step(5, SETUP_WIZ_STEP_DONE, "x");
    g_test_reset_in_flight = false;
    TEST_CHECK(err == ESP_ERR_INVALID_STATE, "LOW-3: set_step refused while a factory reset is in flight");
    setup_wizard_step_t st;
    setup_wizard_progress_get_step(5, &st);
    TEST_CHECK(st.state == SETUP_WIZ_STEP_PENDING, "LOW-3: RAM unchanged by the refused set_step");
    TEST_CHECK(st.note[0] == '\0', "LOW-3: note unchanged by the refused set_step");
}

static void test_save_refused_when_cfg_unmounted(void)
{
    reset();
    setup_wizard_progress_start();
    cfg_fs_deinit();
    TEST_CHECK(setup_wizard_progress_set_step(5, SETUP_WIZ_STEP_DONE, NULL) == ESP_ERR_INVALID_STATE,
               "save with cfg unmounted is REFUSED, not silently dropped");
    TEST_CHECK(!nvs_has_progress(), "the refused save did not fall back to writing NVS");
    setup_wizard_step_t st;
    setup_wizard_progress_get_step(5, &st);
    TEST_CHECK(st.state == SETUP_WIZ_STEP_DONE, "the live value still took effect in RAM for this boot");
}

static void test_legacy_nvs_record_migrates_into_cfg(void)
{
    reset();
    setup_wizard_progress_start();
    setup_wizard_progress_blob_t b;
    memset(&b, 0, sizeof(b));
    b.version = SETUP_WIZARD_PROGRESS_VERSION;
    b.steps[2].state = (uint8_t)SETUP_WIZ_STEP_DONE;
    b.steps[2].ts = 777;
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION) == HAL_OK, "stash: open");
    hal_kv_set_blob(&h, NVS_KEY_PROGRESS, &b, sizeof(b));
    hal_kv_commit(&h);
    hal_kv_close(&h);
    TEST_CHECK(!swp_file_exists(), "precondition: no cfg file yet");

    apply_defaults();
    setup_wizard_progress_start();
    setup_wizard_step_t s2;
    setup_wizard_progress_get_step(2, &s2);
    TEST_CHECK(s2.state == SETUP_WIZ_STEP_DONE && s2.ts == 777, "the legacy NVS record is read as the fallback");
    TEST_CHECK(swp_file_exists(), "and was migrated into the cfg file");
    {
        bool fv = false, nv = false, div = true;
        uint32_t fr = 9, nr = 9;
        setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
        TEST_CHECK(fv && nv && fr == 0 && nr == 0 && !div,
                   "status after migration: file and NVS both valid, same content, not diverged");
        TEST_CHECK(setup_wizard_progress_set_step(3, SETUP_WIZ_STEP_DONE, NULL) == ESP_OK, "post-migration save");
        setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
        TEST_CHECK(fv && nv && fr == 1 && div, "status after a cfg-only save: file rev 1 differs from the NVS copy");
    }

    /* A later boot with NVS wiped still has the data: the file stands alone. */
    fake_kv_reset_all();
    hal_kv_init_partition(NVS_PARTITION);
    apply_defaults();
    setup_wizard_progress_start();
    setup_wizard_progress_get_step(2, &s2);
    TEST_CHECK(s2.state == SETUP_WIZ_STEP_DONE && s2.ts == 777, "the migrated file survives without NVS");
}

static void test_get_all_matches_get_step(void)
{
    reset();
    setup_wizard_progress_start();
    setup_wizard_progress_set_step(2, SETUP_WIZ_STEP_DONE, NULL);

    setup_wizard_step_t all[SETUP_WIZARD_STEP_COUNT];
    setup_wizard_progress_get_all(all);
    TEST_CHECK(all[2].state == SETUP_WIZ_STEP_DONE, "get_all reflects the same state get_step reports");
}

// ---------------------------------------------------------------------
// Migration from the initial (v1) version
// ---------------------------------------------------------------------

static void test_migration_from_v1(void)
{
    reset();
    setup_wizard_progress_start(); /* opens the namespace once, establishes defaults */

    setup_wizard_progress_v1_t v1;
    memset(&v1, 0, sizeof(v1));
    v1.version = 1;
    v1.steps[3].state = (uint8_t)SETUP_WIZ_STEP_DONE;
    v1.steps[3].ts = 12345;
    v1.steps[9].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 9: CT mapping verification, merged into step 7 (old 7 is pending, so it is dropped) */
    v1.steps[9].ts = 999;
    v1.steps[10].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 10: shifts down two slots (old 8 and old 9 drop out) to new step 8 */
    v1.steps[10].ts = 1010;
    v1.steps[12].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 12: first profile & final gate */
    v1.steps[12].ts = 44444;

    hal_kv_handle_t h;
    hal_status_t open_err = hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION);
    TEST_CHECK(open_err == HAL_OK, "test setup: hal_kv_open for the v1 stash succeeds");
    hal_status_t set_err = hal_kv_set_blob(&h, NVS_KEY_PROGRESS, &v1, sizeof(v1));
    TEST_CHECK(set_err == HAL_OK, "test setup: stashing the v1-shaped blob succeeds");
    hal_kv_commit(&h);
    hal_kv_close(&h);

    apply_defaults();
    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "start() against a v1 blob still returns ESP_OK");

    setup_wizard_step_t s3, s7, s8, s0, s9, s10;
    setup_wizard_progress_get_step(3, &s3);
    setup_wizard_progress_get_step(7, &s7);
    setup_wizard_progress_get_step(8, &s8);
    setup_wizard_progress_get_step(0, &s0);
    setup_wizard_progress_get_step(9, &s9);
    setup_wizard_progress_get_step(10, &s10);
    TEST_CHECK(s3.state == SETUP_WIZ_STEP_DONE && s3.ts == 12345, "v1 migration: step 3's state+ts carry forward");
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_PENDING && s7.ts == 0,
               "v1 migration: merged step 7 stays PENDING (old 7 pending; old 9's SKIPPED verification is dropped)");
    TEST_CHECK(s8.state == SETUP_WIZ_STEP_SKIPPED && s8.ts == 1010,
               "v1 migration: old step 10 lands at NEW step 8, shifted down two slots (old 8 and old 9 gone)");
    TEST_CHECK(s3.note[0] == '\0', "v1 migration: note (did not exist in v1) defaults to empty");
    TEST_CHECK(s0.state == SETUP_WIZ_STEP_PENDING, "v1 migration: an untouched v1 step still reads PENDING");
    /* Old step 12 sits above ALL THREE removed slots (11, 8 and the v5 CT
     * verification), so it shifts down three slots. */
    TEST_CHECK(s9.state == SETUP_WIZ_STEP_DONE && s9.ts == 44444,
               "v1 migration: OLD step 12 (first profile) lands at NEW step 9, shifted down three slots");
    TEST_CHECK(s10.state == SETUP_WIZ_STEP_PENDING,
               "v1 migration: new step 10 (authentication) has no v1 counterpart and stays PENDING");
}

// ---------------------------------------------------------------------
// Migration from the legacy 13-step (v2) blob, pre-2026-09-18 fix
// ---------------------------------------------------------------------

// v2's 13 steps (ids 0..12) predate all three later changes: the 2026-09-18
// growth to 14 (new step 13, "Authentication"), and 2026-09-19's two
// separate removals (old step 11 "Coupling matrix (optional)", then old step
// 8 "Current sensing: install & calibrate", folded into step 7). Proves an
// existing board's real, already-persisted progress on an unaffected step
// (3, below both removed slots) carries forward unchanged, that old step 9
// ("CT mapping verification", directly above the removed old step 8) lands
// at NEW step 8 shifted down one slot, that old step 12's data lands at NEW
// step 10 shifted down two slots, that both removed old steps (8 and 11) are
// genuinely discarded, and that the brand-new step 11 (authentication --
// never recorded in this era) defaults to PENDING.
static void test_migration_from_v2_legacy(void)
{
    reset();
    setup_wizard_progress_start(); /* opens the namespace once, establishes defaults */

    setup_wizard_progress_v2_legacy_t v2;
    memset(&v2, 0, sizeof(v2));
    v2.version = 2;
    v2.steps[3].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* below both removed slots -- unaffected */
    v2.steps[3].ts = 44444;
    v2.steps[8].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 8: CT install -- discarded, folded into step 7 */
    v2.steps[8].ts = 55555;
    v2.steps[7].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 7: safety commissioning, done ... */
    v2.steps[7].ts = 50505;
    v2.steps[9].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 9: CT mapping verification, skipped -> merged step takes SKIPPED */
    v2.steps[9].ts = 66666;
    strncpy(v2.steps[9].note, "no CT installed yet", sizeof(v2.steps[9].note) - 1);
    v2.steps[11].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 11: coupling matrix, "optional, deferred" */
    v2.steps[11].ts = 70000;
    strncpy(v2.steps[11].note, "optional, deferred", sizeof(v2.steps[11].note) - 1);
    v2.steps[12].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 12: first profile & final gate */
    v2.steps[12].ts = 77777;

    hal_kv_handle_t h;
    hal_status_t open_err = hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION);
    TEST_CHECK(open_err == HAL_OK, "test setup: hal_kv_open for the v2-legacy stash succeeds");
    hal_status_t set_err = hal_kv_set_blob(&h, NVS_KEY_PROGRESS, &v2, sizeof(v2));
    TEST_CHECK(set_err == HAL_OK, "test setup: stashing the v2-legacy-shaped (13-step) blob succeeds");
    hal_kv_commit(&h);
    hal_kv_close(&h);

    apply_defaults();
    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "start() against a v2-legacy (13-step) blob still returns ESP_OK");

    setup_wizard_step_t s3, s7, s9, s10;
    setup_wizard_progress_get_step(3, &s3);
    setup_wizard_progress_get_step(7, &s7);
    setup_wizard_progress_get_step(9, &s9);
    setup_wizard_progress_get_step(10, &s10);
    TEST_CHECK(s3.state == SETUP_WIZ_STEP_DONE && s3.ts == 44444,
               "v2-legacy migration: step 3 (below all removed slots) carries forward exactly, at the same index");
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_SKIPPED && s7.ts == 66666,
               "v2-legacy migration: old 7 DONE -> merged step 7 takes old step 9's (CT verification) SKIPPED state+ts");
    TEST_CHECK(strcmp(s7.note, "no CT installed yet") == 0, "v2-legacy migration: old step 9's note carries to merged step 7");
    TEST_CHECK(s9.state == SETUP_WIZ_STEP_DONE && s9.ts == 77777,
               "v2-legacy migration: NEW step 9 gets OLD step 12's data (first profile), shifted down three slots -- "
               "not the old step 11's own (coupling matrix, SKIPPED) data, and not old step 8's (discarded)");
    TEST_CHECK(s10.state == SETUP_WIZ_STEP_PENDING,
               "v2-legacy migration: new step 10 (authentication -- did not exist in this era) defaults to PENDING");
}

// ---------------------------------------------------------------------
// Migration from the legacy 14-step (v3) blob, the 2026-09-18..09-19 window
// ---------------------------------------------------------------------

// v3 is the one historical layout that already had a real, distinct step 13
// (authentication) on disk -- this is the case that proves it lands at NEW
// step 12 rather than being dropped alongside the removed old step 11.
static void test_migration_from_v3_legacy(void)
{
    reset();
    setup_wizard_progress_start();

    setup_wizard_progress_v3_legacy_t v3;
    memset(&v3, 0, sizeof(v3));
    v3.version = 3;
    v3.steps[2].state = (uint8_t)SETUP_WIZ_STEP_DONE;
    v3.steps[2].ts = 11111;
    v3.steps[11].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 11: coupling matrix */
    v3.steps[11].ts = 22222;
    strncpy(v3.steps[11].note, "optional, deferred", sizeof(v3.steps[11].note) - 1);
    v3.steps[13].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 13: authentication */
    v3.steps[13].ts = 33333;
    strncpy(v3.steps[13].note, "left off", sizeof(v3.steps[13].note) - 1);

    hal_kv_handle_t h;
    hal_status_t open_err = hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION);
    TEST_CHECK(open_err == HAL_OK, "test setup: hal_kv_open for the v3-legacy stash succeeds");
    hal_status_t set_err = hal_kv_set_blob(&h, NVS_KEY_PROGRESS, &v3, sizeof(v3));
    TEST_CHECK(set_err == HAL_OK, "test setup: stashing the v3-legacy-shaped (14-step) blob succeeds");
    hal_kv_commit(&h);
    hal_kv_close(&h);

    apply_defaults();
    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "start() against a v3-legacy (14-step) blob still returns ESP_OK");

    setup_wizard_step_t s2, s10;
    setup_wizard_progress_get_step(2, &s2);
    setup_wizard_progress_get_step(10, &s10);
    TEST_CHECK(s2.state == SETUP_WIZ_STEP_DONE && s2.ts == 11111,
               "v3-legacy migration: step 2 (below all removed slots) carries forward unchanged");
    TEST_CHECK(s10.state == SETUP_WIZ_STEP_SKIPPED && s10.ts == 33333,
               "v3-legacy migration: OLD step 13 (authentication) lands at NEW step 10, shifted down three slots");
    TEST_CHECK(strcmp(s10.note, "left off") == 0, "v3-legacy migration: step 13's note survives the shift to step 10");

    /* Old step 11 (coupling matrix) must be genuinely gone, not merely
     * unreachable -- SETUP_WIZARD_STEP_COUNT is 12 now (v7 appended the emergency stop at the end); that new
     * last slot must start pending, not inherit any removed step's old data. */
    setup_wizard_step_t s11;
    setup_wizard_progress_get_step(11, &s11);
    TEST_CHECK(s11.state == SETUP_WIZ_STEP_PENDING, "v3-legacy migration: the new emergency stop step starts pending");
    TEST_CHECK(SETUP_WIZARD_STEP_COUNT == 12, "the current step count is 12 -- v7 appended the emergency stop at the end");
}

// ---------------------------------------------------------------------
// Migration from the legacy 13-step (v4) blob, the 2026-09-19 window between
// the two same-day removals
// ---------------------------------------------------------------------

// v4 already has old step 11 (coupling matrix) dropped -- this is the
// single-remap case, dropping only old step 8 (CT install, folded into
// step 7) and shifting everything after it down one slot.
static void test_migration_from_v4_legacy(void)
{
    reset();
    setup_wizard_progress_start();

    setup_wizard_progress_v4_legacy_t v4;
    memset(&v4, 0, sizeof(v4));
    v4.version = 4;
    v4.steps[3].state = (uint8_t)SETUP_WIZ_STEP_DONE;
    v4.steps[3].ts = 10101;
    v4.steps[8].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 8: CT install -- discarded */
    v4.steps[8].ts = 20202;
    v4.steps[7].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 7 done, so the merged step 7 takes old 9's state */
    v4.steps[7].ts = 9090;
    v4.steps[9].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old step 9: CT mapping verification */
    v4.steps[9].ts = 30303;
    strncpy(v4.steps[9].note, "pending owner", sizeof(v4.steps[9].note) - 1);
    v4.steps[10].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old step 10: shifts down two slots to new step 8 */
    v4.steps[10].ts = 40404;

    hal_kv_handle_t h;
    hal_status_t open_err = hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION);
    TEST_CHECK(open_err == HAL_OK, "test setup: hal_kv_open for the v4-legacy stash succeeds");
    hal_status_t set_err = hal_kv_set_blob(&h, NVS_KEY_PROGRESS, &v4, sizeof(v4));
    TEST_CHECK(set_err == HAL_OK, "test setup: stashing the v4-legacy-shaped (13-step) blob succeeds");
    hal_kv_commit(&h);
    hal_kv_close(&h);

    apply_defaults();
    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "start() against a v4-legacy (13-step) blob still returns ESP_OK");

    setup_wizard_step_t s3, s7, s8;
    setup_wizard_progress_get_step(3, &s3);
    setup_wizard_progress_get_step(7, &s7);
    setup_wizard_progress_get_step(8, &s8);
    TEST_CHECK(s3.state == SETUP_WIZ_STEP_DONE && s3.ts == 10101,
               "v4-legacy migration: step 3 (below the removed slots) carries forward unchanged");
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_SKIPPED && s7.ts == 30303,
               "v4-legacy migration: old 7 DONE -> merged step 7 takes old step 9's (CT verification) SKIPPED state+ts");
    TEST_CHECK(strcmp(s7.note, "pending owner") == 0, "v4-legacy migration: old step 9's note carries to merged step 7");
    TEST_CHECK(s8.state == SETUP_WIZ_STEP_DONE && s8.ts == 40404,
               "v4-legacy migration: old step 10 lands at NEW step 8, shifted down two slots");
}


// ---------------------------------------------------------------------
// Migration from the legacy 12-step (v5) blob, 2026-12-13: "CT mapping
// verification" (v5 index 8) merges into step 7 (safety processor & CT setup)
// ---------------------------------------------------------------------

static void stash_v5(const setup_wizard_progress_v5_legacy_t *v5)
{
    hal_kv_handle_t h;
    hal_status_t open_err = hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION);
    TEST_CHECK(open_err == HAL_OK, "test setup: hal_kv_open for the v5-legacy stash succeeds");
    TEST_CHECK(hal_kv_set_blob(&h, NVS_KEY_PROGRESS, v5, sizeof(*v5)) == HAL_OK,
               "test setup: stashing the v5-legacy-shaped (12-step) blob succeeds");
    hal_kv_commit(&h);
    hal_kv_close(&h);
}

static void v5_case(setup_wizard_step_state_t old7, setup_wizard_step_state_t old8, setup_wizard_step_t *s7,
                    setup_wizard_step_t *s8, setup_wizard_step_t *s10)
{
    reset();
    setup_wizard_progress_start();
    setup_wizard_progress_v5_legacy_t v5;
    memset(&v5, 0, sizeof(v5));
    v5.version = 5;
    v5.steps[7].state = (uint8_t)old7;
    v5.steps[7].ts = 7007;
    strncpy(v5.steps[7].note, "n7", sizeof(v5.steps[7].note) - 1);
    v5.steps[8].state = (uint8_t)old8;
    v5.steps[8].ts = 8008;
    strncpy(v5.steps[8].note, "n8", sizeof(v5.steps[8].note) - 1);
    v5.steps[9].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED; /* old 9 -> new 8 */
    v5.steps[9].ts = 9009;
    strncpy(v5.steps[9].note, "n9", sizeof(v5.steps[9].note) - 1);
    v5.steps[11].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old 11 (authentication) -> new 10 */
    v5.steps[11].ts = 1111;
    v5.steps[3].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* below the drop: unchanged */
    v5.steps[3].ts = 303;
    stash_v5(&v5);
    apply_defaults();
    TEST_CHECK(setup_wizard_progress_start() == ESP_OK, "start() against a v5-legacy (12-step) blob returns ESP_OK");
    setup_wizard_progress_get_step(7, s7);
    setup_wizard_progress_get_step(8, s8);
    setup_wizard_progress_get_step(10, s10);
}

static void test_migration_from_v5_legacy(void)
{
    setup_wizard_step_t s7, s8, s10, s3;

    /* old 7 DONE + old 8 DONE -> merged DONE, carrying old 8's ts/note */
    v5_case(SETUP_WIZ_STEP_DONE, SETUP_WIZ_STEP_DONE, &s7, &s8, &s10);
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_DONE && s7.ts == 8008 && strcmp(s7.note, "n8") == 0,
               "v5 merge: old 7 done + old 8 done -> merged step 7 DONE with old 8's ts and note");
    TEST_CHECK(s8.state == SETUP_WIZ_STEP_SKIPPED && s8.ts == 9009 && strcmp(s8.note, "n9") == 0,
               "v5 merge: old step 9 shifts down to new step 8 with ts and note");
    TEST_CHECK(s10.state == SETUP_WIZ_STEP_DONE && s10.ts == 1111, "v5 merge: old step 11 shifts down to new step 10");
    setup_wizard_progress_get_step(3, &s3);
    TEST_CHECK(s3.state == SETUP_WIZ_STEP_DONE && s3.ts == 303, "v5 merge: steps below the drop are unchanged");

    /* old 7 DONE + old 8 PENDING -> merged PENDING (the verification was never done) */
    v5_case(SETUP_WIZ_STEP_DONE, SETUP_WIZ_STEP_PENDING, &s7, &s8, &s10);
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_PENDING, "v5 merge: old 7 done + old 8 pending -> merged step 7 PENDING");

    /* old 7 DONE + old 8 SKIPPED -> merged SKIPPED (follows the verification step) */
    v5_case(SETUP_WIZ_STEP_DONE, SETUP_WIZ_STEP_SKIPPED, &s7, &s8, &s10);
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_SKIPPED && s7.ts == 8008, "v5 merge: old 7 done + old 8 skipped -> merged SKIPPED");

    /* old 7 PENDING (even with old 8 DONE) -> merged PENDING, old 7's own record */
    v5_case(SETUP_WIZ_STEP_PENDING, SETUP_WIZ_STEP_DONE, &s7, &s8, &s10);
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_PENDING && s7.ts == 7007 && strcmp(s7.note, "n7") == 0,
               "v5 merge: old 7 pending -> merged step 7 PENDING (old 8 done must not mark it done)");

    /* old 7 SKIPPED keeps its record */
    v5_case(SETUP_WIZ_STEP_SKIPPED, SETUP_WIZ_STEP_DONE, &s7, &s8, &s10);
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_SKIPPED && s7.ts == 7007, "v5 merge: old 7 skipped keeps its own record");
}

/* A cfg file left by a v5 build (12-step, rev R) must migrate, not be discarded for the frozen NVS copy. */
static void test_migration_from_v5_cfg_file(void)
{
    reset();
    setup_wizard_progress_start();
    setup_wizard_progress_v5_legacy_t v5;
    memset(&v5, 0, sizeof(v5));
    v5.version = 5;
    v5.steps[7].state = (uint8_t)SETUP_WIZ_STEP_DONE;
    v5.steps[8].state = (uint8_t)SETUP_WIZ_STEP_DONE;
    v5.steps[8].ts = 8008;
    v5.steps[10].state = (uint8_t)SETUP_WIZ_STEP_DONE; /* old 10 -> new 9 */
    TEST_CHECK(pref_cfg_fs_save(SETUP_WIZARD_PROGRESS_FILE_PATH, &v5, sizeof(v5), 4) == ESP_OK, "test setup: write a v5 cfg file at rev 4");
    apply_defaults();
    setup_wizard_progress_start();
    setup_wizard_step_t s7, s9;
    setup_wizard_progress_get_step(7, &s7);
    setup_wizard_progress_get_step(9, &s9);
    TEST_CHECK(s7.state == SETUP_WIZ_STEP_DONE && s7.ts == 8008, "v5 cfg file: migrated through the merge rule");
    TEST_CHECK(s9.state == SETUP_WIZ_STEP_DONE, "v5 cfg file: old step 10 lands at new step 9");
    bool fv = false, nv = false, div = false;
    uint32_t fr = 0, nr = 0;
    setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
    TEST_CHECK(fv && fr == 4, "v5 cfg file: rewritten as a valid v7 file at the same rev");
    TEST_CHECK(setup_wizard_progress_set_step(2, SETUP_WIZ_STEP_DONE, NULL) == ESP_OK, "post-migration save works");
    setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
    TEST_CHECK(fv && fr == 5, "v5 cfg file: next save is rev 5 (monotonic)");
}

// ---------------------------------------------------------------------
// Migration from the legacy 11-step (v6) blob, 2026-12-31: step 11 "Emergency stop" appended at the tail.
// Every stored record keeps its id; the new step is pending. A kiln whose steps were all done stays done.
// ---------------------------------------------------------------------

static void fill_v6_all_done(setup_wizard_progress_v6_legacy_t *v6)
{
    memset(v6, 0, sizeof(*v6));
    v6->version = 6;
    for (uint8_t i = 0; i < 11; i++) {
        v6->steps[i].state = (uint8_t)SETUP_WIZ_STEP_DONE;
        v6->steps[i].ts = 1000u + i;
    }
    v6->steps[3].state = (uint8_t)SETUP_WIZ_STEP_SKIPPED;
    strncpy(v6->steps[3].note, "skip3", sizeof(v6->steps[3].note) - 1);
}

static void check_v6_result(const char *what)
{
    for (uint8_t i = 0; i < 11; i++) {
        setup_wizard_step_t s;
        setup_wizard_progress_get_step(i, &s);
        TEST_CHECK(s.ts == 1000u + i && s.state == (i == 3 ? SETUP_WIZ_STEP_SKIPPED : SETUP_WIZ_STEP_DONE),
                   what);
    }
    setup_wizard_step_t s3, s11;
    setup_wizard_progress_get_step(3, &s3);
    TEST_CHECK(strcmp(s3.note, "skip3") == 0, "v6 migration: a note carries over");
    setup_wizard_progress_get_step(11, &s11);
    TEST_CHECK(s11.state == SETUP_WIZ_STEP_PENDING && s11.ts == 0 && s11.note[0] == '\0',
               "v6 migration: the new step 11 (emergency stop) is pending and empty");
}

static void test_migration_from_v6_legacy(void)
{
    reset();
    setup_wizard_progress_start();
    setup_wizard_progress_v6_legacy_t v6;
    fill_v6_all_done(&v6);
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION) == HAL_OK, "test setup: open NVS");
    TEST_CHECK(hal_kv_set_blob(&h, NVS_KEY_PROGRESS, &v6, sizeof(v6)) == HAL_OK, "test setup: stash a v6 (11-step) NVS blob");
    hal_kv_commit(&h);
    hal_kv_close(&h);
    apply_defaults();
    TEST_CHECK(setup_wizard_progress_start() == ESP_OK, "start() against a v6 NVS blob returns ESP_OK");
    check_v6_result("v6 NVS blob: every stored record keeps its id, state and ts");
    TEST_CHECK(setup_wizard_progress_set_step(11, SETUP_WIZ_STEP_DONE, NULL) == ESP_OK, "v6 NVS blob: step 11 can be saved");
}

static void test_migration_from_v6_cfg_file(void)
{
    reset();
    setup_wizard_progress_start();
    setup_wizard_progress_v6_legacy_t v6;
    fill_v6_all_done(&v6);
    TEST_CHECK(pref_cfg_fs_save(SETUP_WIZARD_PROGRESS_FILE_PATH, &v6, sizeof(v6), 9) == ESP_OK, "test setup: write a v6 cfg file at rev 9");
    apply_defaults();
    setup_wizard_progress_start();
    check_v6_result("v6 cfg file: every stored record keeps its id, state and ts");
    bool fv = false, nv = false, div = false;
    uint32_t fr = 0, nr = 0;
    setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
    TEST_CHECK(fv && fr == 9, "v6 cfg file: rewritten as a valid v7 file at the same rev");
    TEST_CHECK(setup_wizard_progress_set_step(11, SETUP_WIZ_STEP_DONE, NULL) == ESP_OK, "v6 cfg file: step 11 saves");
    setup_wizard_progress_get_dualwrite_status(&fv, &fr, &nv, &nr, &div);
    TEST_CHECK(fv && fr == 10, "v6 cfg file: next save is rev 10 (monotonic)");
    /* A second boot reads the v7 file back (same size as a v5 file: the version byte must tell them apart). */
    apply_defaults();
    setup_wizard_progress_start();
    setup_wizard_step_t s11, s0;
    setup_wizard_progress_get_step(11, &s11);
    setup_wizard_progress_get_step(0, &s0);
    TEST_CHECK(s11.state == SETUP_WIZ_STEP_DONE && s0.state == SETUP_WIZ_STEP_DONE && s0.ts == 1000,
               "v7 file: read back as v7, not mistaken for the same-sized v5 file");
}

// ---------------------------------------------------------------------
// Unknown-step rejection
// ---------------------------------------------------------------------

static void test_set_step_rejects_out_of_range_index(void)
{
    reset();
    setup_wizard_progress_start();

    esp_err_t err = setup_wizard_progress_set_step(SETUP_WIZARD_STEP_COUNT, SETUP_WIZ_STEP_DONE, NULL);
    TEST_CHECK(err == ESP_ERR_INVALID_ARG, "set_step refuses step_index == SETUP_WIZARD_STEP_COUNT");
    err = setup_wizard_progress_set_step(200, SETUP_WIZ_STEP_DONE, NULL);
    TEST_CHECK(err == ESP_ERR_INVALID_ARG, "set_step refuses a wildly out-of-range step_index");

    setup_wizard_step_t out;
    err = setup_wizard_progress_get_step(SETUP_WIZARD_STEP_COUNT, &out);
    TEST_CHECK(err == ESP_ERR_INVALID_ARG, "get_step refuses step_index == SETUP_WIZARD_STEP_COUNT");
}

static void test_set_step_rejects_invalid_state(void)
{
    reset();
    setup_wizard_progress_start();

    esp_err_t err = setup_wizard_progress_set_step(1, (setup_wizard_step_state_t)77, NULL);
    TEST_CHECK(err == ESP_ERR_INVALID_ARG, "set_step refuses an out-of-range state value");

    setup_wizard_step_t s;
    setup_wizard_progress_get_step(1, &s);
    TEST_CHECK(s.state == SETUP_WIZ_STEP_PENDING, "a refused set_step leaves the step's in-RAM state untouched");
}

// ---------------------------------------------------------------------
// NVS unavailable degrades cleanly
// ---------------------------------------------------------------------

static void test_partition_init_failure_degrades_to_defaults(void)
{
    fake_kv_reset_all();
    mount_fresh_cfg();
    /* The fake models a fixed number of partition slots
     * (FAKE_KV_MAX_PARTITIONS==4). Filling every slot with unrelated
     * partitions before setup_wizard_progress_start() ever runs forces its
     * own hal_kv_init_partition(NVS_PARTITION) to fail with HAL_NO_MEM --
     * a real stand-in for "NVS unavailable", not a special-cased stub. */
    TEST_CHECK(hal_kv_init_partition("p1") == HAL_OK, "test setup: fill partition slot 1");
    TEST_CHECK(hal_kv_init_partition("p2") == HAL_OK, "test setup: fill partition slot 2");
    TEST_CHECK(hal_kv_init_partition("p3") == HAL_OK, "test setup: fill partition slot 3");
    TEST_CHECK(hal_kv_init_partition("p4") == HAL_OK, "test setup: fill partition slot 4 (all full now)");

    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "start() against a failed partition init still returns ESP_OK (non-fatal)");
    for (uint8_t i = 0; i < SETUP_WIZARD_STEP_COUNT; i++) {
        setup_wizard_step_t s;
        setup_wizard_progress_get_step(i, &s);
        TEST_CHECK(s.state == SETUP_WIZ_STEP_PENDING, "partition-init failure: every step reads the safe PENDING default");
    }
}

static void test_corrupt_blob_size_falls_back_to_defaults(void)
{
    reset();
    setup_wizard_progress_start();

    hal_kv_handle_t h;
    hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, NVS_PARTITION);
    uint8_t wrong_size_blob[3] = { 1, 2, 3 };
    hal_kv_set_blob(&h, NVS_KEY_PROGRESS, wrong_size_blob, sizeof(wrong_size_blob));
    hal_kv_commit(&h);
    hal_kv_close(&h);

    apply_defaults();
    esp_err_t err = setup_wizard_progress_start();
    TEST_CHECK(err == ESP_OK, "start() against a wrong-size blob still returns ESP_OK (non-fatal)");
    setup_wizard_step_t s0;
    setup_wizard_progress_get_step(0, &s0);
    TEST_CHECK(s0.state == SETUP_WIZ_STEP_PENDING, "wrong-size blob: falls back to PENDING default");
}

// ---------------------------------------------------------------------
// Wire-format name <-> enum round trip (the endpoint's JSON shape)
// ---------------------------------------------------------------------

static void test_state_name_round_trip(void)
{
    setup_wizard_step_state_t states[] = { SETUP_WIZ_STEP_PENDING, SETUP_WIZ_STEP_DONE, SETUP_WIZ_STEP_SKIPPED };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        const char *name = setup_wizard_step_state_name(states[i]);
        setup_wizard_step_state_t back;
        TEST_CHECK(setup_wizard_step_state_from_name(name, &back), "state_from_name accepts state_name's own output");
        TEST_CHECK(back == states[i], "round trip through the wire-format name preserves the state");
    }
    setup_wizard_step_state_t dummy;
    TEST_CHECK(!setup_wizard_step_state_from_name("regressed", &dummy),
               "\"regressed\" is a computed effective state, never a valid STORED state name");
    TEST_CHECK(!setup_wizard_step_state_from_name("bogus", &dummy), "an unrecognized name is refused");
}

// ---------------------------------------------------------------------
// Readiness precedence -- THE core anti-drift property
// ---------------------------------------------------------------------

static void test_readiness_overrides_stored_regressed(void)
{
    /* Stored DONE + readiness NOT ready + applicable -> REGRESSED. */
    setup_wizard_effective_state_t eff =
        setup_wizard_progress_effective_state(SETUP_WIZ_STEP_DONE, /*applicable=*/true, /*ready=*/false);
    TEST_CHECK(eff == SETUP_WIZ_EFFECTIVE_REGRESSED, "stored DONE + readiness not-ready -> REGRESSED, never DONE");

    /* Stored DONE + readiness ready -> DONE stands. */
    eff = setup_wizard_progress_effective_state(SETUP_WIZ_STEP_DONE, true, true);
    TEST_CHECK(eff == SETUP_WIZ_EFFECTIVE_DONE, "stored DONE + readiness ready -> DONE");

    /* Stored DONE, no applicable readiness item (step 4/8/9/11) -> DONE
     * stands, nothing to regress against. */
    eff = setup_wizard_progress_effective_state(SETUP_WIZ_STEP_DONE, false, false);
    TEST_CHECK(eff == SETUP_WIZ_EFFECTIVE_DONE, "no applicable readiness item -> stored DONE is reported as-is");

    /* SKIPPED is never regressed by this rule -- only a DONE claim can be
     * contradicted. */
    eff = setup_wizard_progress_effective_state(SETUP_WIZ_STEP_SKIPPED, true, false);
    TEST_CHECK(eff == SETUP_WIZ_EFFECTIVE_SKIPPED, "stored SKIPPED is not regressed by a not-ready readiness item");

    /* PENDING stands regardless. */
    eff = setup_wizard_progress_effective_state(SETUP_WIZ_STEP_PENDING, true, false);
    TEST_CHECK(eff == SETUP_WIZ_EFFECTIVE_PENDING, "stored PENDING stays PENDING");
}

// THE NEGATIVE TEST this task calls out as the most important one in it:
// prove the precedence rule can actually fail, by making stored state win
// over readiness (the wrong, pre-fix behaviour), and showing a test catch
// it -- see this task's own report for the failing line quoted, and the
// hand restore.
//
// This test is written the way the PRODUCTION rule must behave (readiness
// wins); the accompanying negative-test pass breaks
// setup_wizard_progress_effective_state() itself (flips the precedence so
// stored DONE wins unconditionally) to prove this assertion actually
// catches that regression, then restores the function by hand.
static void test_NEGATIVE_stored_state_must_not_win_over_readiness(void)
{
    setup_wizard_effective_state_t eff =
        setup_wizard_progress_effective_state(SETUP_WIZ_STEP_DONE, /*applicable=*/true, /*ready=*/false);
    TEST_CHECK(eff != SETUP_WIZ_EFFECTIVE_DONE,
               "a wizard reporting DONE while the underlying readiness item is not_done would be a false "
               "all-clear -- this must never happen");
    TEST_CHECK(eff == SETUP_WIZ_EFFECTIVE_REGRESSED, "the correct effective state is REGRESSED, not DONE");
}

/* POST /api/setup/progress contract: a long note is truncated to
 * SETUP_WIZARD_NOTE_MAX-1 bytes (UTF-8 safe) and the step is still saved. */
static void test_long_note_truncates_and_saves(void)
{
    reset();
    setup_wizard_progress_start();

    const char *body = "step=8&state=skipped&note=0123456789012345678901234567890123456789012345678901234";
    char note[SETUP_WIZARD_NOTE_MAX];
    TEST_CHECK(setup_wizard_progress_note_from_form(body, note, sizeof(note)), "55-char note is accepted, not rejected");
    TEST_CHECK(strlen(note) == SETUP_WIZARD_NOTE_MAX - 1, "55-char note truncated to 31 chars");
    TEST_CHECK(strncmp(note, "0123456789012345678901234567890", 31) == 0, "truncation keeps the prefix");
    TEST_CHECK(setup_wizard_progress_set_step(8, SETUP_WIZ_STEP_SKIPPED, note) == ESP_OK, "step saved");
    setup_wizard_step_t s8;
    setup_wizard_progress_get_step(8, &s8);
    TEST_CHECK(s8.state == SETUP_WIZ_STEP_SKIPPED, "state recorded despite the long note");
    TEST_CHECK(strlen(s8.note) == 31, "stored note is 31 chars");

    /* 30 ASCII + a 2-byte char (%C3%A9) straddling byte 31: must not split it. */
    const char *utf = "note=012345678901234567890123456789%C3%A9%C3%A9";
    TEST_CHECK(setup_wizard_progress_note_from_form(utf, note, sizeof(note)), "utf8 note accepted");
    TEST_CHECK(strlen(note) == 30, "multi-byte char not cut in half");
    TEST_CHECK(setup_wizard_progress_set_step(8, SETUP_WIZ_STEP_DONE, "012345678901234567890123456789\xC3\xA9\xC3\xA9") == ESP_OK,
               "set_step with long utf8 note ok");
    setup_wizard_progress_get_step(8, &s8);
    TEST_CHECK(strlen(s8.note) == 30, "set_step also truncates UTF-8 safely");

    TEST_CHECK(setup_wizard_progress_note_from_form("step=8&state=done", note, sizeof(note)) && note[0] == '\0',
               "absent note yields empty");
}

void run_test_setup_wizard_progress(void)
{
    test_defaults_on_empty_nvs();
    test_round_trip();
    test_save_goes_to_cfg_file_not_nvs();
    test_save_refused_when_cfg_unmounted();
    test_set_step_refused_in_reset_leaves_ram_unchanged();
    test_legacy_nvs_record_migrates_into_cfg();
    test_get_all_matches_get_step();
    test_migration_from_v1();
    test_migration_from_v2_legacy();
    test_migration_from_v3_legacy();
    test_migration_from_v4_legacy();
    test_migration_from_v5_legacy();
    test_migration_from_v5_cfg_file();
    test_migration_from_v6_legacy();
    test_migration_from_v6_cfg_file();
    test_set_step_rejects_out_of_range_index();
    test_set_step_rejects_invalid_state();
    test_partition_init_failure_degrades_to_defaults();
    test_corrupt_blob_size_falls_back_to_defaults();
    test_state_name_round_trip();
    test_long_note_truncates_and_saves();
    test_readiness_overrides_stored_regressed();
    test_NEGATIVE_stored_state_must_not_win_over_readiness();

    fake_kv_reset_all(); // leave shared fake state as every other test file in this binary expects
}
