// Host tests for App/drivers/http/live_edit_apply.c -- the LVGL-free half
// of the LCD "Edit firing" page (ui_page_edit_firing.c). Its own SEPARATE
// executable, same "#include the .c directly" convention as
// test_profiles_live_http.c: links the REAL live_profile.c (host hal_kv
// backend, fake_kv.c) so the fork/save/generation paths are exercised for
// real, and the REAL live_edit_apply.c -- the exact code the page's
// Apply button calls. Fakes only the neighbours that are not host-linkable
// here (profiles_http.c/profiles_edit_http.c/profiles_builtin.c/the
// executor's live-status accessor), the same seams test_profiles_live_http.c
// fakes.
#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal_kv.h"
#include "profile_executor.h"
#include "profiles_builtin.h"
#include "../drivers/http/profiles_http_internal.h"
#include "../drivers/common/unit_text.h"

#define PROFILE_DECODE_RESULT_SHIM_DECLARED

// ---- fakes: blob format (profiles_http.c, not linked) ----------------------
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
        if (err_reason) {
            *err_reason = "bad length";
        }
        return PROFILE_DECODE_CORRUPT;
    }
    memcpy(out, blob, sizeof(profile_t));
    return PROFILE_DECODE_OK;
}

// ---- fakes: profiles_builtin.h ---------------------------------------------
static bool g_fake_builtin_on = false;
static builtin_profile_t g_fake_builtin = {.code = "C6TEST"};
static profile_t g_fake_builtin_profile;

bool profiles_builtin_id_valid(uint8_t id)
{
    return g_fake_builtin_on && id == PROFILE_BUILTIN_ID_BASE;
}
static void (*g_fake_builtin_entry_hook)(void) = NULL; /* one-shot: runs between has_pending_for_origin() and the fork */
const builtin_profile_t *profiles_builtin_entry(uint8_t id)
{
    if (g_fake_builtin_entry_hook) {
        void (*h)(void) = g_fake_builtin_entry_hook;
        g_fake_builtin_entry_hook = NULL;
        h();
    }
    return profiles_builtin_id_valid(id) ? &g_fake_builtin : NULL;
}
bool profiles_builtin_get(uint8_t id, profile_t *out)
{
    if (!profiles_builtin_id_valid(id) || !out) {
        return false;
    }
    *out = g_fake_builtin_profile;
    return true;
}

// ---- fakes: profiles_http_get (user slots) ---------------------------------
static profile_t g_fake_slots[PROFILES_MAX_COUNT];
static bool g_fake_slot_used[PROFILES_MAX_COUNT];

bool profiles_http_get(uint8_t id, profile_t *out)
{
    if (id >= PROFILES_MAX_COUNT || !g_fake_slot_used[id] || !out) {
        return false;
    }
    *out = g_fake_slots[id];
    return true;
}

// ---- fake: profiles_validate_candidate -------------------------------------
// Stand-in for the zone-ceiling rule: refuses any ZONE_RAMP target above
// g_fake_zone_max_c, naming the segment, as the real HARD mode does.
static float g_fake_zone_max_c = 1300.0f;
static int g_fake_validate_calls = 0;
static void (*g_fake_validate_hook)(void) = NULL; /* runs after the early generation check, before the fork */

bool profiles_validate_candidate(const profile_t *candidate, profile_validate_mode_t mode, char *warnings_json,
                                  size_t warnings_json_cap, char *err_msg, size_t err_cap)
{
    g_fake_validate_calls++;
    if (g_fake_validate_hook) {
        void (*h)(void) = g_fake_validate_hook;
        g_fake_validate_hook = NULL;
        h();
    }
    TEST_CHECK(mode == PROFILE_VALIDATE_HARD, "LCD apply validates in HARD mode, same as the HTTP accept route");
    if (warnings_json && warnings_json_cap) {
        warnings_json[0] = '\0';
    }
    for (uint8_t i = 0; i < candidate->segment_count; i++) {
        if (candidate->segments[i].seg_kind == PROFILE_SEG_KIND_ZONE_RAMP &&
            candidate->segments[i].target_c > g_fake_zone_max_c) {
            snprintf(err_msg, err_cap, "segment %u target above zone max", (unsigned)(i + 1));
            return false;
        }
    }
    return true;
}

// ---- fakes: zone facts the shared trim rule (profile_trim_zones.h) reads ----
static float g_fake_trim_zone_max[3] = {1300.0f, 1300.0f, 1300.0f};
static bool g_fake_trim_zone_monitor[3];
bool zones_config_get_temp_limits(uint8_t zone_index, float *out_max_temp_c, float *out_min_temp_c)
{
    if (out_max_temp_c) *out_max_temp_c = zone_index < 3 ? g_fake_trim_zone_max[zone_index] : 0.0f;
    if (out_min_temp_c) *out_min_temp_c = 0.0f;
    return zone_index < 3;
}
bool zone_is_on_off(uint8_t zone_index) { (void)zone_index; return false; }
bool zone_is_monitor_only(uint8_t zone_index) { return zone_index < 3 && g_fake_trim_zone_monitor[zone_index]; }

// ---- fake: executor live status --------------------------------------------
static profile_executor_live_status_t g_fake_live_status;
void profile_executor_get_live_status(profile_executor_live_status_t *out)
{
    *out = g_fake_live_status;
}

// ---- fake: executor running copy (WP7b) ------------------------------------
static bool g_fake_running_valid;
static profile_t g_fake_running;
bool profile_executor_get_running_profile(profile_t *out, uint8_t expect_profile_id)
{
    if (!g_fake_running_valid || expect_profile_id != g_fake_live_status.profile_id) return false;
    *out = g_fake_running;
    return true;
}

#include "../drivers/persist/live_profile.c"
#include "../drivers/http/live_edit_apply.c"

// ---------------------------------------------------------------------------

static profile_t make_profile(const char *name)
{
    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, name, sizeof(p.name) - 1);
    p.zone_mask = 0x7;
    p.segment_count = 4;
    for (uint8_t i = 0; i < 3; i++) {
        p.segments[i].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        p.segments[i].target_c = 200.0f + 300.0f * i;
        p.segments[i].ramp_c_per_hr = 100.0f;
        p.segments[i].dwell_min = 10;
    }
    p.segments[3].seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    p.segments[3].io_target = PROFILE_IO_TARGET_RELAY_BASE;
    p.segments[3].io_state = 1;
    p.segments[3].io_blocking = 1;
    p.segments[3].dwell_min = 5;
    return p;
}

static void reset_world(void)
{
    char err[128];
    live_profile_clear(err, sizeof(err));
    memset(g_fake_slot_used, 0, sizeof(g_fake_slot_used));
    g_fake_builtin_on = false;
    g_fake_zone_max_c = 1300.0f;
    g_fake_validate_calls = 0;
    memset(&g_fake_live_status, 0, sizeof(g_fake_live_status));
    g_fake_running_valid = false;

    g_fake_slots[2] = make_profile("Bisque");
    g_fake_slot_used[2] = true;
    g_fake_slots[5] = make_profile("Glaze");
    g_fake_slot_used[5] = true;
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = 2;
    g_fake_live_status.segment_index = 1;
}

static bool nothing_pending(void)
{
    live_edit_record_t rec;
    return !live_profile_load_record(&rec) || !rec.pending;
}

static void test_seg_editable(void)
{
    TEST_SECTION("live_edit_seg_editable -- finished locked, relay/IO read-only, running/upcoming ramp editable");
    profile_t p = make_profile("x");
    TEST_CHECK(!live_edit_seg_editable(&p, 0, 1), "finished segment is not editable");
    TEST_CHECK(live_edit_seg_editable(&p, 1, 1), "running ZONE_RAMP segment is editable");
    TEST_CHECK(live_edit_seg_editable(&p, 2, 1), "upcoming ZONE_RAMP segment is editable");
    TEST_CHECK(!live_edit_seg_editable(&p, 3, 1), "upcoming RELAY_IO segment is read-only (web shows it read-only)");
    TEST_CHECK(!live_edit_seg_editable(&p, 4, 1), "index past segment_count is not editable");
    TEST_CHECK(live_edit_seg_phase(0, 1) == LIVE_EDIT_SEG_FINISHED, "phase: finished");
    TEST_CHECK(live_edit_seg_phase(1, 1) == LIVE_EDIT_SEG_RUNNING, "phase: running");
    TEST_CHECK(live_edit_seg_phase(2, 1) == LIVE_EDIT_SEG_UPCOMING, "phase: upcoming");
}

static void test_step_clamps(void)
{
    TEST_SECTION("live_edit_step -- steps and clamps to the HTTP parser's PROFILE_* bounds");
    profile_t p = make_profile("x");

    TEST_CHECK(!live_edit_step(&p, 0, 1, LIVE_EDIT_FIELD_TARGET, +1), "finished segment refuses a step");
    TEST_CHECK(p.segments[0].target_c == 200.0f, "finished segment unchanged");
    TEST_CHECK(!live_edit_step(&p, 3, 1, LIVE_EDIT_FIELD_DWELL, +1), "relay/IO segment refuses a step");
    TEST_CHECK(p.segments[3].dwell_min == 5, "relay/IO dwell unchanged");

    TEST_CHECK(live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_TARGET, +1), "target step up changes value");
    TEST_CHECK_NEAR(p.segments[1].target_c, 505.0f, 0.001f, "target +5 C");

    p.segments[1].target_c = 2013.0f;
    live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_TARGET, +1);
    TEST_CHECK_NEAR(p.segments[1].target_c, PROFILE_TARGET_C_MAX, 0.001f, "target clamps at 2015");
    TEST_CHECK(!live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_TARGET, +1), "target at max: no change");

    p.segments[1].target_c = 3.0f;
    live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_TARGET, -1);
    TEST_CHECK_NEAR(p.segments[1].target_c, 0.0f, 0.001f, "target clamps at 0");

    p.segments[1].ramp_c_per_hr = 998.0f;
    live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_RAMP, +1);
    TEST_CHECK_NEAR(p.segments[1].ramp_c_per_hr, PROFILE_RAMP_C_PER_HR_MAX, 0.001f, "ramp clamps at 1000");
    p.segments[1].ramp_c_per_hr = 2.0f;
    live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_RAMP, -1);
    TEST_CHECK_NEAR(p.segments[1].ramp_c_per_hr, 0.0f, 0.001f, "ramp clamps at 0 (= none)");

    p.segments[1].dwell_min = 1438;
    live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_DWELL, +1);
    TEST_CHECK(p.segments[1].dwell_min == PROFILE_DWELL_MIN_MAX, "dwell clamps at 1440");
    p.segments[1].dwell_min = 3;
    live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_DWELL, -1);
    TEST_CHECK(p.segments[1].dwell_min == 0, "dwell clamps at 0");
}

static void test_fields_in_range(void)
{
    TEST_SECTION("live_edit_fields_in_range -- the parser's per-segment ranges");
    char err[128];
    profile_t p = make_profile("x");
    TEST_CHECK(live_edit_fields_in_range(&p, err, sizeof(err)), "a normal profile is in range");

    p.segments[2].dwell_min = 1441;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)), "dwell 1441 refused");
    TEST_CHECK(strstr(err, "segment 3") != NULL, "reason names the segment");

    p = make_profile("x");
    p.segments[1].target_c = 2016.0f;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)), "target 2016 refused");
    p.segments[1].target_c = NAN;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)), "NaN target refused");

    p = make_profile("x");
    p.segments[1].ramp_c_per_hr = -1.0f;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)), "negative ramp refused");

    p = make_profile("x");
    p.segments[3].target_c = 5000.0f; /* meaningless on a RELAY_IO segment -- the parser never reads it */
    TEST_CHECK(live_edit_fields_in_range(&p, err, sizeof(err)), "relay/IO target is not range-checked");
}

static void test_load(void)
{
    TEST_SECTION("live_edit_load -- origin when nothing pending, working copy when pending, none when idle");
    reset_world();
    profile_t out;
    live_edit_ctx_t ctx;

    g_fake_live_status.active = false;
    TEST_CHECK(!live_edit_load(&out, &ctx), "no active firing: nothing to load");

    g_fake_live_status.active = true;
    TEST_CHECK(live_edit_load(&out, &ctx), "loads with a firing active");
    TEST_CHECK(strcmp(out.name, "Bisque") == 0, "loaded the origin profile");
    TEST_CHECK(ctx.origin_id == 2 && ctx.running_seg == 1, "ctx carries origin id and running segment");
    TEST_CHECK(ctx.generation == live_profile_generation(), "ctx carries the current generation");

    profile_t edited = g_fake_slots[2];
    edited.segments[2].target_c = 777.0f;
    char err[128];
    live_edit_record_t rec;
    profile_t tmp;
    TEST_CHECK(live_profile_fork(2, false, "Bisque", &g_fake_slots[2], &tmp, &rec, err, sizeof(err)), "web fork");
    TEST_CHECK(live_profile_save_working(&edited, err, sizeof(err)), "web save");
    TEST_CHECK(live_edit_load(&out, &ctx), "loads with a pending working copy");
    TEST_CHECK(out.segments[2].target_c == 777.0f, "loaded the pending working copy, not the origin");
}

static void test_apply_success_forks_then_saves(void)
{
    TEST_SECTION("live_edit_apply -- first Apply forks, saves, advances ctx.generation; executor sees a new "
                 "generation (same pickup mechanism as the web)");
    reset_world();
    profile_t w;
    live_edit_ctx_t ctx;
    char err[128];
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    uint32_t gen_before = live_profile_generation();

    TEST_CHECK(live_edit_step(&w, 1, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, +1), "edit running segment");
    TEST_CHECK(live_edit_step(&w, 2, ctx.running_seg, LIVE_EDIT_FIELD_DWELL, +1), "edit upcoming segment");
    w.zone_trim_c[1] = 6.5f; /* WP5b: the LCD apply persists the trims byte for byte */
    w.zone_trim_c[2] = -3.0f;
    w.trim_seg = (uint8_t)profile_peak_segment_index(&w);
    TEST_CHECK(live_edit_apply(&w, &ctx, err, sizeof(err)), "apply succeeds");
    TEST_CHECK(live_profile_generation() != gen_before, "generation bumped (executor pickup trigger)");
    TEST_CHECK(ctx.generation == live_profile_generation(), "ctx.generation follows the save");
    TEST_CHECK(g_fake_validate_calls == 1, "bounds validator ran exactly once");

    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.pending && rec.origin_id == 2, "pending record for origin 2");
    TEST_CHECK(strcmp(rec.origin_name, "Bisque") == 0, "fork used the slot name, as the fork route does");
    profile_t saved;
    TEST_CHECK(live_profile_load_working(&saved), "working copy readable");
    TEST_CHECK(saved.segments[1].target_c == 505.0f && saved.segments[2].dwell_min == 15, "edit persisted");
    TEST_CHECK(g_fake_slots[2].segments[1].target_c == 500.0f, "saved origin profile never touched");
    TEST_CHECK(saved.zone_trim_c[0] == 0.0f && saved.zone_trim_c[1] == 6.5f && saved.zone_trim_c[2] == -3.0f &&
                   saved.trim_seg == w.trim_seg,
               "WP5b: the LCD apply keeps the trims byte for byte");

    TEST_CHECK(live_edit_step(&w, 2, ctx.running_seg, LIVE_EDIT_FIELD_RAMP, +1), "second edit");
    TEST_CHECK(live_edit_apply(&w, &ctx, err, sizeof(err)), "second Apply from same page is not 'edited elsewhere'");
}

static void test_apply_refusals_write_nothing(void)
{
    TEST_SECTION("live_edit_apply -- every refusal leaves no fork and no save behind");
    profile_t w;
    live_edit_ctx_t ctx;
    char err[128];

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    w.segments[2].target_c = 1400.0f; /* above fake zone max, inside parser range */
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "bound violation refused");
    TEST_CHECK(strstr(err, "zone max") != NULL, "validator's reason surfaced");
    TEST_CHECK(nothing_pending(), "no fork left behind by a bound refusal");

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    w.segments[2].dwell_min = 2000;
    int calls = g_fake_validate_calls;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "parser-range violation refused");
    TEST_CHECK(g_fake_validate_calls == calls, "range check runs before the validator");
    TEST_CHECK(nothing_pending(), "no fork left behind by a range refusal");
    TEST_CHECK(strstr(err, "hold time must be between 0 and 1440 min") != NULL && strstr(err, "dwell_min") == NULL,
               "WEBUNIT-2: the hold-time refusal names the field as the page does");

    {   /* WEBUNIT-2: the target and ramp refusals read in the user's unit through the LCD exit (unit_text_render_inplace) */
        char msg[144];
        reset_world();
        TEST_CHECK(live_edit_load(&w, &ctx), "load");
        w.segments[2].target_c = 2100.0f;
        TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "target above the range refused");
        snprintf(msg, sizeof(msg), "Refused: %s", err);
        unit_text_render_inplace(msg, sizeof(msg), true);
        TEST_CHECK(strstr(msg, "segment 3: target temperature must be between 32F and 3659F") != NULL &&
                       strchr(msg, '\x01') == NULL && strstr(msg, "target_c") == NULL,
                   "F: target range 0..2015 C reads 32F and 3659F, no field name, no marker");
        snprintf(msg, sizeof(msg), "Refused: %s", err);
        unit_text_render_inplace(msg, sizeof(msg), false);
        TEST_CHECK(strstr(msg, "target temperature must be between 0C and 2015C") != NULL && strchr(msg, '\x01') == NULL,
                   "C: target range reads 0C and 2015C, no marker byte");
        reset_world();
        TEST_CHECK(live_edit_load(&w, &ctx), "load");
        w.segments[2].ramp_c_per_hr = 1500.0f;
        TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "ramp above the range refused");
        snprintf(msg, sizeof(msg), "Refused: %s", err);
        unit_text_render_inplace(msg, sizeof(msg), true);
        TEST_CHECK(strstr(msg, "segment 3: ramp rate must be between 0F/hr and 1800F/hr") != NULL && strchr(msg, '\x02') == NULL,
                   "F: ramp range 0..1000 C/hr reads 0F/hr and 1800F/hr (no +32)");
        snprintf(msg, sizeof(msg), "Refused: %s", err);
        unit_text_render_inplace(msg, sizeof(msg), false);
        TEST_CHECK(strstr(msg, "ramp rate must be between 0C/hr and 1000C/hr") != NULL && strchr(msg, '\x02') == NULL,
                   "C: ramp range reads 0C/hr and 1000C/hr");
    }

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    w.segments[0].target_c += 5.0f; /* segment 0 finished (running = 1) */
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "window violation refused");
    TEST_CHECK(err[0] != '\0', "window reason surfaced");
    TEST_CHECK(nothing_pending(), "no fork left behind by a window refusal");

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load at segment 1");
    w.segments[1].target_c += 5.0f;
    g_fake_live_status.segment_index = 2; /* firing advanced while page open */
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "segment that became finished is refused");
    TEST_CHECK(nothing_pending(), "no fork left behind by a frozen-meanwhile refusal");

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    g_fake_live_status.active = false;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "inactive firing refused");
    TEST_CHECK(nothing_pending(), "no fork when inactive");

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load profile 2");
    g_fake_live_status.profile_id = 5; /* firing ended and a different one started */
    g_fake_live_status.segment_index = 0;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "stale copy from another firing refused");
    TEST_CHECK(nothing_pending(), "profile 2's copy never saved as profile 5's working copy");

    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    {
        profile_t web = g_fake_slots[2];
        web.segments[2].target_c = 888.0f;
        live_edit_record_t rec;
        profile_t tmp;
        TEST_CHECK(live_profile_fork(2, false, "Bisque", &g_fake_slots[2], &tmp, &rec, err, sizeof(err)), "web fork");
        TEST_CHECK(live_profile_save_working(&web, err, sizeof(err)), "web save while LCD page open");
    }
    w.segments[2].dwell_min += 5;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "LCD refuses to overwrite the web's newer edit");
    profile_t saved;
    TEST_CHECK(live_profile_load_working(&saved) && saved.segments[2].target_c == 888.0f, "web edit survives");
}

static void web_fork_and_save(void)
{
    char err[128];
    live_edit_record_t rec;
    profile_t tmp;
    profile_t edited = g_fake_slots[2];
    edited.segments[2].target_c = 777.0f;
    live_profile_fork(2, false, "Bisque", &g_fake_slots[2], &tmp, &rec, err, sizeof(err));
    live_profile_save_working(&edited, err, sizeof(err));
}

static void test_apply_stale_generation_refused(void)
{
    TEST_SECTION("live_edit_apply -- a web save landing after the page opened makes LCD Apply refuse stale");
    char err[128];

    /* (a) before Apply: caught by the early check. */
    reset_world();
    profile_t w;
    live_edit_ctx_t ctx;
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    web_fork_and_save();
    TEST_CHECK(live_edit_step(&w, 1, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, +1), "edit");
    profile_t web_saved;
    TEST_CHECK(live_profile_load_working(&web_saved), "web working readable");
    g_fake_validate_calls = 0;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "early: apply refused");
    TEST_CHECK(g_fake_validate_calls == 0, "early: refused before the validator ran (early check, not the late one)");
    TEST_CHECK(strstr(err, "edited elsewhere") != NULL, "early: refused as edited elsewhere");
    profile_t after;
    TEST_CHECK(live_profile_load_working(&after) && memcmp(&after, &web_saved, sizeof(after)) == 0,
               "early: working profile unchanged");

    /* (b) between the early check and the save: caught only by the compare-and-save. */
    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load (b)");
    TEST_CHECK(live_edit_step(&w, 1, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, +1), "edit (b)");
    g_fake_validate_hook = web_fork_and_save;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "late: apply refused");
    TEST_CHECK(strstr(err, "edited elsewhere") != NULL, "late: refused as edited elsewhere");
    TEST_CHECK(live_profile_load_working(&after) && after.segments[2].target_c == 777.0f &&
                   after.segments[1].target_c == 500.0f,
               "late: web edit survives, LCD edit not written");
}

static void web_fork_builtin_and_save(void)
{
    char err[128];
    live_edit_record_t rec;
    profile_t tmp;
    profile_t edited = g_fake_builtin_profile;
    edited.segments[2].target_c = 777.0f;
    live_profile_fork(PROFILE_BUILTIN_ID_BASE, true, "C6TEST", &g_fake_builtin_profile, &tmp, &rec, err, sizeof(err));
    live_profile_save_working(&edited, err, sizeof(err));
}

static void test_fork_reuse_path_leaves_out_gen_alone(void)
{
    TEST_SECTION("live_edit_apply / live_profile_fork_gen -- a web fork landing between the pending check and "
                 "the LCD fork: *out_gen stays untouched and Apply refuses stale, web edit survives (REVIEW_WEBFX6 LOW-2)");
    char err[128];

    /* (a) direct: the already-pending path must not write *out_gen. */
    reset_world();
    g_fake_builtin_on = true;
    g_fake_builtin_profile = make_profile("Cone 6 long title");
    web_fork_builtin_and_save();
    profile_t out;
    live_edit_record_t rec;
    uint32_t gen = 0xDEADBEEFu;
    bool forked = true;
    TEST_CHECK(live_profile_fork_gen(PROFILE_BUILTIN_ID_BASE, true, "C6TEST", &g_fake_builtin_profile, &out, &rec, &gen,
                                      &forked, err, sizeof(err)),
               "reuse path succeeds");
    TEST_CHECK(!forked, "reuse path reports did_fork=false");
    TEST_CHECK(gen == 0xDEADBEEFu, "reuse path leaves *out_gen untouched");

    /* (b) through Apply, interleaved. */
    reset_world();
    g_fake_builtin_on = true;
    g_fake_builtin_profile = make_profile("Cone 6 long title");
    g_fake_live_status.profile_id = PROFILE_BUILTIN_ID_BASE;
    g_fake_live_status.segment_index = 0;
    profile_t w;
    live_edit_ctx_t ctx;
    TEST_CHECK(live_edit_load(&w, &ctx), "load builtin");
    TEST_CHECK(live_edit_step(&w, 1, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, +1), "edit");
    g_fake_builtin_entry_hook = web_fork_builtin_and_save;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "apply refused when a web fork+save raced the LCD fork");
    TEST_CHECK(strstr(err, "edited elsewhere") != NULL, "refused as edited elsewhere");
    g_fake_builtin_entry_hook = NULL;
    profile_t after;
    TEST_CHECK(live_profile_load_working(&after) && after.segments[2].target_c == 777.0f,
               "web edit survives, LCD edit not written");
}

static void test_apply_builtin_origin(void)
{
    TEST_SECTION("live_edit_apply -- builtin origin forks with the builtin's code as its name");
    reset_world();
    g_fake_builtin_on = true;
    g_fake_builtin_profile = make_profile("Cone 6 long title");
    g_fake_live_status.profile_id = PROFILE_BUILTIN_ID_BASE;
    g_fake_live_status.segment_index = 0;
    profile_t w;
    live_edit_ctx_t ctx;
    char err[128];
    TEST_CHECK(live_edit_load(&w, &ctx), "load builtin");
    live_edit_step(&w, 0, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, -1);
    TEST_CHECK(live_edit_apply(&w, &ctx, err, sizeof(err)), "apply on builtin succeeds");
    live_edit_record_t rec;
    TEST_CHECK(live_profile_load_record(&rec) && rec.origin_is_builtin, "record marks builtin origin");
    TEST_CHECK(strcmp(rec.origin_name, "C6TEST") == 0, "origin name is the builtin code, as the fork route uses");
}

static void test_apply_stale_foreign_origin_record_never_borrowed(void)
{
    TEST_SECTION("live_edit_apply -- origin_is_builtin is derived from THIS firing's origin id, never taken "
                 "from a stale live_edit record left pending by a DIFFERENT origin (review follow-up (a))");
    reset_world();

    // A previous, still-undecided live edit is on flash for the BUILTIN origin
    // -- e.g. that firing tripped or rebooted before the operator ever answered
    // the save-as/overwrite/discard prompt (live_edit_should_prompt()'s own
    // scenario). It is deliberately left pending: nothing decides or clears it.
    g_fake_builtin_on = true;
    g_fake_builtin_profile = make_profile("Cone 6 old");
    char err[128];
    live_edit_record_t stale_rec;
    profile_t tmp;
    TEST_CHECK(live_profile_fork(PROFILE_BUILTIN_ID_BASE, true, "C6TEST", &g_fake_builtin_profile, &tmp, &stale_rec,
                                  err, sizeof(err)),
               "stale fork for a builtin origin, left pending/undecided");

    // A NEW firing starts on a different, USER-SLOT origin (5, "Glaze") with no
    // pending record of its own -- the only record on flash still names the
    // builtin above.
    g_fake_live_status.active = true;
    g_fake_live_status.profile_id = 5;
    g_fake_live_status.segment_index = 1;

    profile_t w;
    live_edit_ctx_t ctx;
    TEST_CHECK(live_edit_load(&w, &ctx), "load origin 5 (Glaze, a user slot)");
    TEST_CHECK(live_edit_step(&w, 2, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, +1),
               "edit an upcoming, in-window segment -- otherwise unremarkable");
    bool ok = live_edit_apply(&w, &ctx, err, sizeof(err));
    TEST_CHECK(!ok, "still refused -- the stale builtin record must be resolved before a new one forks");
    TEST_CHECK(strstr(err, "already pending for a different profile") != NULL,
               "refused for the REAL reason (live_profile_fork()'s own stale-origin guard, reached only "
               "because the window check ahead of it correctly loaded origin 5 as a non-builtin) -- "
               "with the bug, origin_is_builtin is wrongly borrowed as true from the stale builtin record, "
               "profiles_builtin_get() then refuses id 5, and the apply is refused for the WRONG reason");
    TEST_CHECK(strstr(err, "origin profile not readable") == NULL,
               "must not report the wrong-accessor symptom of the origin_is_builtin-from-a-foreign-record bug");
}

static void test_poll(void)
{
    TEST_SECTION("live_edit_poll -- ended / other firing / edited elsewhere / pickup refusal");
    reset_world();
    profile_t w;
    live_edit_ctx_t ctx;
    char err[128];
    live_edit_poll_t pr;
    TEST_CHECK(live_edit_load(&w, &ctx), "load");

    live_edit_poll(&ctx, 0, &pr);
    TEST_CHECK(pr.state == LIVE_EDIT_POLL_OK && pr.running_seg == 1 && !pr.refused, "steady state");

    g_fake_live_status.segment_index = 2;
    live_edit_poll(&ctx, 0, &pr);
    TEST_CHECK(pr.running_seg == 2, "poll reports the advanced running segment");

    live_edit_step(&w, 2, 2, LIVE_EDIT_FIELD_DWELL, +1);
    ctx.running_seg = 2;
    TEST_CHECK(live_edit_apply(&w, &ctx, err, sizeof(err)), "apply");
    uint32_t applied = ctx.generation;
    g_fake_live_status.has_refusal = true;
    g_fake_live_status.refusal_generation = applied;
    snprintf(g_fake_live_status.refusal_err_msg, sizeof(g_fake_live_status.refusal_err_msg), "ramp too fast");
    live_edit_poll(&ctx, applied, &pr);
    TEST_CHECK(pr.refused && strcmp(pr.refusal_msg, "ramp too fast") == 0, "pickup refusal of our edit surfaced");
    g_fake_live_status.refusal_generation = applied - 1;
    live_edit_poll(&ctx, applied, &pr);
    TEST_CHECK(!pr.refused, "a refusal of some other generation is not attributed to this page");
    g_fake_live_status.has_refusal = false;

    TEST_CHECK(live_profile_save_working(&w, err, sizeof(err)), "someone else saves");
    live_edit_poll(&ctx, 0, &pr);
    TEST_CHECK(pr.state == LIVE_EDIT_POLL_EDITED_ELSEWHERE, "edited elsewhere detected");

    g_fake_live_status.profile_id = 5;
    live_edit_poll(&ctx, 0, &pr);
    TEST_CHECK(pr.state == LIVE_EDIT_POLL_OTHER_FIRING, "other firing detected");

    g_fake_live_status.active = false;
    live_edit_poll(&ctx, 0, &pr);
    TEST_CHECK(pr.state == LIVE_EDIT_POLL_ENDED, "firing end detected");
}

#ifdef _WIN32
#include <direct.h>
#define CFGM_MKDIR(p) _mkdir(p)
#define CFGM_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define CFGM_MKDIR(p) mkdir((p), 0755)
#define CFGM_RMDIR(p) rmdir(p)
#endif
#include "cfg_fs.h"

/* flash_worker_wait.c (linked for pref_cfg_fs) asks whether the flash worker
 * started; on the host there is no worker, so answer yes at once. */
bool uart_bridge_ext_flash_worker_started(void)
{
    return true;
}

/* The live-edit record and working profile are cfg-only (owner decision
 * 2026-10-07): the fork/save paths need a mounted cfg scratch directory. */
static void mount_fresh_cfg_scratch(void)
{
    static const char *const scratch = "cfg_fs_test_live_edit_apply";
    static const char *const files[] = {"prof_live_rec.bin", "prof_live_work.bin"};
    cfg_fs_deinit();
    for (size_t i = 0; i < 2; i++) {
        char path[600];
        snprintf(path, sizeof(path), "%s/.tmp/%s", scratch, files[i]);
        remove(path);
        snprintf(path, sizeof(path), "%s/%s", scratch, files[i]);
        remove(path);
    }
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s/.tmp", scratch);
    CFGM_RMDIR(tmp);
    CFGM_RMDIR(scratch);
    CFGM_MKDIR(scratch);
    (void)cfg_fs_init(scratch, NULL);
}

static void test_apply_refused_after_web_edit(void)
{
    TEST_SECTION("live_edit_apply -- REVIEW_WEBFX4 MED-1: a web edit between two Applies is refused 'edited elsewhere' "
                 "and the working copy keeps the web edit");
    reset_world();
    profile_t w;
    live_edit_ctx_t ctx;
    char err[128];
    TEST_CHECK(live_edit_load(&w, &ctx), "load");
    TEST_CHECK(live_edit_step(&w, 1, ctx.running_seg, LIVE_EDIT_FIELD_TARGET, +1), "edit");
    TEST_CHECK(live_edit_apply(&w, &ctx, err, sizeof(err)), "first Apply forks and saves");

    /* Stand-in for a web edit: save directly, bumping the generation past ctx.generation. */
    profile_t web;
    TEST_CHECK(live_profile_load_working(&web), "working copy readable");
    web.segments[1].target_c += 17.0f;
    TEST_CHECK(live_profile_save_working(&web, err, sizeof(err)), "web-style save");
    TEST_CHECK(ctx.generation != live_profile_generation(), "ctx.generation is now stale");

    TEST_CHECK(live_edit_step(&w, 2, ctx.running_seg, LIVE_EDIT_FIELD_DWELL, +1), "second LCD edit");
    err[0] = 0;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "second Apply refused");
    TEST_CHECK(strstr(err, "edited elsewhere") != NULL, "refusal says 'edited elsewhere'");
    profile_t after;
    TEST_CHECK(live_profile_load_working(&after) && memcmp(&after, &web, sizeof(after)) == 0,
               "working copy still holds the web edit");
}

/* Read a driver source next to this test (host tests cannot run the LVGL page; LU-03/LU-04 are
 * pinned by a source pattern, negtest mutates the same text). */
static char *read_driver_source(const char *rel)
{
    char path[512];
    snprintf(path, sizeof(path), "%s", __FILE__);
    char *slash = strrchr(path, '\\');
    char *slash2 = strrchr(path, '/');
    if (slash2 && (!slash || slash2 > slash)) slash = slash2;
    if (!slash) return NULL;
    snprintf(slash + 1, sizeof(path) - (size_t)(slash + 1 - path), "../drivers/%s", rel);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = calloc(1, 200000);
    if (buf) (void)fread(buf, 1, 199999, f);
    fclose(f);
    return buf;
}

static void test_lu03_lu04_source_pins(void)
{
    TEST_SECTION("LU-03 fork_out not read after free; LU-04 connect password wiped after the save");
    char *a = read_driver_source("http/live_edit_apply.c");
    TEST_CHECK(a != NULL, "read live_edit_apply.c");
    if (a) {
        char *fr = strstr(a, "heap_caps_free(fork_out)");
        TEST_CHECK(fr != NULL, "fork_out freed");
        TEST_CHECK(fr && !strstr(fr, "fork_out ? \"fork failed\""), "no read of fork_out after its free");
        TEST_CHECK(strstr(a, "fork_alloc_ok ? \"fork failed\"") != NULL, "bool taken before the free is used");
        free(a);
    }
    char *k = read_driver_source("ui/ui_lcd_keypad.c");
    TEST_CHECK(k != NULL, "read ui_lcd_keypad.c");
    if (k) {
        /* LU-01: the PBKDF2 verify must run on a worker, never inline on the LVGL task. */
        TEST_CHECK(strstr(k, "lcd_keypad_state_submit(") == NULL, "keypad never calls the inline submit");
        TEST_CHECK(strstr(k, "lcd_keypad_state_submit_begin(") != NULL, "keypad runs the begin half");
        TEST_CHECK(strstr(k, "ui_worker_submit_front(pin_verify_worker_task") != NULL,
                   "RB-01: verify runs on a worker task at the queue front");
        TEST_CHECK(strstr(k, "lv_async_call(pin_verify_done_async") == NULL, "the worker never calls lv_async_call (display library has no locking)");
        TEST_CHECK(strstr(k, "atomic_store(&s_pin_done, true)") != NULL && strstr(k, "ui_lcd_keypad_poll_pin_result") != NULL,
                   "result handed to the LVGL task by a flag");
        char *w = strstr(k, "static void pin_verify_worker_task");
        char *v = w ? strstr(w, "lcd_keypad_state_verify(") : NULL;
        char *f = strstr(k, "static void pin_verify_done_async");
        char *fin = f ? strstr(f, "lcd_keypad_state_submit_finish(") : NULL;
        TEST_CHECK(v != NULL && fin != NULL, "verify in the worker, finish in the async callback");
        free(k);
    }
    char *n = read_driver_source("ui/ui_page_network_manage.c");
    TEST_CHECK(n != NULL, "read ui_page_network_manage.c");
    if (n) {
        char *w = strstr(n, "static void connect_worker_task");
        char *end = w ? strstr(w, "\n}") : NULL;
        char *add = w ? strstr(w, "wifi_prov_add_network(") : NULL;
        char *wipe = w ? strstr(w, "memset(s_connect_job_password, 0, sizeof(s_connect_job_password))") : NULL;
        TEST_CHECK(w && end && add && wipe && wipe > add && wipe < end, "worker wipes password after the save");
        free(n);
    }
}

// WP5a review M2b: the LCD's load (fork source / window reference) applies the SAME start-time drop rule, so a firing
// whose trims were dropped at start does not see (or fork from) trims the executor never applied.
static void test_load_drops_invalid_trims_like_the_run_start(void)
{
    TEST_SECTION("live_edit_load -- stored trims that fail the start rule are dropped; valid ones are kept");
    reset_world();
    g_fake_live_status.active = true;
    profile_t *s = &g_fake_slots[2];
    int peak = profile_peak_segment_index(s);
    TEST_CHECK(peak >= 0, "setup: fixture has a peak");
    s->zone_mask = 0x01;
    s->zone_trim_c[0] = 6.0f;
    s->trim_seg = (uint8_t)peak;
    profile_t out;
    live_edit_ctx_t ctx;
    TEST_CHECK(live_edit_load(&out, &ctx) && out.zone_trim_c[0] == 6.0f && out.trim_seg == (uint8_t)peak,
              "valid trims are carried");
    g_fake_trim_zone_monitor[0] = true;
    TEST_CHECK(live_edit_load(&out, &ctx), "load works");
    TEST_CHECK(out.zone_trim_c[0] == 0.0f && out.trim_seg == PROFILE_TRIM_SEG_NONE,
              "a trim on a zone that no longer drives the run is dropped, as at start");
    g_fake_trim_zone_monitor[0] = false;
}

// WP5b: the LCD steps keep the trims byte for byte, except a target step that moves the peak (Q1 (a)); the range check
// knows the two v5 fields.
static void test_wp5b_lcd_trims(void)
{
    TEST_SECTION("LCD edit -- trims kept byte for byte, cleared when the peak moves; fields_in_range checks them");
    profile_t p = make_profile("t");
    int peak = profile_peak_segment_index(&p); /* segment 2 (800 C) */
    p.zone_trim_c[0] = 6.0f;
    p.zone_trim_c[2] = -4.5f;
    p.trim_seg = (uint8_t)peak;
    profile_t before = p;
    TEST_CHECK(live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_DWELL, +1) && live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_RAMP, +1) &&
                   live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_TARGET, +1),
               "setup: dwell, ramp and a non-peak target step all change something");
    TEST_CHECK(p.zone_trim_c[0] == before.zone_trim_c[0] && p.zone_trim_c[1] == before.zone_trim_c[1] &&
                   p.zone_trim_c[2] == before.zone_trim_c[2] && p.trim_seg == before.trim_seg,
               "steps that leave the peak alone keep the trims");
    {
        profile_t q = before; /* stepping the PEAK segment itself (index unchanged) clears: retarget in place */
        TEST_CHECK(live_edit_step(&q, 2, 1, LIVE_EDIT_FIELD_TARGET, +1) && !profile_has_trims(&q) &&
                       q.trim_seg == PROFILE_TRIM_SEG_NONE,
                   "an LCD target step on the peak segment clears the trims");
    }
    p.segments[1].target_c = 798.0f;
    TEST_CHECK(live_edit_step(&p, 1, 1, LIVE_EDIT_FIELD_TARGET, +1) && p.segments[1].target_c > p.segments[2].target_c,
               "setup: segment 1 now overtakes the peak");
    TEST_CHECK(!profile_has_trims(&p) && p.trim_seg == PROFILE_TRIM_SEG_NONE, "a target step that moves the peak clears the trims");

    char err[128];
    p = make_profile("t");
    p.trim_seg = (uint8_t)peak;
    p.zone_trim_c[1] = 6.0f;
    TEST_CHECK(live_edit_fields_in_range(&p, err, sizeof(err)), "a valid trim is in range");
    p.zone_trim_c[1] = 26.0f;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)) && strstr(err, "zone 2") != NULL, "trim over 25 C refused");
    p.zone_trim_c[1] = 0.3f;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)), "trim off the 0.5 C step refused");
    p.zone_trim_c[1] = NAN;
    TEST_CHECK(!live_edit_fields_in_range(&p, err, sizeof(err)), "NaN trim refused");
}

// WP7b: the fork source and the window reference are the executor's running copy, not the stored slot.
static void test_wp7b_running_copy_is_the_reference(void)
{
    TEST_SECTION("live_edit -- the running copy (profile_executor_get_running_profile) is the load source and the window reference");
    char err[128];
    reset_world();
    // The run is on a copy whose finished segment 0 differs from the stored slot (a mid-run re-save made the slot stale).
    g_fake_running = g_fake_slots[2];
    g_fake_running.segments[0].target_c += 40.0f;
    g_fake_running_valid = true;
    profile_t w;
    live_edit_ctx_t ctx;
    TEST_CHECK(live_edit_load(&w, &ctx), "load works");
    TEST_CHECK(w.segments[0].target_c == g_fake_running.segments[0].target_c, "loaded from the running copy, not the stored slot");
    // The stored profile as the candidate changes finished segment 0 against the running copy: refused by the window check.
    // Against the stored slot (no running copy) the same candidate passes (it is the unchanged slot).
    TEST_CHECK(live_edit_step(&w, 2, ctx.running_seg, LIVE_EDIT_FIELD_DWELL, +1), "setup: edit an upcoming segment");
    w.segments[0].target_c = g_fake_slots[2].segments[0].target_c;
    TEST_CHECK(!live_edit_apply(&w, &ctx, err, sizeof(err)), "a candidate that changes a finished segment of the RUNNING copy is refused");
    TEST_CHECK(nothing_pending(), "refused: nothing forked or saved");
    reset_world();
    TEST_CHECK(live_edit_load(&w, &ctx), "load without a running copy");
    TEST_CHECK(live_edit_step(&w, 2, ctx.running_seg, LIVE_EDIT_FIELD_DWELL, +1), "edit");
    TEST_CHECK(live_edit_apply(&w, &ctx, err, sizeof(err)), "same edit applies against the stored slot (fallback)");
}

int main(void)
{
    // fake_kv.c needs every partition initialized before hal_kv_open();
    // "profiles_nvs" is live_profile.c's private LIVE_PROFILE_NVS_PARTITION.
    hal_kv_init_partition("profiles_nvs");
    mount_fresh_cfg_scratch();

    test_seg_editable();
    test_step_clamps();
    test_fields_in_range();
    test_load();
    test_load_drops_invalid_trims_like_the_run_start();
    test_wp5b_lcd_trims();
    test_wp7b_running_copy_is_the_reference();
    test_apply_success_forks_then_saves();
    test_apply_refusals_write_nothing();
    test_apply_stale_generation_refused();
    test_fork_reuse_path_leaves_out_gen_alone();
    test_apply_refused_after_web_edit();
    test_apply_builtin_origin();
    test_apply_stale_foreign_origin_record_never_borrowed();
    test_poll();
    test_lu03_lu04_source_pins();

    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    return 0;
}
