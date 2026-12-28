// Host tests for safety_ceiling_sync.c's DIVERGENCE ENFORCEMENT path --
// the 2026-09-14 owner decision, verbatim: "if a config doesn't land and
// match on both sides then alarm and dissable heaters." Named by
// safety_ceiling_sync.h's own doc comment on
// safety_ceiling_sync_set_disable_heat_hooks() since that feature landed,
// but this file did not exist until the 2026-09-14 opus review (defect 3,
// docs/audits/pico_ceiling_mirror_and_rate_guard_2026-09-14.md) found the
// citation dangling -- the enforcement path (hooks firing, the latch, the
// target_known exclusion, and the uninstalled-hook case) had NO test at
// all. This file closes that gap using the REAL production functions
// (safety_ceiling_sync_reconcile_on_link_up(), safety_ceiling_sync_set_
// disable_heat_hooks(), safety_ceiling_sync_is_diverged()) -- not a mirror
// or a reimplementation.
//
// This is its own, separate executable (see build_host_tests.ps1): it
// fakes zones_config_is_valid()/zones_config_get_temp_limits(),
// safety_cfg_store_param_count()/_get_by_index() and safety_cfg_http_
// set_and_confirm_f32() itself, own bodies -- linking the REAL
// zones_config_*/safety_cfg_store.c/safety_cfg_http.c would pull in the
// whole NVS/httpd ecosystem those files own, which this file has no
// business depending on just to drive safety_ceiling_sync.c's divergence
// enforcement. Same "fake the seam, link the real file under test"
// convention as test_safety_ceiling_policy.c/test_zones_http.c.
//
// WHAT THIS FILE MUST PROVE (2026-09-14 opus review, defect 3):
//  1. A real divergence (ESP has a target, Pico's confirmed ceiling
//     disagrees or is unconfirmed) fires BOTH installed hooks
//     (all-relays-off, halt-run) and safety_ceiling_sync_is_diverged()
//     reports true with a non-empty reason.
//  2. LATCH BEHAVIOUR: the hooks fire on every tick a divergence persists
//     (not just the first), and once the sides agree again, is_diverged()
//     clears (reason resets to empty) and the hooks stop being called.
//  3. TARGET_KNOWN EXCLUSION: a fresh/all-zero ESP config (no positive
//     max_temp_c anywhere -- target_known == false) is NEVER reported as a
//     divergence, regardless of what the Pico side holds -- a
//     never-configured board must not alarm on every tick before anyone
//     has set a zone ceiling.
//  4. THE UNINSTALLED-HOOK CASE (2026-09-14 opus review defect 2's actual
//     bug): with NO hooks installed (the default -- every existing host
//     test, and the real ESP during the boot window before main_control_
//     bringup.c installs them), a real divergence still sets is_diverged()
//     true (the verdict readiness_gate.c/readiness_http.c actually read is
//     never wrong) but calls nothing -- proving the NULL-hook path is a
//     safe no-op, not a crash, which is what makes defect 2's "log an
//     action not taken" a truthfulness bug rather than a null-pointer bug.
//
// NEGATIVE TEST (2026-09-14, run and recorded below in this header
// comment's own commit history -- see docs/audits/divergence_message_and_
// enforcement_test_2026-09-14.md for the actual RED/restore transcript):
// commenting out the `if (s_disable_all_relays_off) { s_disable_all_relays_
// off(); }` call in enforce_ceiling_divergence() (safety_ceiling_sync.c)
// fails test_divergence_fires_both_hooks() below (relays_off_calls stays 0).
// Restore BY HAND (re-add the two lines exactly), delete App/test/build,
// and rebuild from scratch before trusting a green result again -- this
// repo has shipped vacuous checks and a test that never reached the code
// it named; this file exists specifically to stop being the next one.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "fake_time.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "MAX31856.h"
#include "backup_restore_state.h"
#include "config_divergence.h"
#include "safety_cfg_write.h"
#include "safety_cfg_store.h"
#include "safety_ceiling_sync.h"
#include "safety_cfg_writer_guard.h"

// ---------------------------------------------------------------------
// Fake: backup_import_restore_in_flight() -- the real backup_import.c is
// not linked into this executable (same reasoning as every other fake in
// this file: it would pull in the whole httpd/NVS ecosystem). Defaults
// false (no restore running), matching every existing test in this file
// unless test_divergence_during_backup_restore() below opts in.
// ---------------------------------------------------------------------
static bool s_restore_in_flight = false;

bool backup_import_restore_in_flight(void)
{
    return s_restore_in_flight;
}

// ---------------------------------------------------------------------
// Fakes: zones_config_*() -- the ESP's own live zone-ceiling source.
// Empty/zero by default (every zone's max_temp_c == 0.0f, i.e.
// target_known == false), same "off by default, a test that wants a real
// target sets it explicitly" convention as test_zones_http.c's s_cfg_rows.
// ---------------------------------------------------------------------
static bool s_zones_valid = true;
static float s_zone_max_temp_c[MAX31856_CHANNEL_COUNT];

static void fake_zones_reset(void)
{
    s_zones_valid = true;
    memset(s_zone_max_temp_c, 0, sizeof(s_zone_max_temp_c));
}

bool zones_config_is_valid(void)
{
    return s_zones_valid;
}

bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (zone_index >= MAX31856_CHANNEL_COUNT) {
        return false;
    }
    if (out_max_temp_c) {
        *out_max_temp_c = s_zone_max_temp_c[zone_index];
    }
    if (out_min_temp_c) {
        *out_min_temp_c = 0.0f;
    }
    return true;
}

// ---------------------------------------------------------------------
// Fakes: safety_cfg_store_param_count()/_get_by_index() -- the Pico's
// cached abs_max_temp_c, as safety_ceiling_sync_get_current_pico_ceiling()
// reads it. Empty by default (Pico ceiling unknown/unconfirmed), same
// convention as test_zones_http.c's s_cfg_rows.
// ---------------------------------------------------------------------
static bool s_pico_ceiling_set = false;
static float s_pico_ceiling_c = 0.0f;

// 2026-09-15 audit fix (Defect 2): a second, independent fake row for the
// "extra" (non-ceiling) broadened field -- id chosen arbitrarily, distinct
// from SAFETY_PARAM_ID_ABS_MAX_TEMP_C.
#define FAKE_EXTRA_PARAM_ID 0x0201u
static bool s_pico_extra_set = false;
static float s_pico_extra_c = 0.0f;
// 2026-09-15 review (F6): the extra row's param_id/type used to be
// hardcoded to FAKE_EXTRA_PARAM_ID/F32, which is why the first cut of
// test_tc_type_revert_divergence_detected() below had to overwrite its
// expectation's param_id to FAKE_EXTRA_PARAM_ID right before the assertion
// to make the fake and the expectation agree on an id -- a test that
// would pass identically even if tc_type were never captured at all.
// Parametrizing these two lets a test drive the REAL tc_type id (0x0105,
// U8) through safety_cfg_store_get_by_index() and have the production
// comparator (safety_ceiling_sync.c's type-aware switch) actually decode
// it as a U8, not merely echo an F32 under a borrowed id.
static uint16_t s_pico_extra_param_id = FAKE_EXTRA_PARAM_ID;
static uint8_t s_pico_extra_type = KILNLINK_PARAM_TYPE_F32;

// 2026-09-15 review (review_divergence_check_561efa3b_2026-09-15.md,
// MEDIUM 5): controllable fake for the stale-cache accessor. Defaults false
// (fresh cache, matches every existing test in this file unless it opts in).
static bool s_cache_stale = false;

static void fake_pico_ceiling_reset(void)
{
    s_pico_ceiling_set = false;
    s_pico_ceiling_c = 0.0f;
    s_pico_extra_set = false;
    s_pico_extra_c = 0.0f;
    s_pico_extra_param_id = FAKE_EXTRA_PARAM_ID;
    s_pico_extra_type = KILNLINK_PARAM_TYPE_F32;
    s_cache_stale = false;
}

static void fake_pico_ceiling_set(float value)
{
    s_pico_ceiling_set = true;
    s_pico_ceiling_c = value;
}

// Default-id/type extra-field setter, unchanged behaviour for the existing
// test_broadened_field_divergence_detected() below.
static void fake_pico_extra_set(float value)
{
    s_pico_extra_set = true;
    s_pico_extra_c = value;
}

// Extra-field setter that also picks which param_id/type the fake reports
// it under -- see the comment on s_pico_extra_param_id above.
static void fake_pico_extra_set_ex(uint16_t param_id, uint8_t type, float value)
{
    s_pico_extra_param_id = param_id;
    s_pico_extra_type = type;
    s_pico_extra_set = true;
    s_pico_extra_c = value;
}

size_t safety_cfg_store_param_count(void)
{
    size_t n = s_pico_ceiling_set ? 1u : 0u;
    n += s_pico_extra_set ? 1u : 0u;
    return n;
}

bool safety_cfg_store_cache_is_stale(void)
{
    return s_cache_stale;
}

// 2026-09-15 review (review_divergence_fixes_b2e7017f_2026-09-15.md, MEDIUM
// 3): enforce_ceiling_divergence() now latches the cache generation at entry
// (cache_gen_at_entry) so kiln_cfg_store.c's autosave gate can tell whether a
// refetch raced in between. This file does not link the real safety_cfg_
// store.c, so a controllable stub is needed here too, same convention as
// test_kiln_cfg_store.c's own copy. Fixed (not moving) is fine -- none of
// this file's tests exercise the race itself, only that enforce_ceiling_
// divergence() calls this and does not crash.
uint32_t safety_cfg_store_cache_generation(void)
{
    return 0;
}

// Same review, MEDIUM 5 follow-up: enforce_ceiling_divergence() reads this to
// decide whether to append the "an operator refused an unsafe change" hint
// to the standing-warning reason (HIGH 2's REJECT_ARMED path). No armed
// refusal by default -- the one test that needs the hint text sets this via
// s_stub_recent_armed_refusal below.
static bool s_stub_recent_armed_refusal = false;
bool safety_cfg_store_recent_armed_refusal(void)
{
    return s_stub_recent_armed_refusal;
}

bool safety_cfg_store_get_by_index(size_t index, safety_cfg_param_t *out)
{
    // Index 0 is the ceiling row (if set), index 1 (or 0 if the ceiling is
    // unset) is the extra row (if set) -- mirrors this fake's own
    // param_count() above; order does not matter to the production code
    // under test, which scans by param_id, not by index.
    size_t i = 0;
    if (s_pico_ceiling_set) {
        if (index == i) {
            if (out) {
                memset(out, 0, sizeof(*out));
                out->param_id = SAFETY_PARAM_ID_ABS_MAX_TEMP_C;
                out->type = KILNLINK_PARAM_TYPE_F32;
                out->value.f32_val = s_pico_ceiling_c;
                out->set = true;
            }
            return true;
        }
        i++;
    }
    if (s_pico_extra_set) {
        if (index == i) {
            if (out) {
                memset(out, 0, sizeof(*out));
                out->param_id = s_pico_extra_param_id;
                out->type = s_pico_extra_type;
                // s_pico_extra_c is always stored as a float regardless of
                // the reported type -- for KILNLINK_PARAM_TYPE_U8 (tc_type's
                // real wire type) it is decoded into u8_val the same way
                // safety_cfg_store.c's real mirror table would report an
                // actual byte value, so the production comparator's
                // type-aware switch (safety_ceiling_sync.c) sees a real U8
                // row, not an F32 row wearing tc_type's param_id.
                if (s_pico_extra_type == KILNLINK_PARAM_TYPE_U8) {
                    out->value.u8_val = (uint8_t)s_pico_extra_c;
                } else {
                    out->value.f32_val = s_pico_extra_c;
                }
                out->set = true;
            }
            return true;
        }
    }
    return false;
}

// 2026-09-15 audit fix (Defect 2): safety_ceiling_sync.c's broadened
// enforce_ceiling_divergence() calls safety_cfg_store_lookup() to name any
// EXTRA (non-ceiling) field in the human-readable reason string. Trivial
// fake -- this file's own extra-field tests below supply the name they
// expect directly and don't depend on a real mirror table.
bool safety_cfg_store_lookup(uint16_t param_id, uint8_t *out_type, const char **out_name)
{
    (void)param_id;
    if (out_type) {
        *out_type = KILNLINK_PARAM_TYPE_F32;
    }
    if (out_name) {
        *out_name = "extra_field";
    }
    return true;
}

// ---------------------------------------------------------------------
// Fake: safety_cfg_write_set_and_confirm_f32() -- the Pico-write half of a
// RAISE. This file is not exercising the raise/backoff machinery
// (test_safety_ceiling_policy.c already owns that, at the pure-logic
// layer) -- it only needs the reconcile call this test drives to complete
// without touching real ESP-httpd code, so this always succeeds and
// mirrors the write into the same fake Pico-ceiling cache above, exactly
// the way a real confirmed write would update safety_cfg_store's cache.
// ---------------------------------------------------------------------
static int s_pico_write_calls = 0;
bool safety_cfg_write_set_and_confirm_f32(SafetyLinkClass *link, uint16_t param_id, float value, char *reason_out,
                                          size_t reason_cap, safety_ceiling_refusal_class_t *out_class)
{
    (void)link;
    (void)param_id;
    if (reason_out && reason_cap > 0) {
        reason_out[0] = '\0';
    }
    if (out_class) {
        *out_class = SAFETY_CEILING_REFUSAL_NONE;
    }
    s_pico_write_calls++;
    fake_pico_ceiling_set(value);
    return true;
}

// ---------------------------------------------------------------------
// Hook counters -- what test_uninstalled_hooks_are_a_safe_noop() and
// test_divergence_fires_both_hooks() both observe.
// ---------------------------------------------------------------------
static int s_relays_off_calls = 0;
static int s_halt_run_calls = 0;

static void fake_all_relays_off(void)
{
    s_relays_off_calls++;
}

static void fake_halt_run(void)
{
    s_halt_run_calls++;
}

static void hook_counters_reset(void)
{
    s_relays_off_calls = 0;
    s_halt_run_calls = 0;
}

// A non-NULL SafetyLinkClass* is all safety_ceiling_sync_reconcile_on_
// link_up() needs to treat the link as "up" -- it is never dereferenced by
// this file's fakes (safety_cfg_write_set_and_confirm_f32() above ignores
// its `link` argument, same as test_zones_http.c's identical fake), so an
// uninitialized-but-non-NULL pointer is sufficient and standard practice
// in this test suite (test_zones_http.c's `(SafetyLinkClass *)1`).
static SafetyLinkClass *const FAKE_LINK = (SafetyLinkClass *)1;

static void test_reset_all(void)
{
    fake_zones_reset();
    fake_pico_ceiling_reset();
    hook_counters_reset();
    s_stub_recent_armed_refusal = false;
    s_restore_in_flight = false;
}

// ---------------------------------------------------------------------
// 1. Uninstalled hooks: a real divergence sets the verdict but calls
//    nothing. This is the exact NULL-hook state main_control_bringup.c's
//    boot window (before this 2026-09-14 fix, the whole stretch between
//    safety_link_start() and the hook install) left enforcement in --
//    defect 2's bug was logging "heaters disabled" here, not this
//    behaviour itself, which is documented as the correct, safe default
//    for a test binary (or a not-yet-bootstrapped board) with no hooks
//    installed.
// ---------------------------------------------------------------------
static void test_uninstalled_hooks_are_a_safe_noop(void)
{
    TEST_SECTION("no hooks installed: divergence verdict is set, nothing is called");
    test_reset_all();
    // Deliberately do NOT call safety_ceiling_sync_set_disable_heat_hooks()
    // -- this proves the module's own default state, not a state this test
    // constructed. NOTE: safety_ceiling_sync.c holds its hook pointers in
    // file-scope statics with no reset-to-NULL entry point, so if an
    // EARLIER test in this same process installed hooks, that would leak
    // into this one silently. This test runs FIRST for exactly that
    // reason -- see main() below.
    s_zone_max_temp_c[0] = 80.0f; // target_known == true
    fake_pico_ceiling_reset();    // Pico side unconfirmed -- guaranteed divergence

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool diverged = safety_ceiling_sync_is_diverged(reason, sizeof(reason));
    TEST_CHECK(diverged, "verdict is diverged even with no hooks installed");
    TEST_CHECK(reason[0] != '\0', "reason is non-empty even with no hooks installed");
    TEST_CHECK(s_relays_off_calls == 0, "all-relays-off hook not called: it was never installed");
    TEST_CHECK(s_halt_run_calls == 0, "halt-run hook not called: it was never installed");
}

// ---------------------------------------------------------------------
// 2. Hooks fire on divergence, once installed.
// ---------------------------------------------------------------------
static void test_divergence_fires_both_hooks(void)
{
    TEST_SECTION("installed hooks: a real divergence calls both");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);

    // Pico WIDER than the ESP's target (100 > 80), not narrower: reconcile_
    // on_link_up() calls enforce_ceiling_divergence() UNCONDITIONALLY, then
    // (separately) attempts a RAISE via safety_ceiling_sync_guard_raise() --
    // a narrower Pico would let that raise succeed against this file's own
    // always-succeeds writer fake and self-heal the mismatch inside this
    // same call, which is real behaviour but would make this test about the
    // raise path, not the enforcement path it exists to prove. A Pico
    // that is already wider than the target gives guard_raise nothing to
    // do (safety_ceiling_policy_guard_raise() no-ops once "already wide
    // enough") while the identity comparator still calls it a genuine
    // divergence (it is not equal, in EITHER direction) -- see
    // test_latch_persists_while_diverged() below for the multi-tick version
    // of this same setup.
    s_zone_max_temp_c[0] = 80.0f;  // ESP target known
    fake_pico_ceiling_set(100.0f); // Pico disagrees -- real divergence, and not "too narrow"

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool diverged = safety_ceiling_sync_is_diverged(reason, sizeof(reason));
    TEST_CHECK(diverged, "verdict is diverged on a real value mismatch");
    TEST_CHECK(strstr(reason, "abs_max_temp_c") != NULL, "reason names the diverged field");
    TEST_CHECK(s_relays_off_calls == 1, "all-relays-off hook fired once");
    TEST_CHECK(s_halt_run_calls == 1, "halt-run hook fired once");
}

// ---------------------------------------------------------------------
// 2b. LATCH BEHAVIOUR, persistence: a divergence that guard_raise() cannot
//     resolve (Pico already wider than target -- nothing to raise) keeps
//     firing the hooks on every subsequent tick, not just the first. This
//     is not an edge-triggered "alarm once" mechanism -- safety_ceiling_
//     sync.c's own header comment: "There is no separate 'clear the alarm'
//     action... simply stops calling the disable path... the moment
//     config_divergence_check() reports no divergence."
// ---------------------------------------------------------------------
static void test_latch_persists_while_diverged(void)
{
    TEST_SECTION("persistent divergence: hooks fire again on every later tick");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);

    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(100.0f); // wider than target -- guard_raise has nothing to do, mismatch persists

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(s_relays_off_calls == 1 && s_halt_run_calls == 1, "hooks fire on the first diverged tick");
    TEST_CHECK(safety_ceiling_sync_is_diverged(NULL, 0), "still diverged after the first tick");

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(s_relays_off_calls == 2, "all-relays-off hook fires again on a second diverged tick");
    TEST_CHECK(s_halt_run_calls == 2, "halt-run hook fires again on a second diverged tick");

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(s_relays_off_calls == 3, "all-relays-off hook fires a third time on a third diverged tick");
    TEST_CHECK(s_halt_run_calls == 3, "halt-run hook fires a third time on a third diverged tick");
    TEST_CHECK(safety_ceiling_sync_is_diverged(NULL, 0), "still diverged after three ticks -- never self-clears");
}

// ---------------------------------------------------------------------
// 3. Latch clears once the sides genuinely agree, and the hooks stop
//    being called from that tick on.
// ---------------------------------------------------------------------
static void test_latch_clears_when_sides_agree(void)
{
    TEST_SECTION("latch clears once ESP and Pico agree; hooks stop firing");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);

    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(60.0f); // diverged
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(safety_ceiling_sync_is_diverged(NULL, 0), "diverged after the first mismatched tick");
    TEST_CHECK(s_relays_off_calls == 1 && s_halt_run_calls == 1, "hooks fired once while diverged");

    // The Pico's cache now reports the SAME value the ESP holds (e.g. a
    // reconcile write landed and was confirmed by a real read-back, or an
    // operator manually re-armed the Pico to match) -- the very next tick
    // must clear the latch, not merely stop re-asserting it.
    fake_pico_ceiling_set(80.0f);
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool diverged = safety_ceiling_sync_is_diverged(reason, sizeof(reason));
    TEST_CHECK(!diverged, "latch clears once both sides agree");
    TEST_CHECK(reason[0] == '\0', "reason resets to empty once cleared");
    TEST_CHECK(s_relays_off_calls == 1, "all-relays-off hook NOT called again once agreement is reached");
    TEST_CHECK(s_halt_run_calls == 1, "halt-run hook NOT called again once agreement is reached");
}

// ---------------------------------------------------------------------
// 4. target_known exclusion: a fresh/all-zero ESP config never diverges,
//    no matter what the Pico side holds.
// ---------------------------------------------------------------------
static void test_target_known_exclusion(void)
{
    TEST_SECTION("all-zero ESP config (target_known == false) is never a divergence");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);

    // Every zone's max_temp_c stays 0.0f (fake_zones_reset()'s default) --
    // target_known == false via safety_ceiling_policy_target_c() -- while
    // the Pico side is left BOTH unconfirmed and, separately, holding a
    // real confirmed value, to prove neither shape of "Pico side" trips
    // this exclusion.
    fake_pico_ceiling_reset();
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "no target yet + unconfirmed Pico: not a divergence (nothing to compare)");
    TEST_CHECK(s_relays_off_calls == 0 && s_halt_run_calls == 0, "hooks not called: no target yet");

    fake_pico_ceiling_set(45.0f);
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "no target yet + a real Pico value: still not a divergence");
    TEST_CHECK(s_relays_off_calls == 0 && s_halt_run_calls == 0, "hooks still not called: no target yet");
}

// ---------------------------------------------------------------------
// 5. 2026-09-15 audit fix (Defect 2): the broadened seam. With the
//    expected-pico-fields source installed and an EXTRA (non-ceiling)
//    field mismatched while abs_max_temp_c itself agrees, this must still
//    be reported and enforced as a divergence -- proving the fix for the
//    exact defect: before this change, a mismatch confined to any field
//    other than abs_max_temp_c was invisible to this check.
// ---------------------------------------------------------------------
static safety_ceiling_expected_param_t s_expected_fields[1];
static size_t s_expected_field_count = 0;

static size_t fake_expected_pico_fields_source(safety_ceiling_expected_param_t *out_fields, size_t cap)
{
    size_t n = s_expected_field_count < cap ? s_expected_field_count : cap;
    for (size_t i = 0; i < n; i++) {
        out_fields[i] = s_expected_fields[i];
    }
    return n;
}

static void test_broadened_field_divergence_detected(void)
{
    TEST_SECTION("2026-09-15 fix, HIGH 2 interim (review_divergence_check_561efa3b_2026-09-15.md): "
                 "an extra (non-ceiling) field mismatch is detected and reported as a WARNING, "
                 "never as heat-off (kiln_cfg_store_apply() does not yet push/confirm this field "
                 "set to the Pico, so treating it as heat-disabling would false-trip on an "
                 "ordinary apply -- see safety_ceiling_sync.h's own doc comment on "
                 "safety_ceiling_sync_is_standing_diverged())");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
    safety_ceiling_sync_set_expected_pico_fields_source(fake_expected_pico_fields_source);

    // abs_max_temp_c AGREES on both sides -- the pre-fix check would see no
    // divergence at all here.
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(80.0f);

    // The extra field DISAGREES: the active kiln-config slot expects 42.0,
    // but the Pico's live cache (e.g. reverted to a flash-persisted value
    // after a reboot) reports 7.0.
    s_expected_fields[0].param_id = FAKE_EXTRA_PARAM_ID;
    s_expected_fields[0].value = 42.0f;
    s_expected_field_count = 1;
    fake_pico_extra_set(7.0f);

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool warned = safety_ceiling_sync_is_standing_diverged(reason, sizeof(reason));
    TEST_CHECK(warned, "a mismatch confined to a non-ceiling field is reported as a standing warning");
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "a non-ceiling-only mismatch does NOT set the heat-disabling verdict (HIGH 2 interim)");
    TEST_CHECK(s_relays_off_calls == 0, "all-relays-off hook does NOT fire on a non-ceiling-only divergence");
    TEST_CHECK(s_halt_run_calls == 0, "halt-run hook does NOT fire on a non-ceiling-only divergence");

    // Now the extra field also agrees -- the warning must clear.
    fake_pico_extra_set(42.0f);
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_standing_diverged(NULL, 0), "warning clears once the extra field also agrees");

    // Cleanup: leave the seam installed but pointed at zero fields, so it
    // cannot leak a stale expectation into any test added after this one in
    // the same process (safety_ceiling_sync.c's seam pointer, like its hook
    // pointers, has no unset-to-NULL entry point by design).
    s_expected_field_count = 0;
}

// 2026-09-16 (item H regression pin, docs/audits/review_divergence_
// recapture_6d8c7194_2026-09-16.md finding 6): safety_ceiling_sync.c's
// ARMED-refusal branch builds s_standing_warning_reason by truncating the
// TAIL of the formatted divergence reason to make room, then always
// appending kArmedSuffix in full -- specifically so a long reason drops
// field detail rather than silently dropping the ARMED hint itself (the
// whole point of the branch). Until this test, nothing in the suite ever
// set s_stub_recent_armed_refusal true with a reason long enough to reach
// that truncation boundary, so the boundary math (`head_cap = cap -
// suffix_len - 1`) was unpinned -- the review named this explicitly ("a
// future edit to kArmedSuffix or to sizeof(s_standing_warning_reason)
// would not be caught").
static void test_armed_refusal_appends_suffix_to_longest_first_diff_reason(void)
{
    TEST_SECTION("2026-09-16 item H regression pin: an ARMED refusal's suffix is appended IN FULL "
                 "on the longest first-difference reason this seam can produce (the clamp itself is tested directly in test_config_divergence.c)");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
    safety_ceiling_sync_set_expected_pico_fields_source(fake_expected_pico_fields_source);

    // Ceiling agrees -- only the broadened/extra field diverges, same shape
    // as test_broadened_field_divergence_detected() above, with the longest
    // possible "%.9g" values on both sides.
    //
    // 2026-10-12 (REVIEW_ZPRECFX5 LOW-1): this used to push the reason past
    // `head_cap` (cap - suffix_len - 1 = 160 - 68 - 1 = 91 bytes) with the
    // ~44-char "%.2f" rendering of FLT_MAX. With "%.9g" the worst case through
    // THIS seam is 19 + 23 (longest name extra_names holds) + 5 + 15 + 6 + 15
    // = 83 chars, under 91, so the head_len truncation clamp can no longer be
    // reached from here: the version-mismatch / unknown-field reasons that are
    // long enough are only produced when the two identities differ in
    // format_version or an ESP field is unknown, neither of which this seam
    // can create (ESP extra fields are always known and the version is a
    // shared constant; +-0 is canonicalised, REVIEW_ZPRECFX6 LOW-A). The clamp is defensive here and is unit-tested directly; this test pins
    // the guarantee that is reachable: the suffix is appended IN FULL at the
    // tail of the longest reason this seam can produce.
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(80.0f);

    s_expected_fields[0].param_id = FAKE_EXTRA_PARAM_ID;
    s_expected_fields[0].value = 3.4028235e38f; /* near FLT_MAX -- "%.9g" is 14 chars */
    s_expected_field_count = 1;
    fake_pico_extra_set(-3.4028235e38f);

    s_stub_recent_armed_refusal = true;

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool warned = safety_ceiling_sync_is_standing_diverged(reason, sizeof(reason));
    TEST_CHECK(warned, "still reports a standing divergence with a long field name");

    static const char kArmedSuffix[] =
        " (re-push refused: relay is ARMED -- disarm and retry commissioning)";
    size_t reason_len = strlen(reason);
    size_t suffix_len = sizeof(kArmedSuffix) - 1u;
    TEST_CHECK(reason_len < sizeof(reason), "reason never overflows its own buffer");
    TEST_CHECK(reason_len >= suffix_len && strcmp(reason + (reason_len - suffix_len), kArmedSuffix) == 0,
               "the ARMED suffix survives IN FULL at the tail on the longest first-difference reason "
               "to make room for it -- this is the exact guarantee item H's fix claims and the negative "
               "test below disproves for the old snprintf-tail-truncation shape");

    // Cleanup, same discipline as test_broadened_field_divergence_detected().
    s_expected_field_count = 0;
    s_stub_recent_armed_refusal = false;
}

// 2026-09-15 review (review_divergence_check_561efa3b_2026-09-15.md,
// MEDIUM 5): a stale cache (config_crc known to disagree with the live
// Pico's, e.g. right after a Pico reboot) must not hide a real revert on the
// broadened/extra field set. This test proves the fix by constructing the
// exact hazard the audit named: the extra field's cache VALUE still equals
// the expected value (a stale, pre-reboot snapshot that happens to look
// right), but the cache is marked stale -- with the old code that would
// have read as "still agrees"; the fix must report it as unknown/diverged
// instead, since a stale cache proves nothing about what the Pico currently
// holds.
static void test_stale_cache_does_not_hide_a_revert(void)
{
    TEST_SECTION("2026-09-15 fix, MEDIUM 5 (review_divergence_check_561efa3b_2026-09-15.md): a stale "
                 "cache (config_crc known to disagree with the live Pico's, refetch not yet caught up) "
                 "must not be read as still agreeing on the broadened/extra field set -- an unrefreshed "
                 "field is UNKNOWN, not a match, so a real revert during the stale window is never hidden");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
    safety_ceiling_sync_set_expected_pico_fields_source(fake_expected_pico_fields_source);

    // Ceiling agrees throughout -- this fix is scoped to the broadened
    // fields only, never the ceiling field (which keeps its own pre-existing,
    // separately-tracked staleness weakness per the audit's own note).
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(80.0f);

    s_expected_fields[0].param_id = FAKE_EXTRA_PARAM_ID;
    s_expected_fields[0].value = 42.0f;
    s_expected_field_count = 1;
    // The cache's VALUE agrees byte-for-byte with what is expected...
    fake_pico_extra_set(42.0f);
    // ...but it is a stale snapshot: safety_cfg_store_maybe_refetch() has
    // seen the live config_crc disagree and has not yet caught up.
    s_cache_stale = true;

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool warned = safety_ceiling_sync_is_standing_diverged(reason, sizeof(reason));
    TEST_CHECK(warned,
               "a value that only APPEARS to agree, read off a cache known to be stale, is reported as "
               "diverged (unknown), not silently accepted as a match -- the pre-fix code would have "
               "reported no warning at all here");
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "still never promoted to the heat-disabling verdict -- HIGH 2 interim scope is unchanged "
               "by this fix");

    // Once the cache is no longer stale (the refetch caught up), the SAME
    // agreeing value clears the warning -- proving the warning above was
    // really about staleness, not some other side effect of this test setup.
    s_cache_stale = false;
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_standing_diverged(NULL, 0),
               "the identical agreeing value clears the warning once the cache is fresh again");

    s_expected_field_count = 0;
    s_cache_stale = false;
}

// Safety-processor tc_type made settable (2026-09-15). Same generic
// enforce_ceiling_divergence() extra-field path test_broadened_field_
// divergence_detected() above already exercises with an arbitrary param id
// -- this test uses the REAL tc_type param id (0x0105, U8,
// safety_cfg_store.c's CONFIG_PARAM_TABLE row) THROUGH THE ASSERTION and
// names the concrete hazard directly: a Pico that silently reverts to a
// different tc_type than the ESP's saved kiln config expects (e.g. its own
// flash-fallback persist landed a stale value, or a reboot raced a live
// SET_CONFIG before it was durably committed) must not go unnoticed just
// because abs_max_temp_c still agrees.
//
// 2026-09-15 review (F6): the first cut of this test built its fake row
// under FAKE_EXTRA_PARAM_ID (0x0201, F32) and then overwrote its own
// expectation's param_id to match right before the assertion -- so it ran
// through the exact same code path, with the exact same ids, as
// test_broadened_field_divergence_detected() above, and would have passed
// identically even if tc_type (0x0105) were never captured into the
// record at all. fake_pico_extra_set_ex() (added for this fix) lets this
// test report its fake row under the REAL 0x0105/U8 pair, so the
// production comparator's type-aware switch actually decodes a U8 row
// under tc_type's own id -- this test now fails if 0x0105 is ever excluded
// or mis-typed, which is the coverage the review asked for.
#define TC_TYPE_PARAM_ID 0x0105u
static void test_tc_type_revert_divergence_detected(void)
{
    TEST_SECTION("tc_type made settable (2026-09-15): a Pico-side tc_type revert is caught by the standing divergence check");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
    safety_ceiling_sync_set_expected_pico_fields_source(fake_expected_pico_fields_source);

    // abs_max_temp_c agrees -- isolating the assertion to the tc_type field.
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(80.0f);

    // The saved kiln config's Pico half expects tc_type == K (3), but the
    // Pico's live GET_CONFIG_PAGE cache reports it reverted to B (0) --
    // exactly the "changed type without telling anyone" scenario a wrong
    // CR1 byte can otherwise leave silently unnoticed downstream of
    // max31856_tc_type_verified() (that flag only catches a failed CR1
    // *write*, not a config the Pico never received in the first place).
    // Both sides now agree on the SAME id (0x0105) and the SAME type (U8).
    s_expected_fields[0].param_id = TC_TYPE_PARAM_ID;
    s_expected_fields[0].value = 3.0f; // MAX31856 type K
    s_expected_field_count = 1;
    fake_pico_extra_set_ex(TC_TYPE_PARAM_ID, KILNLINK_PARAM_TYPE_U8, 0.0f); // MAX31856 type B

    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);

    // 2026-09-15 review HIGH 2 interim (review_divergence_check_561efa3b_
    // 2026-09-15.md, landed after this test): tc_type is one of the ~60
    // broadened (non-ceiling) fields, and kiln_cfg_store_apply() does not
    // yet push/confirm that field set to the Pico -- so, same as every
    // other non-ceiling field, a mismatch here is reported as a WARNING,
    // never as heat-off, until a confirmed push path exists. Still fully
    // detected and named -- nothing about this scenario goes unnoticed.
    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool warned = safety_ceiling_sync_is_standing_diverged(reason, sizeof(reason));
    TEST_CHECK(warned, "a Pico tc_type that reverted away from the saved kiln config's expected value is reported as a standing warning");
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "a reverted tc_type alone does NOT set the heat-disabling verdict (HIGH 2 interim)");
    TEST_CHECK(s_relays_off_calls == 0, "all-relays-off hook does NOT fire on a reverted tc_type alone");
    TEST_CHECK(s_halt_run_calls == 0, "halt-run hook does NOT fire on a reverted tc_type alone");

    // Once the Pico is reconfigured back to the expected type, the warning clears.
    fake_pico_extra_set_ex(TC_TYPE_PARAM_ID, KILNLINK_PARAM_TYPE_U8, 3.0f); // MAX31856 type K -- now matches
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_standing_diverged(NULL, 0), "warning clears once the Pico's tc_type matches the saved kiln config again");

    s_expected_field_count = 0;
}

// ---------------------------------------------------------------------
// 6. 2026-09-28: a backup restore's commit pass writes zones one at a time
//    with no lock shared with this reader, so a tick landing mid-commit
//    must not LATCH (or clear) divergence off a possibly torn read -- but
//    must still force heat off if the ceiling comparison disagrees, since
//    a zone current sweep / manual relay-on is not gated on the restore
//    flag and could be energizing a relay (review 2026-09-28: the first
//    version skipped enforcement outright). Once the flag clears, the next
//    tick evaluates and latches normally.
//
// NEGATIVE TESTS (run and confirmed before this file was finalized):
//  - replacing the restore-window call with nothing (a blanket skip, the
//    reviewed first version) fails the "fires while a restore is in
//    flight" checks (hook counts stay 0);
//  - dropping the restore branch so enforce_ceiling_divergence() always
//    runs fails the "latch not set / not cleared during the restore"
//    checks.
// Restore BY HAND and force a full rebuild before trusting green again.
// ---------------------------------------------------------------------
// ---------------------------------------------------------------------
// L14: a zones save is two ceiling steps (ESP config first, then the Pico). Between them the two
// ceilings differ for a moment; that is not a divergence. Production call order: the save brackets
// itself with save_begin/save_end, the enforcement tick runs in between.
// ---------------------------------------------------------------------
static void test_no_false_divergence_while_a_save_is_in_progress(void)
{
    TEST_SECTION("L14: no divergence alarm and no heat-off while a zones save is in progress; "
                 "it resumes after the save ends, and a lost end expires after 30 s");
    test_reset_all();
    fake_time_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);

    // The ESP half of a lowering save has landed; the Pico still holds the old, wider ceiling.
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(100.0f);

    safety_ceiling_sync_save_begin();
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0), "no divergence latched between save begin and end");
    TEST_CHECK(s_relays_off_calls == 1 && s_halt_run_calls == 1,
               "heat is held off while the two ceilings differ mid-save (a relay switched on by hand must not stay on)");
    fake_time_advance_ms(10000);
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0), "still no alarm 10 s into the save");

    // The save ends with the mismatch still there (the Pico write failed): the check judges it now.
    safety_ceiling_sync_save_end();
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(safety_ceiling_sync_is_diverged(NULL, 0), "a real mismatch after the save ends is latched");
    TEST_CHECK(s_relays_off_calls >= 1 && s_halt_run_calls >= 1, "heat-off fires for a real mismatch after the save");

    // A begin whose end is lost must not switch the check off for good.
    test_reset_all();
    fake_time_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
    /* the latch from the part above must be gone, or the check below proves nothing: agree, tick, and require it clear */
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(80.0f);
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0), "setup: the latch is clear before the lost-end case");
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(100.0f);
    safety_ceiling_sync_save_begin();
    fake_time_advance_ms(31000);
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(safety_ceiling_sync_is_diverged(NULL, 0), "a save that never ended stops shielding the check after 30 s");
    safety_ceiling_sync_save_end();
}

static void test_divergence_during_backup_restore(void)
{
    TEST_SECTION("2026-09-28: while a backup restore is in flight, heat-off still fires on a ceiling "
                 "mismatch but the divergence latch is neither set nor cleared");
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);

    // Same real-divergence setup as test_divergence_fires_both_hooks() above
    // (Pico wider than target, so guard_raise has nothing to self-heal).
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(100.0f);

    s_restore_in_flight = true;
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(s_relays_off_calls == 1, "all-relays-off hook STILL fires while a restore is in flight");
    TEST_CHECK(s_halt_run_calls == 1, "halt-run hook STILL fires while a restore is in flight");
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "divergence latch is NOT set off a (possibly torn) restore-window read");

    // Restore finishes -- the very next tick latches normally, off the same
    // still-diverged values.
    s_restore_in_flight = false;
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    char reason[CONFIG_DIVERGENCE_REASON_MAX];
    bool diverged = safety_ceiling_sync_is_diverged(reason, sizeof(reason));
    TEST_CHECK(diverged, "divergence is latched on the very next tick once the restore flag clears");
    TEST_CHECK(reason[0] != '\0', "reason is populated once full enforcement resumes");
    TEST_CHECK(s_relays_off_calls == 2, "all-relays-off hook fires again once full enforcement resumes");
    TEST_CHECK(s_halt_run_calls == 2, "halt-run hook fires again once full enforcement resumes");

    // A consistent read during a later restore must not CLEAR the existing
    // latch either, and must not fire the hooks.
    fake_pico_ceiling_set(80.0f);
    s_restore_in_flight = true;
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(safety_ceiling_sync_is_diverged(NULL, 0),
               "an already-latched divergence is left latched during a restore-window tick");
    TEST_CHECK(s_relays_off_calls == 2 && s_halt_run_calls == 2,
               "no heat-off hook fires on a restore-window tick whose ceilings agree");

    s_restore_in_flight = false;
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(!safety_ceiling_sync_is_diverged(NULL, 0),
               "latch clears on the first post-restore tick once the ceilings agree");
}

// ---------------------------------------------------------------------
// 3. Single-flight safety-config writer guard
//    (docs/HTTP_POST_OWNER_MIGRATION.md A2 gap). The poll-side
//    (non-blocking) reconcile's raise is a stage+commit on the same Pico
//    transaction an http_async_job / sweep / kiln config swap drives, so it
//    must skip its WRITE while any of them owns the guard -- but divergence
//    ENFORCEMENT (cache-only heat-off) must still run, and a skipped tick
//    must not start a backoff window (the next free tick must write at once).
//    The blocking entry (kiln_cfg_swap's, which already owns the guard as
//    SWAP) must NOT refuse itself.
// ---------------------------------------------------------------------
static void test_reconcile_nonblocking_skips_write_while_writer_guard_held(void)
{
    TEST_SECTION("2026-10-02: non-blocking reconcile skips its Pico write while another writer owns the guard");
    // The freertos semphr stub's xSemaphoreTake() reports pdFALSE (timeout) by
    // default, which would make the non-blocking entry bail on s_reconcile_lock
    // before ever reaching the guard under test; grant the lock for this test.
    BaseType_t saved_take_default = g_test_stub_semaphore_take_default;
    g_test_stub_semaphore_take_default = pdTRUE;
    const safety_cfg_writer_t others[] = { SAFETY_CFG_WRITER_ASYNC_JOB, SAFETY_CFG_WRITER_SWEEP,
                                           SAFETY_CFG_WRITER_SWAP };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        test_reset_all();
        safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
        // Pico NARROWER than the target: guard_raise would write the raise.
        s_zone_max_temp_c[0] = 80.0f;
        fake_pico_ceiling_set(60.0f);
        s_pico_write_calls = 0;

        TEST_CHECK(safety_cfg_writer_try_claim(others[i]), "test setup: other writer owns the guard");
        safety_ceiling_sync_reconcile_on_link_up_nonblocking(FAKE_LINK);
        TEST_CHECK(s_pico_write_calls == 0, "no Pico write while another writer owns the guard");
        TEST_CHECK(safety_cfg_writer_owner() == others[i], "the skipped tick left the other writer's claim alone");

        (void)safety_cfg_writer_release(others[i]);
        safety_ceiling_sync_reconcile_on_link_up_nonblocking(FAKE_LINK);
        TEST_CHECK(s_pico_write_calls == 1,
                   "the very next free tick writes at once: a guard skip must not start a backoff window");
        TEST_CHECK(safety_cfg_writer_owner() == SAFETY_CFG_WRITER_NONE, "reconcile released the guard after its write");
    }

    // Enforcement is cache-only and runs before the guard claim: a genuinely
    // diverged tick (Pico WIDER than target, nothing to raise) must still
    // force heat off while another writer owns the guard.
    test_reset_all();
    safety_ceiling_sync_set_disable_heat_hooks(fake_all_relays_off, fake_halt_run);
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(100.0f);
    TEST_CHECK(safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_ASYNC_JOB), "test setup: async job owns the guard");
    safety_ceiling_sync_reconcile_on_link_up_nonblocking(FAKE_LINK);
    TEST_CHECK(s_relays_off_calls == 1 && s_halt_run_calls == 1,
               "divergence enforcement still fires while another writer owns the guard");
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_ASYNC_JOB);

    // Blocking entry while SWAP owns the guard (kiln_cfg_swap's own call):
    // must still write, never refuse itself.
    test_reset_all();
    s_zone_max_temp_c[0] = 80.0f;
    fake_pico_ceiling_set(60.0f);
    s_pico_write_calls = 0;
    TEST_CHECK(safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_SWAP), "test setup: swap owns the guard");
    safety_ceiling_sync_reconcile_on_link_up(FAKE_LINK);
    TEST_CHECK(s_pico_write_calls == 1, "the blocking (swap-owned) entry must write, not refuse itself");
    TEST_CHECK(safety_cfg_writer_owner() == SAFETY_CFG_WRITER_SWAP, "the blocking entry must not release the swap's claim");
    (void)safety_cfg_writer_release(SAFETY_CFG_WRITER_SWAP);
    g_test_stub_semaphore_take_default = saved_take_default;
}

int main(void)
{
    // 2026-09-22 advisory (review of 2cf2dcb1's static-mutex fix): no host
    // test called safety_ceiling_sync_init() before this, so every test in
    // this file (and every other host test linking this .c) exercised only
    // the NULL-lock/no-op branches of divergence_state_lock_take()/_give()
    // and reconcile_on_link_up_impl()'s s_reconcile_lock guard -- the actual
    // statically-allocated-mutex path added 2026-09-22 had zero host
    // coverage. Calling it once here, before any test runs, makes every
    // divergence-state read/write and every reconcile call below in this
    // file go through a REAL (non-NULL) SemaphoreHandle_t for the rest of
    // this process, the same way main_control_bringup.c's first statement
    // does on real hardware. Safe to call exactly once here (single-
    // threaded host test, same one-time-before-any-task precondition the
    // real call site documents) and safe to leave the locks non-NULL for
    // every test that follows -- every take/give site is a plain
    // snprintf/bool copy or a portMAX_DELAY blocking take, neither of which
    // this stub environment can deadlock on.
    safety_ceiling_sync_init();

    // test_uninstalled_hooks_are_a_safe_noop() MUST run first in this
    // process: safety_ceiling_sync_set_disable_heat_hooks() has no
    // unset/NULL-again entry point (by design -- see its own header
    // comment), so once any other test in this file installs hooks, the
    // "nothing installed yet" state this test verifies can never be
    // observed again in the same run.
    test_uninstalled_hooks_are_a_safe_noop();
    test_divergence_fires_both_hooks();
    test_latch_persists_while_diverged();
    test_latch_clears_when_sides_agree();
    test_target_known_exclusion();
    test_broadened_field_divergence_detected();
    test_armed_refusal_appends_suffix_to_longest_first_diff_reason();
    test_tc_type_revert_divergence_detected();
    test_stale_cache_does_not_hide_a_revert();
    test_divergence_during_backup_restore();
    test_no_false_divergence_while_a_save_is_in_progress();
    test_reconcile_nonblocking_skips_write_while_writer_guard_held();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
