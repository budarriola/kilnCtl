// Host tests for live_profile.c and profile_executor_live_pickup.c
// (docs/LIVE_PROFILE_EDIT.md pass 1). Its own SEPARATE executable
// (same convention as test_kiln_cfg_swap.c / test_profiles_http.c): needs
// the REAL host hal_kv backend (fake_kv.c) so the working-slot/record
// read-back-verified writes are exercised for real, not mocked a second
// time. profile_encode_current_blob()/profile_decode_blob() (the shared
// wire format live_profile.c reuses, per the "one implementation" rule) live
// in profiles_http.c, which pulls in the full httpd tier and is not linked
// here -- this file supplies small deterministic FAKES of just those two
// functions instead, so live_profile.c's own persistence/read-back logic is
// exercised for real while the wire format itself is a stand-in (the real
// encoder/decoder is already covered by test_profiles_http.c).
#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include <string.h>

#include "fake_kv.h" /* fake_kv_set_write_safe_here() */
#include "stubs/flash_hop_host_stub.h"
#include "hal_kv.h"
#include "live_profile.h"
#include "profile_executor_live_pickup.h"
#include "profiles_builtin.h" /* builtin_profile_t/PROFILE_BUILTIN_ID_BASE for the fakes below */

// ---- fakes: the shared wire format (profiles_http.c, not linked here) -----
// Deliberately trivial and NOT the real format: a raw memcpy of the
// profile_t. Good enough to prove live_profile.c's own save/load/
// read-back-verify logic round-trips correctly; the real format's own
// correctness is test_profiles_http.c's job. Pre-declares the same guarded
// profile_decode_result_t shim live_profile.c declares (see that file's
// comment) so this file's fakes and live_profile.c's own #include below
// agree on the type without a duplicate enum-tag definition error.
#define PROFILE_DECODE_RESULT_SHIM_DECLARED
typedef enum {
    PROFILE_DECODE_OK,
    PROFILE_DECODE_CORRUPT,
    PROFILE_DECODE_NEWER,
} profile_decode_result_t;

size_t profile_encode_current_blob(const profile_t *profile, void *out, size_t cap)
{
    if (!profile || !out || cap < sizeof(profile_t)) {
        return 0;
    }
    memcpy(out, profile, sizeof(profile_t));
    return sizeof(profile_t);
}

profile_decode_result_t profile_decode_blob(const void *blob, size_t len, profile_t *out, const char **err_reason)
{
    if (!blob || !out || len != sizeof(profile_t)) {
        if (err_reason) *err_reason = "bad length";
        return PROFILE_DECODE_CORRUPT;
    }
    memcpy(out, blob, sizeof(profile_t));
    return PROFILE_DECODE_OK;
}

// ---- fakes: profiles_builtin.h (LOW review item -- live_edit_name_collides()
// now also scans the read-only builtin catalogue). Off by default (empty
// catalogue) so every existing test in this file is untouched; the new
// builtin-collision test below turns it on via g_fake_builtin_on.
static bool              g_fake_builtin_on = false;
static builtin_profile_t g_fake_builtin;

bool profiles_builtin_id_valid(uint8_t id)
{
    return g_fake_builtin_on && id == PROFILE_BUILTIN_ID_BASE;
}
const builtin_profile_t *profiles_builtin_entry(uint8_t id)
{
    return profiles_builtin_id_valid(id) ? &g_fake_builtin : NULL;
}

// Pull in the real module under test, AFTER the fakes above. Same
// "#include the .c directly" convention test_zones_http.c/
// test_profile_executor_prestart.c already use for reaching file-local
// pieces.
#include "../drivers/persist/live_profile.c"
#include "../drivers/control/profile_executor_live_pickup.c"

#ifdef _WIN32
#include <direct.h>
#define LPT_MKDIR(p) _mkdir(p)
#define LPT_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define LPT_MKDIR(p) mkdir((p), 0755)
#define LPT_RMDIR(p) rmdir(p)
#endif
#include "cfg_fs.h"

/* flash_worker_wait.c (linked for pref_cfg_fs) asks whether the flash worker
 * started; on the host there is no worker, so answer yes at once. */
bool uart_bridge_ext_flash_worker_started(void)
{
    return true;
}

static const char *LPT_SCRATCH = "cfg_fs_test_live_profile";

/* The record and working profile are cfg-only (owner decision 2026-10-07):
 * mount a fresh, empty cfg scratch directory. */
static void lpt_mount_fresh_cfg(void)
{
    cfg_fs_deinit();
    static const char *const files[] = {LIVE_PROFILE_RECORD_FILE_PATH, LIVE_PROFILE_WORKING_FILE_PATH};
    for (size_t i = 0; i < 2; i++) {
        char path[600];
        snprintf(path, sizeof(path), "%s/.tmp/%s", LPT_SCRATCH, files[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", LPT_SCRATCH, files[i]);
        remove(path);
    }
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/.tmp", LPT_SCRATCH);
    LPT_RMDIR(tmp);
    LPT_RMDIR(LPT_SCRATCH);
    LPT_MKDIR(LPT_SCRATCH);
    (void)cfg_fs_init(LPT_SCRATCH, NULL);
}

static bool lpt_file_exists(const char *rel)
{
    bool e = false;
    return cfg_fs_exists(rel, &e) == ESP_OK && e;
}

// ---------------------------------------------------------------------------
// live_edit_record_t encode/decode

static void test_record_roundtrip(void)
{
    TEST_SECTION("live_edit_record_encode/decode round-trip");
    live_edit_record_t rec = {0};
    rec.version = LIVE_EDIT_RECORD_VERSION;
    rec.origin_id = 3;
    rec.working_id = LIVE_EDIT_WORKING_SLOT_ID;
    rec.origin_is_builtin = 0;
    rec.pending = 1;
    strncpy(rec.origin_name, "Bisque", sizeof(rec.origin_name) - 1);

    uint8_t buf[64];
    size_t len = live_edit_record_encode(&rec, buf, sizeof(buf));
    TEST_CHECK(len > 0, "encode returns nonzero length");

    live_edit_record_t out;
    memset(&out, 0xAA, sizeof(out));
    bool ok = live_edit_record_decode(buf, len, &out);
    TEST_CHECK(ok, "decode succeeds on a freshly-encoded record");
    TEST_CHECK(out.origin_id == 3, "origin_id round-trips");
    TEST_CHECK(out.working_id == LIVE_EDIT_WORKING_SLOT_ID, "working_id round-trips");
    TEST_CHECK(out.pending == 1, "pending round-trips");
    TEST_CHECK(strcmp(out.origin_name, "Bisque") == 0, "origin_name round-trips");
}

static void test_record_version_mismatch_discarded(void)
{
    TEST_SECTION("live_edit_record_decode -- version mismatch is discarded, not migrated");
    live_edit_record_t rec = {0};
    rec.version = LIVE_EDIT_RECORD_VERSION + 1; // a future/unknown version
    rec.origin_id = 5;

    uint8_t buf[64];
    size_t len = live_edit_record_encode(&rec, buf, sizeof(buf));
    // live_edit_record_encode always stamps the CURRENT version -- to test a
    // genuine mismatch, corrupt the version field in place after encoding.
    memcpy(buf, &rec.version, sizeof(rec.version));

    live_edit_record_t out;
    memset(&out, 0, sizeof(out));
    bool ok = live_edit_record_decode(buf, len, &out);
    TEST_CHECK(!ok, "a version-mismatched record is refused, never migrated");
}

// ---------------------------------------------------------------------------
// live_edit_can_overwrite -- structural, not a flag

static void test_overwrite_refused_for_builtin(void)
{
    TEST_SECTION("live_edit_can_overwrite -- builtin origin refused");
    live_edit_record_t rec = {0};
    rec.origin_is_builtin = 1;
    rec.origin_id = 200; // a plausible builtin id, PROFILE_BUILTIN_ID_BASE-ish
    char err[128];
    bool ok = live_edit_can_overwrite(&rec, err, sizeof(err));
    TEST_CHECK(!ok, "builtin-origin overwrite is refused");
    TEST_CHECK(err[0] != '\0', "a reason is given");
}

static void test_overwrite_refused_for_id_outside_user_range(void)
{
    TEST_SECTION("live_edit_can_overwrite -- origin_id outside user range refused even if the flag is unset");
    live_edit_record_t rec = {0};
    rec.origin_is_builtin = 0; // deliberately wrong/unset
    rec.origin_id = PROFILES_MAX_COUNT; // outside 0..PROFILES_MAX_COUNT-1
    char err[128];
    bool ok = live_edit_can_overwrite(&rec, err, sizeof(err));
    TEST_CHECK(!ok, "an out-of-range origin id is refused regardless of the flag");
}

static void test_overwrite_allowed_for_user_profile(void)
{
    TEST_SECTION("live_edit_can_overwrite -- an ordinary user profile is allowed");
    live_edit_record_t rec = {0};
    rec.origin_is_builtin = 0;
    rec.origin_id = 2;
    char err[128];
    bool ok = live_edit_can_overwrite(&rec, err, sizeof(err));
    TEST_CHECK(ok, "a user-origin record may be overwritten");
}

// ---------------------------------------------------------------------------
// live_edit_name_collides

typedef struct {
    const char *names[PROFILES_MAX_COUNT];
} fake_name_table_t;

static const char *fake_name_at(void *ctx, uint8_t id)
{
    fake_name_table_t *t = (fake_name_table_t *)ctx;
    if (id >= PROFILES_MAX_COUNT) return NULL;
    return t->names[id];
}

static void test_name_collision_case_and_whitespace_insensitive(void)
{
    TEST_SECTION("live_edit_name_collides -- case/whitespace-insensitive match refused");
    fake_name_table_t t = {0};
    t.names[0] = "Bisque Fast";
    char err[128];
    bool collides = live_edit_name_collides("  bisque fast  ", fake_name_at, &t, 0xFF, err, sizeof(err));
    TEST_CHECK(collides, "a case/whitespace-differing duplicate is refused");
}

static void test_name_collision_excludes_self(void)
{
    TEST_SECTION("live_edit_name_collides -- exclude_id lets a rename keep its own name");
    fake_name_table_t t = {0};
    t.names[3] = "Bisque Fast";
    char err[128];
    bool collides = live_edit_name_collides("Bisque Fast", fake_name_at, &t, 3, err, sizeof(err));
    TEST_CHECK(!collides, "excluding the target id's own slot avoids a false collision");
}

static void test_name_no_collision_distinct_name(void)
{
    TEST_SECTION("live_edit_name_collides -- a genuinely distinct name is accepted");
    fake_name_table_t t = {0};
    t.names[0] = "Bisque Fast";
    char err[128];
    bool collides = live_edit_name_collides("Glaze Slow", fake_name_at, &t, 0xFF, err, sizeof(err));
    TEST_CHECK(!collides, "a distinct name never collides");
}

static void test_name_collision_scans_builtin_catalogue(void)
{
    TEST_SECTION("live_edit_name_collides -- LOW review item: also scans the read-only builtin catalogue");
    fake_name_table_t t = {0}; // empty user table -- the ONLY collision source here is the builtin fake below
    memset(&g_fake_builtin, 0, sizeof(g_fake_builtin));
    memcpy((char *)g_fake_builtin.code, "C6DHSC", 7); // established pattern, see test_profiles_http.c
    g_fake_builtin_on = true;
    char err[128];
    bool collides = live_edit_name_collides("  c6dhsc  ", fake_name_at, &t, 0xFF, err, sizeof(err));
    g_fake_builtin_on = false; // restore the empty-catalogue default for every other test
    TEST_CHECK(collides, "a name matching a builtin schedule's code is refused, case/whitespace-insensitively");
    TEST_CHECK(err[0] != '\0', "a reason naming the builtin schedule is given");
}

// ---------------------------------------------------------------------------
// live_edit_decide -- top-level decision-layer entry point (plan section 5/6)

static void test_decide_save_as_refuses_name_collision(void)
{
    TEST_SECTION("live_edit_decide -- SAVE_AS refuses a name collision");
    fake_name_table_t t = {0};
    t.names[0] = "Bisque Fast";
    char err[128];
    bool ok = live_edit_decide(LIVE_EDIT_DECISION_SAVE_AS, NULL, "  bisque fast  ", false, fake_name_at, &t, err,
                                sizeof(err));
    TEST_CHECK(!ok, "a colliding save-as name is refused");
    TEST_CHECK(err[0] != '\0', "a reason is given");
}

static void test_decide_save_as_accepts_distinct_name(void)
{
    TEST_SECTION("live_edit_decide -- SAVE_AS accepts a distinct name");
    fake_name_table_t t = {0};
    t.names[0] = "Bisque Fast";
    char err[128];
    bool ok =
        live_edit_decide(LIVE_EDIT_DECISION_SAVE_AS, NULL, "Glaze Slow", false, fake_name_at, &t, err, sizeof(err));
    TEST_CHECK(ok, "a distinct save-as name is allowed");
}

static void test_decide_save_as_allows_builtin_name(void)
{
    TEST_SECTION("live_edit_decide -- Opus review nit N1: SAVE_AS naming a builtin's code is now allowed");
    // SAVE_AS writes a fresh USER slot, exactly like profiles_http_save()/
    // profile_post_handler()/the import paths -- a "Copy builtin" followed
    // by "Save As" reusing the same name is a normal, allowed save, not a
    // collision, so this must NOT scan the builtin catalogue any more.
    fake_name_table_t t = {0}; // empty user table -- only the builtin fake below could collide
    memset(&g_fake_builtin, 0, sizeof(g_fake_builtin));
    memcpy((char *)g_fake_builtin.code, "C6DHSC", 7); // established pattern, see test_name_collision_scans_builtin_catalogue
    g_fake_builtin_on = true;
    char err[128];
    bool ok =
        live_edit_decide(LIVE_EDIT_DECISION_SAVE_AS, NULL, "  c6dhsc  ", false, fake_name_at, &t, err, sizeof(err));
    g_fake_builtin_on = false; // restore the empty-catalogue default for every other test
    TEST_CHECK(ok, "a save-as name matching a builtin's code is allowed, not refused as a collision");
}

static void test_decide_overwrite_refuses_builtin_before_confirm(void)
{
    TEST_SECTION("live_edit_decide -- OVERWRITE refuses a builtin origin even with confirm=1");
    live_edit_record_t rec = {0};
    rec.origin_is_builtin = 1;
    rec.origin_id = 200;
    char err[128];
    bool ok = live_edit_decide(LIVE_EDIT_DECISION_OVERWRITE, &rec, NULL, true, NULL, NULL, err, sizeof(err));
    TEST_CHECK(!ok, "a builtin origin is refused structurally, regardless of confirm");
}

static void test_decide_overwrite_refuses_without_confirm(void)
{
    TEST_SECTION("live_edit_decide -- OVERWRITE of a user profile without confirm=1 is refused");
    live_edit_record_t rec = {0};
    rec.origin_is_builtin = 0;
    rec.origin_id = 2;
    char err[128];
    bool ok = live_edit_decide(LIVE_EDIT_DECISION_OVERWRITE, &rec, NULL, false, NULL, NULL, err, sizeof(err));
    TEST_CHECK(!ok, "a user-profile overwrite without an explicit confirm flag is refused");
    TEST_CHECK(err[0] != '\0', "a reason is given");
}

static void test_decide_overwrite_allowed_with_confirm(void)
{
    TEST_SECTION("live_edit_decide -- OVERWRITE of a user profile with confirm=1 is allowed");
    live_edit_record_t rec = {0};
    rec.origin_is_builtin = 0;
    rec.origin_id = 2;
    char err[128];
    bool ok = live_edit_decide(LIVE_EDIT_DECISION_OVERWRITE, &rec, NULL, true, NULL, NULL, err, sizeof(err));
    TEST_CHECK(ok, "an explicitly confirmed user-profile overwrite is allowed");
}

static void test_decide_discard_always_allowed(void)
{
    TEST_SECTION("live_edit_decide -- DISCARD is always allowed");
    char err[128];
    bool ok = live_edit_decide(LIVE_EDIT_DECISION_DISCARD, NULL, NULL, false, NULL, NULL, err, sizeof(err));
    TEST_CHECK(ok, "discard needs no record, name or confirmation");
}

// ---------------------------------------------------------------------------
// live_edit_should_prompt -- plan section 5's abort/trip/reboot handling

static void test_should_prompt_when_pending_and_not_running(void)
{
    TEST_SECTION("live_edit_should_prompt -- pending + not running raises the prompt");
    live_edit_record_t rec = {0};
    rec.pending = 1;
    TEST_CHECK(live_edit_should_prompt(&rec, false), "pending and not RUNNING prompts");
}

static void test_should_prompt_false_while_running(void)
{
    TEST_SECTION("live_edit_should_prompt -- pending but still RUNNING does not prompt yet");
    live_edit_record_t rec = {0};
    rec.pending = 1;
    TEST_CHECK(!live_edit_should_prompt(&rec, true), "a pending record while still running does not prompt");
}

static void test_should_prompt_false_when_not_pending(void)
{
    TEST_SECTION("live_edit_should_prompt -- nothing pending never prompts");
    live_edit_record_t rec = {0};
    rec.pending = 0;
    TEST_CHECK(!live_edit_should_prompt(&rec, false), "no pending record means no prompt even when not running");
}

static void test_should_prompt_uniform_across_abort_trip_reboot(void)
{
    TEST_SECTION("live_edit_should_prompt -- DONE, HALTED, FAULTED and a post-reboot record all reduce to the same "
                 "two facts");
    // LOW (review): the previous version of this test called
    // live_edit_should_prompt(&rec, false) FOUR times under four different
    // labels (DONE/HALTED/FAULTED/reboot) even though the function's own
    // signature -- bool live_edit_should_prompt(const live_edit_record_t
    // *rec, bool executor_running) -- has no parameter that could possibly
    // distinguish any of those four callers from one another: all four
    // calls were byte-identical, so all four either passed or failed
    // together and the test was really only checking the FIRST one. Plan
    // section 5's actual claim is narrower and honestly testable: the
    // prompt condition depends on nothing BUT (pending, executor_running),
    // so any caller in ANY of those four situations -- which all agree that
    // the executor is not RUNNING -- gets the identical answer merely
    // because they pass the identical two arguments. That is asserted once,
    // directly, rather than by repeating the same call under relabeled
    // pretenses.
    live_edit_record_t rec = {0};
    rec.pending = 1;
    TEST_CHECK(live_edit_should_prompt(&rec, false),
               "pending + not-running prompts, regardless of which not-running story (DONE/HALTED/FAULTED/reboot) "
               "the caller has -- the function has no input that could tell them apart");
}

// ---------------------------------------------------------------------------
// live_edit_check_window -- plan section 2's edit window rule

static profile_t make_test_profile(void)
{
    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "Test", sizeof(p.name) - 1);
    p.zone_mask = 0x01;
    p.segment_count = 3;
    p.segments[0].target_c = 100.0f;
    p.segments[0].ramp_c_per_hr = 60.0f;
    p.segments[0].dwell_min = 10;
    p.segments[1].target_c = 500.0f;
    p.segments[1].ramp_c_per_hr = 120.0f;
    p.segments[1].dwell_min = 20;
    p.segments[2].target_c = 900.0f;
    p.segments[2].ramp_c_per_hr = 90.0f;
    p.segments[2].dwell_min = 0;
    return p;
}

static void test_window_refuses_change_to_frozen_segment(void)
{
    TEST_SECTION("live_edit_check_window -- a change to an already-run segment is refused");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segments[0].target_c = 999.0f; // segment 0 already ran (running index is 1)
    char err[128];
    bool refused = live_edit_check_window(&running, &candidate, 1, err, sizeof(err));
    TEST_CHECK(refused, "editing a frozen (already-run) segment is refused");
}

static void test_window_allows_target_change_on_running_segment(void)
{
    TEST_SECTION("live_edit_check_window -- target_c/ramp/dwell on the RUNNING segment is allowed");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segments[1].target_c = 550.0f;
    candidate.segments[1].ramp_c_per_hr = 100.0f;
    candidate.segments[1].dwell_min = 25;
    char err[128];
    bool refused = live_edit_check_window(&running, &candidate, 1, err, sizeof(err));
    TEST_CHECK(!refused, "target_c/ramp/dwell may change on the segment currently running");
}

static void test_window_refuses_seg_kind_change_on_running_segment(void)
{
    TEST_SECTION("live_edit_check_window -- seg_kind change on the RUNNING segment is refused");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segments[1].seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    char err[128];
    bool refused = live_edit_check_window(&running, &candidate, 1, err, sizeof(err));
    TEST_CHECK(refused, "seg_kind cannot change on the running segment");
}

static void test_window_allows_future_segment_deletion(void)
{
    TEST_SECTION("live_edit_check_window -- deleting a future segment is allowed");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segment_count = 2; // drop segment 2 (future, running index is 1)
    char err[128];
    bool refused = live_edit_check_window(&running, &candidate, 1, err, sizeof(err));
    TEST_CHECK(!refused, "a future segment may be deleted");
}

static void test_window_refuses_running_segment_deletion(void)
{
    TEST_SECTION("live_edit_check_window -- deleting the RUNNING segment is refused");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segment_count = 1; // would delete segment 1, the one running
    char err[128];
    bool refused = live_edit_check_window(&running, &candidate, 1, err, sizeof(err));
    TEST_CHECK(refused, "the running segment itself cannot be deleted");
}

static void test_window_trims_follow_the_peak(void)
{
    TEST_SECTION("live_edit_check_window -- WP5a: zone trims change only while the peak segment is running or still to come");
    profile_t running = make_test_profile(); /* peak = segment 2 (900 C) */
    running.trim_seg = PROFILE_TRIM_SEG_NONE;
    profile_t candidate = running;
    candidate.zone_trim_c[0] = 5.0f;
    candidate.trim_seg = 2;
    char err[128];
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 0, err, sizeof(err)), "trims may be set before the peak runs");
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 1, err, sizeof(err)), "trims may be set on the segment before the peak");
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "trims may be set while the peak itself runs");

    /* peak in the middle: 100 / 900 / 300, running segment 2 is AFTER the peak */
    running = make_test_profile();
    running.segments[1].target_c = 900.0f;
    running.segments[2].target_c = 300.0f;
    running.trim_seg = PROFILE_TRIM_SEG_NONE;
    candidate = running;
    candidate.zone_trim_c[0] = 5.0f;
    candidate.trim_seg = 1;
    TEST_CHECK(live_edit_check_window(&running, &candidate, 2, err, sizeof(err)) && strstr(err, "zone trims") != NULL,
              "a trim change after the peak finished is refused");
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 1, err, sizeof(err)), "...but allowed while the peak runs");

    /* unchanged trims after the peak are fine, with and without trims */
    candidate = running;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "no trim change after the peak: allowed");
    running.zone_trim_c[0] = 5.0f;
    running.trim_seg = 1;
    candidate = running;
    candidate.segments[2].dwell_min = 7;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "trims carried unchanged past the peak: allowed");
    candidate.trim_seg = PROFILE_TRIM_SEG_NONE;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "trim_seg cleared to NONE after the peak: allowed (M2a)");
    candidate = running;
    candidate.zone_trim_c[0] = 0.0f;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "clearing trims after the peak finished: allowed (M2a)");
    candidate = running;
    candidate.zone_trim_c[0] = 6.0f;
    TEST_CHECK(live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "changing (not clearing) trims after the peak: refused");
}

static void test_window_clearing_trims_is_always_allowed(void)
{
    TEST_SECTION("live_edit_check_window -- WP5a review M2a/L4: clearing trims is accepted after the peak; value semantics");
    profile_t running = make_test_profile();
    running.segments[1].target_c = 900.0f;
    running.segments[2].target_c = 300.0f; /* peak = segment 1, running segment 2 is after it */
    running.zone_trim_c[0] = 5.0f;
    running.trim_seg = 1;
    char err[128];

    profile_t candidate = running;
    candidate.zone_trim_c[0] = 0.0f;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "all-zero trims accepted after the peak");
    candidate = running;
    candidate.trim_seg = PROFILE_TRIM_SEG_NONE;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "trim_seg NONE accepted after the peak");
    candidate = running;
    candidate.zone_trim_c[0] = 7.0f;
    TEST_CHECK(live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "a different trim is still refused");
    candidate = running;
    candidate.zone_trim_c[1] = 2.0f;
    TEST_CHECK(live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "a new trim on another zone is refused");

    /* An edit adding a hotter later segment after a trimmed peak can clear the trims. */
    candidate = running;
    candidate.segment_count = 4;
    candidate.segments[3].target_c = 1000.0f; /* hotter than the old peak: the peak moves, trims no longer valid */
    candidate.segments[3].ramp_c_per_hr = 60.0f;
    candidate.zone_trim_c[0] = 0.0f;
    candidate.trim_seg = PROFILE_TRIM_SEG_NONE;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)),
              "a hotter later segment plus cleared trims is accepted by the window");

    /* MED-1: a hotter later segment moves the peak; trim_seg moved to it with the SAME trim values is refused. */
    candidate = running;
    candidate.segment_count = 4;
    candidate.segments[3].target_c = 1000.0f;
    candidate.segments[3].ramp_c_per_hr = 60.0f;
    candidate.trim_seg = 3;
    err[0] = 0;
    TEST_CHECK(live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "moving trim_seg to a later peak is refused");
    TEST_CHECK(strstr(err, "zone trims") != NULL, "the refusal names the zone trims");

    /* L4: -0.0 equals 0.0 (value compare, never memcmp). */
    running.zone_trim_c[0] = 0.0f;
    running.trim_seg = PROFILE_TRIM_SEG_NONE;
    candidate = running;
    candidate.zone_trim_c[0] = -0.0f;
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "L4: -0.0 vs 0.0 is no change");
    running.zone_trim_c[1] = -0.0f;
    running.zone_trim_c[2] = 4.0f;
    running.trim_seg = 1;
    candidate = running;
    candidate.zone_trim_c[1] = 0.0f; /* -0.0 -> 0.0 while other trims stay */
    TEST_CHECK(!live_edit_check_window(&running, &candidate, 2, err, sizeof(err)), "L4: -0.0 -> 0.0 is no change, trims kept");
}

static void test_window_refuses_zone_mask_change(void)
{
    TEST_SECTION("live_edit_check_window -- zone_mask can never change while running");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.zone_mask = 0x03;
    char err[128];
    bool refused = live_edit_check_window(&running, &candidate, 1, err, sizeof(err));
    TEST_CHECK(refused, "zone_mask is refused unconditionally");
}

// ---------------------------------------------------------------------------
// profile_executor_live_pickup_check -- combines the window check with a
// caller-supplied HARD-validate seam (plan section 7/11).

static bool always_valid(void *ctx, const profile_t *candidate, char *err_msg, size_t err_cap)
{
    (void)ctx;
    (void)candidate;
    if (err_msg && err_cap) err_msg[0] = '\0';
    return true;
}

static bool always_invalid(void *ctx, const profile_t *candidate, char *err_msg, size_t err_cap)
{
    (void)ctx;
    (void)candidate;
    if (err_msg && err_cap) snprintf(err_msg, err_cap, "fake refusal");
    return false;
}

static void test_pickup_ok_when_window_and_validate_both_pass(void)
{
    TEST_SECTION("profile_executor_live_pickup_check -- OK when window and HARD validate both pass");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segments[1].target_c = 550.0f;
    char err[128];
    profile_live_pickup_result_t r =
        profile_executor_live_pickup_check(&running, &candidate, 1, always_valid, NULL, err, sizeof(err));
    TEST_CHECK(r == PROFILE_LIVE_PICKUP_OK, "pickup adopts a structurally-legal, HARD-valid candidate");
}

static void test_pickup_refuses_on_window_violation_before_validating(void)
{
    TEST_SECTION("profile_executor_live_pickup_check -- window violation refuses before the validate callback runs");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.zone_mask = 0x03; // window violation
    char err[128];
    // always_invalid would ALSO refuse -- if this test's real return code
    // were REFUSED_INVALID instead of REFUSED_WINDOW, that would prove the
    // window check was skipped, not merely that both checks agree.
    profile_live_pickup_result_t r =
        profile_executor_live_pickup_check(&running, &candidate, 1, always_invalid, NULL, err, sizeof(err));
    TEST_CHECK(r == PROFILE_LIVE_PICKUP_REFUSED_WINDOW, "the window check runs and refuses first, cheaper than validation");
}

static void test_pickup_refuses_on_hard_validate_failure(void)
{
    TEST_SECTION("profile_executor_live_pickup_check -- HARD validate refusal is reported distinctly");
    profile_t running = make_test_profile();
    profile_t candidate = running;
    candidate.segments[1].target_c = 550.0f; // window-legal
    char err[128];
    profile_live_pickup_result_t r =
        profile_executor_live_pickup_check(&running, &candidate, 1, always_invalid, NULL, err, sizeof(err));
    TEST_CHECK(r == PROFILE_LIVE_PICKUP_REFUSED_INVALID, "a window-legal but HARD-invalid candidate is refused distinctly");
    TEST_CHECK(strcmp(err, "fake refusal") == 0, "the validator's own reason is surfaced");
}

// ---------------------------------------------------------------------------
// live_profile_fork/save/load/clear -- real hal_kv (fake_kv.c) persistence,
// with read-back verification.

static void test_fork_then_load_working_and_record(void)
{
    TEST_SECTION("live_profile_fork -- persists both the working copy and the record, read-back verified");
    profile_t origin = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[128];
    bool ok = live_profile_fork(4, false, "Bisque Fast", &origin, &working, &rec, err, sizeof(err));
    TEST_CHECK(ok, "fork succeeds");
    TEST_CHECK(memcmp(&working, &origin, sizeof(profile_t)) == 0, "the working copy matches the origin verbatim");
    TEST_CHECK(rec.origin_id == 4, "record captures origin_id");
    TEST_CHECK(rec.pending == 1, "record starts pending");

    profile_t loaded;
    TEST_CHECK(live_profile_load_working(&loaded), "load_working succeeds after fork");
    TEST_CHECK(memcmp(&loaded, &origin, sizeof(profile_t)) == 0, "loaded working copy matches origin");

    live_edit_record_t loaded_rec;
    TEST_CHECK(live_profile_load_record(&loaded_rec), "load_record succeeds after fork");
    TEST_CHECK(loaded_rec.origin_id == 4, "loaded record's origin_id round-trips");

    // Cleanup for the next test's fresh fork() to not see this as "already pending".
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_fork_is_idempotent_when_already_pending(void)
{
    TEST_SECTION("live_profile_fork -- a second fork for the SAME origin_id while one is pending returns the "
                 "EXISTING working copy");
    // MEDIUM-1 (review) note: this test used to re-fork with a DIFFERENT
    // origin_id (6) here and asserted that call still "succeeded", which is
    // exactly the bug MEDIUM-1 fixed -- a second, unrelated run's fork must
    // now be REFUSED, not silently handed the first run's stale working
    // copy (see test_fork_refuses_pending_for_different_origin() below,
    // which covers that case for real). What this test is actually meant to
    // prove -- idempotency -- only makes sense for the SAME origin_id
    // calling fork() twice (e.g. a client retrying its own request), so the
    // second call below now reuses origin_id 5.
    profile_t origin = make_test_profile();
    profile_t working1, working2;
    live_edit_record_t rec1, rec2;
    char err[128];
    TEST_CHECK(live_profile_fork(5, false, "Original", &origin, &working1, &rec1, err, sizeof(err)),
               "first fork succeeds");

    profile_t different_origin = make_test_profile();
    different_origin.segments[0].target_c = 12345.0f; // would be visibly different if re-forked
    TEST_CHECK(live_profile_fork(5, false, "Original", &different_origin, &working2, &rec2, err, sizeof(err)),
               "second fork call for the SAME origin_id succeeds (idempotent, does not error)");
    TEST_CHECK(rec2.origin_id == 5, "the EXISTING record's origin_id round-trips");
    TEST_CHECK(working2.segments[0].target_c != 12345.0f,
               "the existing working copy is untouched by the second call, not re-forked from the new origin");

    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

/* REVIEW_WEBFX7 LOW-4: a web fork + web edit that land while the LCD fork waits for the save lock must be seen by
 * the pending check (check and origin save are one section under the lock), never overwritten by the origin. */
static profile_t s_low4_origin, s_low4_edit;
static void low4_web_fork_and_edit(void)
{
    char e[128];
    profile_t w;
    live_edit_record_t r;
    (void)live_profile_fork(7, false, "Orig", &s_low4_origin, &w, &r, e, sizeof(e));
    (void)live_profile_save_working(&s_low4_edit, e, sizeof(e));
}

static void test_fork_gen_check_and_save_are_atomic(void)
{
    TEST_SECTION("live_profile_fork_gen -- a web fork+edit racing the LCD fork is not overwritten by the origin");
    s_low4_origin = make_test_profile();
    s_low4_edit = make_test_profile();
    s_low4_edit.segments[0].target_c = 777.0f;
    profile_t working;
    live_edit_record_t rec;
    uint32_t gen = 0;
    bool forked = true;
    char err[128];
    g_test_stub_semaphore_take_hook = low4_web_fork_and_edit;
    bool ok = live_profile_fork_gen(7, false, "Orig", &s_low4_origin, &working, &rec, &gen, &forked, err, sizeof(err));
    g_test_stub_semaphore_take_hook = 0;
    TEST_CHECK(ok, "fork_gen succeeds (reuses the pending record)");
    TEST_CHECK(!forked, "this call did not fork");
    TEST_CHECK(working.segments[0].target_c == 777.0f, "returned working copy is the web edit");
    profile_t loaded;
    TEST_CHECK(live_profile_load_working(&loaded) && loaded.segments[0].target_c == 777.0f,
               "the stored working copy is still the web edit, not the origin");
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_save_working_bumps_generation(void)
{
    TEST_SECTION("live_profile_save_working -- bumps the generation counter the executor polls");
    uint32_t before = live_profile_generation();
    profile_t p = make_test_profile();
    char err[128];
    TEST_CHECK(live_profile_save_working(&p, err, sizeof(err)), "save_working succeeds");
    TEST_CHECK(live_profile_generation() != before, "generation counter moves on a successful save");
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_save_working_if_gen(void)
{
    TEST_SECTION("A1 live_profile_save_working_if_gen -- compare-and-save, reports its own generation");
    profile_t p = make_test_profile();
    char err[128];
    uint32_t g0 = live_profile_generation();
    uint32_t out = 0;
    TEST_CHECK(live_profile_save_working_if_gen(&p, true, g0 + 1u, &out, err, sizeof(err)) == LIVE_SAVE_STALE,
               "stale expected generation is refused");
    TEST_CHECK(live_profile_generation() == g0, "stale refusal does not bump");
    TEST_CHECK(live_profile_save_working_if_gen(&p, true, g0, &out, err, sizeof(err)) == LIVE_SAVE_OK,
               "matching generation saves");
    TEST_CHECK(out == g0 + 1u && out == live_profile_generation(), "out_gen is the generation of this save");
    TEST_CHECK(live_profile_save_working_if_gen(&p, false, 12345u, &out, err, sizeof(err)) == LIVE_SAVE_OK,
               "check_gen=false ignores the expected value");
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_clear_is_idempotent(void)
{
    TEST_SECTION("live_profile_clear -- calling it with nothing pending is not an error");
    char err[128];
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "first clear (nothing pending) succeeds");
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "second clear (still nothing pending) also succeeds");

    live_edit_record_t rec;
    TEST_CHECK(!live_profile_load_record(&rec), "no record is readable after clear");
}

// ---------------------------------------------------------------------------
// MEDIUM-1 (review): live_profile_fork() and live_profile_load_working_for_
// origin() must both refuse a pending record left over from a DIFFERENT
// run's undecided edit -- a stale pending record from a previous firing
// must never be silently adopted by a new one.

static void test_fork_refuses_pending_for_different_origin(void)
{
    TEST_SECTION("live_profile_fork -- MEDIUM-1: a pending record for a DIFFERENT origin_id is refused, not adopted");
    profile_t origin_a = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[128];
    TEST_CHECK(live_profile_fork(7, false, "Run A", &origin_a, &working, &rec, err, sizeof(err)),
               "first fork (origin 7) succeeds");

    profile_t origin_b = make_test_profile();
    origin_b.segments[0].target_c = 54321.0f; // would be visibly different if wrongly adopted
    profile_t working2;
    live_edit_record_t rec2;
    bool ok = live_profile_fork(8, false, "Run B", &origin_b, &working2, &rec2, err, sizeof(err));
    TEST_CHECK(!ok, "a second run (origin 8) is refused while origin 7's edit is still pending, not silently handed "
                     "origin 7's stale working copy");
    TEST_CHECK(err[0] != '\0', "a reason is given");

    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_load_working_for_origin_refuses_foreign_id(void)
{
    TEST_SECTION("live_profile_load_working_for_origin -- MEDIUM-1: refuses a pending record for a different run");
    profile_t origin = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[128];
    TEST_CHECK(live_profile_fork(9, false, "Run C", &origin, &working, &rec, err, sizeof(err)), "fork (origin 9) succeeds");

    profile_t out;
    TEST_CHECK(live_profile_load_working_for_origin(9, &out) == LIVE_PROFILE_LOAD_OK,
               "the SAME origin_id (9) may load the pending working copy");
    TEST_CHECK(live_profile_load_working_for_origin(10, &out) == LIVE_PROFILE_LOAD_NONE_FOR_ORIGIN,
               "a DIFFERENT origin_id (10) is refused even though a pending record exists -- and definitively so, "
               "since this is a fact about the persisted record, not a transient hiccup (HIGH, 2026-09-19)");
    TEST_CHECK(live_profile_has_pending_for_origin(9), "has_pending_for_origin agrees for the real origin");
    TEST_CHECK(!live_profile_has_pending_for_origin(10), "has_pending_for_origin agrees for the foreign origin");

    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_load_working_for_origin_permanent_on_missing_blob(void)
{
    TEST_SECTION("live_profile_load_working_for_origin -- pass-3 review fix: a pending record whose working blob "
                 "is MISSING (hal_kv_get_blob returns HAL_NOT_FOUND) is PERMANENT, not TRANSIENT -- otherwise this "
                 "spins forever the same way the original HIGH bug did, just one layer deeper");
    profile_t origin = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[128];
    TEST_CHECK(live_profile_fork(11, false, "Run D", &origin, &working, &rec, err, sizeof(err)),
               "fork (origin 11) succeeds, writing both the record and the working blob");

    // Delete just the working blob out from under the still-pending record --
    // the record alone is not enough to load.
    TEST_CHECK(pref_cfg_fs_remove(LIVE_PROFILE_WORKING_FILE_PATH) == ESP_OK, "removing the working file succeeds");

    profile_t out;
    live_profile_load_result_t r = live_profile_load_working_for_origin(11, &out);
    TEST_CHECK(r == LIVE_PROFILE_LOAD_PERMANENT,
               "a missing working blob for a still-pending record is a definitive, non-retryable outcome");

    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

static void test_load_working_for_origin_permanent_on_decode_failure(void)
{
    TEST_SECTION("live_profile_load_working_for_origin -- pass-3 review fix: a pending record whose working blob "
                 "reads back fine but fails to DECODE (wrong length, per this file's profile_decode_blob() fake) "
                 "is ALSO PERMANENT, not TRANSIENT -- the bytes that exist right now will never decode differently "
                 "on a retry");
    profile_t origin = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[128];
    TEST_CHECK(live_profile_fork(13, false, "Run F", &origin, &working, &rec, err, sizeof(err)),
               "fork (origin 13) succeeds");

    // Overwrite the working blob with fewer bytes than sizeof(profile_t) --
    // hal_kv_get_blob() succeeds (a shorter blob genuinely exists), but this
    // file's profile_decode_blob() fake rejects any length != sizeof(profile_t).
    uint8_t short_blob[4] = {0, 1, 2, 3};
    TEST_CHECK(pref_cfg_fs_commit(LIVE_PROFILE_WORKING_FILE_PATH, short_blob, sizeof(short_blob), 99,
                                  "test short working blob") == ESP_OK,
               "writing a too-short blob over the working file succeeds");

    profile_t out;
    live_profile_load_result_t r = live_profile_load_working_for_origin(13, &out);
    TEST_CHECK(r == LIVE_PROFILE_LOAD_PERMANENT, "a blob that reads back but fails to decode is definitive too");

    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
}

// ---------------------------------------------------------------------------
// HIGH-1 (review): profile_live_pickup_should_advance_generation() -- the
// pure decision this fix extracted so the real defect (the tick loop
// consuming a generation before it had actually looked at the candidate)
// is host-testable at all, since executor_task_entry()'s real tick loop is
// not reachable from a host test (see test_profile_executor_prestart.c's
// own doc comments on that point). This is this fix's proxy for "an edit
// made while PAUSED is picked up on resume": PROFILE_LIVE_PICKUP_POLL_NOT_
// RUNNING (what a poll made while paused reaches) must never advance the
// generation, so the SAME generation is still "new" on the tick that finds
// RUNNING again.

static void test_cfg_only_storage(void)
{
    TEST_SECTION("live_profile -- record and working profile are cfg files only; saves never touch NVS");
    lpt_mount_fresh_cfg();
    profile_t origin = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[160];
    TEST_CHECK(live_profile_fork(3, false, "Cfg Only", &origin, &working, &rec, err, sizeof(err)), "fork succeeds");
    TEST_CHECK(lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH), "record file written");
    TEST_CHECK(lpt_file_exists(LIVE_PROFILE_WORKING_FILE_PATH), "working file written");
    uint8_t buf[256];
    size_t len = sizeof(buf);
    TEST_CHECK(nvs_legacy_get(NVS_KEY_LIVE_RECORD, buf, &len, NULL) != HAL_OK, "no NVS record was written");
    uint8_t big[PROFILE_BLOB_MAX_SIZE];
    len = sizeof(big);
    TEST_CHECK(nvs_legacy_get(NVS_KEY_LIVE_PROFILE, big, &len, NULL) != HAL_OK, "no NVS working profile written");
    bool fv = false, nv = true, dv = true;
    uint32_t fr = 0, nr = 0;
    live_profile_get_dualwrite_status(&fv, &fr, &nv, &nr, &dv);
    TEST_CHECK(fv && fr >= 1 && !nv && !dv, "status: record file valid, no NVS side, not diverged");
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
    TEST_CHECK(!lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH) && !lpt_file_exists(LIVE_PROFILE_WORKING_FILE_PATH),
               "clear removes both files");
}

static void test_saves_refused_from_unsafe_stack(void)
{
    TEST_SECTION("live_profile -- save_record/save_working/clear refuse from a stack that cannot write flash, "
                 "and write nothing");
    lpt_mount_fresh_cfg();
    profile_t origin = make_test_profile();
    live_edit_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.version = LIVE_EDIT_RECORD_VERSION;
    rec.origin_id = 4;
    rec.working_id = LIVE_EDIT_WORKING_SLOT_ID;
    rec.pending = 1;
    strncpy(rec.origin_name, "Unsafe", sizeof(rec.origin_name) - 1);
    char err[160] = {0};
    /* 1. Worker unavailable: the write is refused (guard stays strict), nothing persists. */
    flash_hop_stub_reset();
    g_flash_hop_stub_fail = true;
    fake_kv_set_write_safe_here(false);
    bool rec_ok = live_profile_save_record(&rec, err, sizeof(err));
    bool rec_msg = strstr(err, "hop failed") != NULL;
    err[0] = '\0';
    bool work_ok = live_profile_save_working(&origin, err, sizeof(err));
    bool work_msg = strstr(err, "hop failed") != NULL;
    fake_kv_set_write_safe_here(true);
    TEST_CHECK(!rec_ok && rec_msg, "save_record refused from a PSRAM stack when the worker hop fails");
    TEST_CHECK(!work_ok && work_msg, "save_working refused from a PSRAM stack when the worker hop fails");
    TEST_CHECK(!lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH), "no record file was written");
    TEST_CHECK(!lpt_file_exists(LIVE_PROFILE_WORKING_FILE_PATH), "no working file was written");
    /* 2. Worker available: the PSRAM-stack caller's write hops and persists. */
    flash_hop_stub_reset();
    err[0] = '\0';
    fake_kv_set_write_safe_here(false);
    rec_ok = live_profile_save_record(&rec, err, sizeof(err));
    work_ok = live_profile_save_working(&origin, err, sizeof(err));
    fake_kv_set_write_safe_here(true);
    TEST_CHECK(rec_ok && work_ok, "PSRAM-stack save_record/save_working succeed through the flash worker");
    TEST_CHECK(g_flash_hop_stub_dispatches >= 2, "both writes were dispatched to the flash worker");
    TEST_CHECK(lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH), "record file persisted via the worker");
    TEST_CHECK(lpt_file_exists(LIVE_PROFILE_WORKING_FILE_PATH), "working file persisted via the worker");
    TEST_CHECK(live_profile_save_record(&rec, err, sizeof(err)), "the same record saves once the stack is safe");
    /* 3. clear from a PSRAM stack hops too and removes both files. */
    flash_hop_stub_reset();
    err[0] = '\0';
    fake_kv_set_write_safe_here(false);
    bool clr_ok = live_profile_clear(err, sizeof(err));
    fake_kv_set_write_safe_here(true);
    TEST_CHECK(clr_ok, "PSRAM-stack live_profile_clear succeeds through the flash worker");
    TEST_CHECK(g_flash_hop_stub_dispatches >= 1, "the clear was dispatched to the flash worker");
    TEST_CHECK(!lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH), "record file removed via the worker");
}

static void test_save_refused_when_cfg_unmounted(void)
{
    TEST_SECTION("live_profile -- with cfg unmounted a fork/save is REFUSED with a message naming cfg");
    lpt_mount_fresh_cfg();
    cfg_fs_deinit();
    profile_t origin = make_test_profile();
    profile_t working;
    live_edit_record_t rec;
    char err[160] = {0};
    TEST_CHECK(!live_profile_fork(3, false, "No Cfg", &origin, &working, &rec, err, sizeof(err)),
               "fork refused when cfg is unmounted");
    TEST_CHECK(strstr(err, "cfg") != NULL, "the refusal names cfg");
    err[0] = '\0';
    TEST_CHECK(!live_profile_save_working(&origin, err, sizeof(err)), "save_working refused when unmounted");
    TEST_CHECK(strstr(err, "format_confirm") != NULL, "and points at format_confirm");
    live_edit_record_t r2;
    TEST_CHECK(!live_profile_load_record(&r2), "nothing was written to fall back on");
    lpt_mount_fresh_cfg();
}

static void test_legacy_nvs_migrates_to_cfg(void)
{
    TEST_SECTION("live_profile -- a legacy NVS record + working profile are read as fallback and migrated by start()");
    lpt_mount_fresh_cfg();
    profile_t origin = make_test_profile();
    live_edit_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.version = LIVE_EDIT_RECORD_VERSION;
    rec.origin_id = 6;
    rec.working_id = LIVE_EDIT_WORKING_SLOT_ID;
    rec.pending = 1;
    strncpy(rec.origin_name, "Legacy", sizeof(rec.origin_name) - 1);
    uint8_t rbuf[64];
    size_t rlen = live_edit_record_encode(&rec, rbuf, sizeof(rbuf));
    uint8_t wbuf[PROFILE_BLOB_MAX_SIZE];
    size_t wlen = profile_encode_current_blob(&origin, wbuf, sizeof(wbuf));
    TEST_CHECK(rlen > 0 && wlen > 0, "test setup: encode the legacy blobs");
    hal_kv_handle_t h;
    TEST_CHECK(hal_kv_open(&h, NVS_NAMESPACE, HAL_KV_MODE_READ_WRITE, LIVE_PROFILE_NVS_PARTITION) == HAL_OK,
               "test setup: open the legacy partition");
    hal_kv_set_blob(&h, NVS_KEY_LIVE_RECORD, rbuf, rlen);
    hal_kv_set_blob(&h, NVS_KEY_LIVE_PROFILE, wbuf, wlen);
    hal_kv_commit(&h);
    hal_kv_close(&h);

    live_edit_record_t got;
    profile_t gotp;
    TEST_CHECK(live_profile_load_record(&got) && got.origin_id == 6, "the legacy record is readable as the fallback");
    TEST_CHECK(live_profile_load_working(&gotp), "the legacy working profile is readable as the fallback");
    TEST_CHECK(!lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH), "precondition: no cfg record file yet");

    live_profile_start();
    TEST_CHECK(lpt_file_exists(LIVE_PROFILE_RECORD_FILE_PATH), "start() migrated the record into cfg");
    TEST_CHECK(lpt_file_exists(LIVE_PROFILE_WORKING_FILE_PATH), "start() migrated the working profile into cfg");
    uint8_t chk[256];
    size_t clen = sizeof(chk);
    TEST_CHECK(nvs_legacy_get(NVS_KEY_LIVE_RECORD, chk, &clen, NULL) == HAL_OK, "start() did not erase the NVS copy");

    char err[160];
    TEST_CHECK(live_profile_clear(err, sizeof(err)), "clear succeeds");
    clen = sizeof(chk);
    TEST_CHECK(nvs_legacy_get(NVS_KEY_LIVE_RECORD, chk, &clen, NULL) != HAL_OK, "clear erased the NVS record");
    TEST_CHECK(!live_profile_load_record(&got), "after clear the NVS fallback cannot resurrect the edit");
    TEST_CHECK(!live_profile_load_working(&gotp), "nor the working profile");
}

static void test_should_advance_generation_false_when_not_running(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- HIGH-1: NOT_RUNNING never consumes the generation "
                 "(a paused edit is picked up on resume)");
    TEST_CHECK(!profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_NOT_RUNNING,
                                                               PROFILE_LIVE_PICKUP_OK),
               "PAUSED/FAULTED leaves the generation unconsumed regardless of what `result` happens to hold");
}

static void test_should_advance_generation_false_on_malloc_failure(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- HIGH-1: a transient malloc failure never "
                 "consumes the generation either");
    TEST_CHECK(!profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_MALLOC_FAILED,
                                                               PROFILE_LIVE_PICKUP_OK),
               "a transient failure must be retried next tick, not silently marked seen");
}

static void test_should_advance_generation_true_when_not_applicable(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- HIGH (2026-09-19): NOT_APPLICABLE (no record at "
                 "all, not pending, or a foreign origin_id) DOES consume the generation -- it is a definitive fact "
                 "about the persisted state, not a transient hiccup. Without this, a live_profile_clear() that "
                 "leaves no pending record behind would bump the generation once and this poll would re-observe it "
                 "as \"new\" on every tick forever.");
    TEST_CHECK(profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_NOT_APPLICABLE,
                                                              PROFILE_LIVE_PICKUP_OK),
               "nothing exists for this run's origin_id to ever adopt for this generation");
}

static void test_should_advance_generation_false_when_load_transient(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- HIGH (2026-09-19): LOAD_TRANSIENT (a record IS "
                 "pending for this run but its blob failed to load) never consumes the generation");
    TEST_CHECK(!profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_LOAD_TRANSIENT,
                                                               PROFILE_LIVE_PICKUP_OK),
               "unlike NOT_APPLICABLE, this is not a definitive answer -- the blob may load fine next tick");
}

static void test_should_advance_generation_true_when_checked_ok(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- HIGH-1: CHECKED+OK advances the generation");
    TEST_CHECK(profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_CHECKED, PROFILE_LIVE_PICKUP_OK),
               "the candidate was actually evaluated and adopted -- safe to mark this generation seen");
}

static void test_should_advance_generation_true_when_checked_refused(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- HIGH-1: CHECKED+a REFUSED_* result ALSO advances "
                 "the generation");
    TEST_CHECK(profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_CHECKED,
                                                              PROFILE_LIVE_PICKUP_REFUSED_WINDOW),
               "a definitive refusal is still a definitive answer -- re-evaluating an unchanged generation forever "
               "would never let the operator's NEXT edit be seen as new");
    TEST_CHECK(profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_CHECKED,
                                                              PROFILE_LIVE_PICKUP_REFUSED_INVALID),
               "same for a HARD-validate refusal");
}

static void test_should_advance_generation_true_when_load_permanent(void)
{
    TEST_SECTION("profile_live_pickup_should_advance_generation -- pass-3 review fix: LOAD_PERMANENT (a record IS "
                 "pending but its blob can never be loaded) DOES consume the generation, unlike LOAD_TRANSIENT");
    TEST_CHECK(profile_live_pickup_should_advance_generation(PROFILE_LIVE_PICKUP_POLL_LOAD_PERMANENT,
                                                              PROFILE_LIVE_PICKUP_OK),
               "a permanently unloadable pending edit is a definitive fact -- nothing to re-check on the next tick");
}

// ---------------------------------------------------------------------------
// Pass-3 review fix (2026-09-19): the adopt-time io_seg remaining_s
// re-derivation, extracted to profile_executor_live_pickup.c specifically so
// its bound (the original defect: indexed candidate->segments[] by the OLD
// profile's segment_count) is host-testable.

static void test_io_seg_rederive_count_bounds_by_smaller_count(void)
{
    TEST_SECTION("profile_live_pickup_io_seg_rederive_count -- pass-3 review fix: bounded by the SMALLER of the "
                 "old and new segment_count, not just the old one");
    TEST_CHECK(profile_live_pickup_io_seg_rederive_count(5, 5, 8) == 5, "equal counts: no clamp needed");
    TEST_CHECK(profile_live_pickup_io_seg_rederive_count(5, 2, 8) == 2,
               "a live edit that SHORTENS the profile (legal down to segment_index + 1) must bound by the NEW, "
               "smaller count -- this is exactly the bug: bounding by 5 here would index candidate->segments[2..4], "
               "past its own segment_count of 2");
    TEST_CHECK(profile_live_pickup_io_seg_rederive_count(2, 5, 8) == 2,
               "a live edit that LENGTHENS the profile must still bound by the OLD, smaller count -- there is no "
               "old io_seg_runtime_t state for segments the run never reached yet");
    TEST_CHECK(profile_live_pickup_io_seg_rederive_count(5, 5, 3) == 3, "max_segments still clamps as before");
}

static void test_io_seg_rederive_remaining_s_carries_elapsed_time(void)
{
    TEST_SECTION("profile_live_pickup_rederive_remaining_s -- pass-3 review fix: re-derives remaining_s from "
                 "elapsed time under the OLD dwell, applied to the NEW dwell");
    // Old dwell 10 min (600 s), 400 s elapsed (200 s remaining) -> new dwell
    // 20 min (1200 s): 1200 - 400 = 800 s remaining.
    TEST_CHECK(profile_live_pickup_rederive_remaining_s(10, 200.0f, 20) == 800.0f,
               "elapsed time carries over onto the new, longer dwell");
    // Old dwell 10 min, 400 s elapsed, new dwell SHORTER than elapsed (2 min
    // = 120 s) -> floors at 0, does not go negative.
    TEST_CHECK(profile_live_pickup_rederive_remaining_s(10, 200.0f, 2) == 0.0f,
               "a new dwell shorter than the time already elapsed floors at 0, never negative "
               "(this is exactly what a negative resulting dwell_remaining_s would otherwise look like)");
    // Unchanged dwell: remaining_s should come back unchanged.
    TEST_CHECK(profile_live_pickup_rederive_remaining_s(10, 350.0f, 10) == 350.0f,
               "an unchanged dwell_min is a no-op");
}

static void test_dwell_target_changed_clears_dwell(void)
{
    TEST_SECTION("profile_live_pickup_dwell_target_changed -- CL-01: only a dwelling segment with a changed target");
    TEST_CHECK(profile_live_pickup_dwell_target_changed(true, 600.0f, 1000.0f), "dwelling + new target -> clear dwell");
    TEST_CHECK(!profile_live_pickup_dwell_target_changed(true, 600.0f, 600.0f), "dwelling + same target -> keep dwell");
    TEST_CHECK(!profile_live_pickup_dwell_target_changed(false, 600.0f, 1000.0f), "ramping + new target -> nothing to clear");
}

// STALLEND (review L1): a live edit that changes the plan restarts the stall window; an identical re-save does not.
static void test_plan_changed_restarts_stall_window(void)
{
    TEST_SECTION("profile_live_pickup_plan_changed -- STALLEND: only an edit of the plan counts");
    static profile_t a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.segment_count = 2;
    a.segments[0].target_c = 1100.0f;
    a.segments[1].target_c = 1212.0f;
    b = a;
    TEST_CHECK(!profile_live_pickup_plan_changed(&a, &b), "an identical re-save is not a change");
    b.segments[1].target_c = 1280.0f;
    TEST_CHECK(profile_live_pickup_plan_changed(&a, &b), "a hotter peak (a different firing cone) is a change");
    b = a;
    b.segments[0].ramp_c_per_hr += 10.0f;
    TEST_CHECK(profile_live_pickup_plan_changed(&a, &b), "a changed ramp rate is a change");
    b = a;
    b.segment_count = 1;
    TEST_CHECK(profile_live_pickup_plan_changed(&a, &b), "a shortened plan is a change");
    b = a;
    b.zone_trim_c[1] = 5.0f;
    TEST_CHECK(profile_live_pickup_plan_changed(&a, &b), "a per-zone peak trim is a change");
    b = a;
    b.name[0] = 'x';
    TEST_CHECK(!profile_live_pickup_plan_changed(&a, &b), "a renamed profile with the same segments is not a change of the plan");
    TEST_CHECK(profile_live_pickup_plan_changed(NULL, &b) && profile_live_pickup_plan_changed(&a, NULL), "a missing profile counts as a change (restart, never keep stale evidence)");
}

int main(void)
{
    // fake_kv.c (the host hal_kv backend) requires every partition to be
    // explicitly initialized before hal_kv_open() will succeed against it --
    // same requirement test_profiles_http.c's nvs_stub_reset() documents.
    // LIVE_PROFILE_NVS_PARTITION's literal ("profiles_nvs") is duplicated
    // here rather than referencing the macro, since that macro is private to
    // live_profile.c and this call must run before that file's #include below.
    hal_kv_init_partition("profiles_nvs");

    test_record_roundtrip();
    test_record_version_mismatch_discarded();
    test_overwrite_refused_for_builtin();
    test_overwrite_refused_for_id_outside_user_range();
    test_overwrite_allowed_for_user_profile();
    test_name_collision_case_and_whitespace_insensitive();
    test_name_collision_excludes_self();
    test_name_no_collision_distinct_name();
    test_name_collision_scans_builtin_catalogue();
    test_decide_save_as_refuses_name_collision();
    test_decide_save_as_accepts_distinct_name();
    test_decide_save_as_allows_builtin_name();
    test_decide_overwrite_refuses_builtin_before_confirm();
    test_decide_overwrite_refuses_without_confirm();
    test_decide_overwrite_allowed_with_confirm();
    test_decide_discard_always_allowed();
    test_should_prompt_when_pending_and_not_running();
    test_should_prompt_false_while_running();
    test_should_prompt_false_when_not_pending();
    test_should_prompt_uniform_across_abort_trip_reboot();
    test_window_refuses_change_to_frozen_segment();
    test_window_allows_target_change_on_running_segment();
    test_window_refuses_seg_kind_change_on_running_segment();
    test_window_allows_future_segment_deletion();
    test_window_refuses_running_segment_deletion();
    test_window_refuses_zone_mask_change();
    test_window_trims_follow_the_peak();
    test_window_clearing_trims_is_always_allowed();
    test_pickup_ok_when_window_and_validate_both_pass();
    test_dwell_target_changed_clears_dwell();
    test_plan_changed_restarts_stall_window();
    test_pickup_refuses_on_window_violation_before_validating();
    test_pickup_refuses_on_hard_validate_failure();
    lpt_mount_fresh_cfg();
    test_cfg_only_storage();
    test_saves_refused_from_unsafe_stack();
    test_save_refused_when_cfg_unmounted();
    test_legacy_nvs_migrates_to_cfg();
    lpt_mount_fresh_cfg();
    test_save_working_if_gen();
    test_clear_is_idempotent(); // run before the fork tests so state starts clean
    test_fork_then_load_working_and_record();
    test_fork_is_idempotent_when_already_pending();
    test_fork_gen_check_and_save_are_atomic();
    test_save_working_bumps_generation();
    test_fork_refuses_pending_for_different_origin();
    test_load_working_for_origin_refuses_foreign_id();
    test_load_working_for_origin_permanent_on_missing_blob();
    test_load_working_for_origin_permanent_on_decode_failure();
    test_should_advance_generation_false_when_not_running();
    test_should_advance_generation_false_on_malloc_failure();
    test_should_advance_generation_true_when_not_applicable();
    test_should_advance_generation_false_when_load_transient();
    test_should_advance_generation_true_when_checked_ok();
    test_should_advance_generation_true_when_checked_refused();
    test_should_advance_generation_true_when_load_permanent();
    test_io_seg_rederive_count_bounds_by_smaller_count();
    test_io_seg_rederive_remaining_s_carries_elapsed_time();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    return 0;
}
