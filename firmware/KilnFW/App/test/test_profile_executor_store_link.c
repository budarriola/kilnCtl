// test_profile_executor_store_link.c -- store-plus-consumer link test
// (docs/RELEASE_HARDENING.md, the "real store+consumer link test" item).
//
// test_profile_executor_prestart.c compiles the REAL profile_executor_run()
// but answers its profiles_http_get() call from a hand-built fake, so a drift
// between what the profile store writes/reads (profiles_http.c: profiles_http_save(),
// NVS blob layout, nvs_load_all_from(), profiles_http_get()) and what the
// executor consumes can never fail there. This executable links the REAL
// profiles_http.c (as its own object, over the real host hal_kv backend
// fake_kv.c; profiles_cfg_fs.c is linked too, and main() mounts a scratch cfg
// directory: since the NVS dual-write close, profile saves go to the cfg
// files only) and reuses the
// prestart test's fakes for everything else by #including that file with its
// main() renamed and its two profiles_http fakes compiled out
// (PEX_STORE_LINK_TEST). Own executable for the usual reason: the prestart
// fakes would multiply-define against other host tests.
//
// Fields compared (saved vs. held by the executor): profile.segment_count,
// zone_mask, name, and per segment seg_kind, target_c, ramp_c_per_hr,
// dwell_min. Other profile_t fields are not compared.
//
// Flow under test: profiles_http_save(id, ...) -> cfg file (scratch mount) ->
// in-memory state wiped -> profiles_http_start() reloads from the file ->
// profile_executor_run(id) reads it through the real profiles_http_get() ->
// s_exec.profile (what the executor actually holds) must equal what was saved.
#define PEX_STORE_LINK_TEST 1
#define main pex_prestart_suite_main
#include "test_profile_executor_prestart.c"
#undef main

#ifdef _WIN32
#include <direct.h>
#define SL_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define SL_MKDIR(p) mkdir((p), 0755)
#endif
#include "cfg_fs.h"
#include "profiles_http_internal.h" /* profiles_storage_ensure()/profiles_state_t */
#include "profiles_http.h"
#include "live_profile.h"
#include "http_auth_http.h"
#include "aux_outputs_cfg.h"

// ---- fakes for what profiles_http.c (separate object) needs and the prestart
// fakes do not already supply ------------------------------------------------
bool live_edit_name_collides_ex(const char *candidate_name, const char *(*name_at)(void *ctx, uint8_t id), void *ctx,
                                uint8_t self_id, bool include_builtins, char *err_msg, size_t err_cap)
{
    (void)candidate_name; (void)name_at; (void)ctx; (void)self_id; (void)include_builtins;
    if (err_msg && err_cap) err_msg[0] = '\0';
    return false; /* dup-name policy is test_profiles_http.c's job */
}

esp_err_t kiln_http_register(httpd_handle_t server, const httpd_uri_t *uri_handler)
{
    (void)server; (void)uri_handler;
    return ESP_OK;
}
// aux_outputs_cfg_get()/aux_outputs_cfg_enabled_mask() now live in the
// prestart file's controllable fakes (spare-relay WP-3), which this file
// #includes; profiles_http.c (real object here) reads those same fakes.
bool zones_config_get_zone_type(uint8_t zone_index, zone_type_t *out_type)
{
    if (out_type) *out_type = ZONE_TYPE_HEATER;
    return zone_index < 8;
}
bool zones_config_get_tuning_quality(uint8_t zone_index, zone_tuning_quality_t *out)
{
    (void)zone_index;
    if (out) memset(out, 0, sizeof(*out));
    return false; /* no persisted tuning -- feasibility falls back to its defaults */
}

// Built-in schedules are not under test (the prestart fixture does not link
// profiles_builtin.c either): no id is a built-in, so every slot resolves to a
// user slot read from the real store.
const builtin_profile_t g_builtin_profiles[1] = { { { 0 }, NULL, NULL, NULL, PROFILE_FIRING_BISQUE, 0, 0, { { 0 } } } };
/* g_builtin_profile_count: already defined (0) by the prestart fixture above. */
bool profiles_builtin_id_valid(uint8_t id) { (void)id; return false; }
bool profiles_builtin_get(uint8_t id, profile_t *out) { (void)id; (void)out; return false; }
const builtin_profile_t *profiles_builtin_entry(uint8_t id) { (void)id; return NULL; }
bool profiles_builtin_is_hidden(uint8_t id) { (void)id; return false; }
esp_err_t profiles_builtin_set_hidden(uint8_t id, bool hidden) { (void)id; (void)hidden; return ESP_OK; }
esp_err_t profiles_builtin_restore_all(void) { return ESP_OK; }

// httpd/web symbols the (never-invoked here) handlers in profiles_catalog_http.c /
// profiles_edit_http.c reference; only link-time presence matters.
esp_err_t system_mode_gate_http_send_refusal(httpd_req_t *req, const char *reason)
{
    (void)req;
    (void)reason;
    return ESP_OK;
}
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v) { (void)r; (void)f; (void)v; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, long long n) { (void)r; (void)b; (void)n; return ESP_OK; }
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *b, size_t n) { (void)r; (void)b; (void)n; return ESP_OK; }
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *st) { (void)r; (void)st; return ESP_OK; }
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *b, size_t n) { (void)r; (void)b; (void)n; return ESP_FAIL; }
esp_err_t httpd_query_key_value(const char *q, const char *k, char *v, size_t n) { (void)q; (void)k; (void)v; (void)n; return ESP_FAIL; }
bool web_client_accepts_gzip(httpd_req_t *r) { (void)r; return true; }
esp_err_t web_send_gzip_not_acceptable(httpd_req_t *r, const char *t, const char *p) { (void)r; (void)t; (void)p; return ESP_OK; }
void web_set_asset_cache_headers(httpd_req_t *r) { (void)r; }

static void pex_check_seg(const profile_segment_t *got, const profile_segment_t *want, int idx, const char *ctx)
{
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: segment %d seg_kind", ctx, idx);
    TEST_CHECK(got->seg_kind == want->seg_kind, msg);
    snprintf(msg, sizeof(msg), "%s: segment %d target_c", ctx, idx);
    TEST_CHECK(fabsf(got->target_c - want->target_c) < 1e-6f, msg);
    snprintf(msg, sizeof(msg), "%s: segment %d ramp_c_per_hr", ctx, idx);
    TEST_CHECK(fabsf(got->ramp_c_per_hr - want->ramp_c_per_hr) < 1e-6f, msg);
    snprintf(msg, sizeof(msg), "%s: segment %d dwell_min", ctx, idx);
    TEST_CHECK(got->dwell_min == want->dwell_min, msg);
}

static void pex_store_then_run(uint8_t slot, const profile_t *want, const char *ctx)
{
    /* Zone 0's limits must be in place BEFORE the save: the real profiles_http_save()
     * refuses a ramp above the zone's ceiling (warm_start_test_setup() sets the same values later). */
    g_stub_max_ramp_c_per_hr[0] = 500.0f;
    g_stub_max_temp_c[0] = 1300.0f;

    char err[160] = {0};
    uint8_t out_id = 0xFF;
    uint8_t warns = 0;

    /* Review 14 LOW-5: writers are refused until the boot load published; the real firmware runs it first. */
    (void)profiles_http_start();
    bool saved = profiles_http_save(slot, want, &out_id, &warns, err, sizeof(err));
    if (!saved) printf("  save error: %s\n", err);
    TEST_CHECK(saved, "profiles_http_save must accept the profile");
    TEST_CHECK(out_id == slot, "profiles_http_save must commit to the requested slot");

    /* Wipe the in-memory catalog and reload from the persisted NVS blobs the
     * way boot does, so the executor reads what the store LAYOUT round-trips,
     * not a still-resident copy of the caller's struct. profiles_http_start()
     * returns ESP_ERR_INVALID_STATE (no httpd server in the host build) only
     * AFTER the load. */
    memset(profiles_storage_ensure(), 0, sizeof(profiles_state_t));
    (void)profiles_http_start();

    profile_t via_store;
    memset(&via_store, 0, sizeof(via_store));
    TEST_CHECK(profiles_http_get(slot, &via_store), "profiles_http_get must find the reloaded slot");

    /* Executor start: the real profile_executor_run() pulls the profile via
     * profiles_http_get() (profile_executor_run.c) -- the prestart fixture
     * supplies zone/thermo/relay state; the profile itself comes ONLY from the store. */
    warm_start_test_setup(want, 50.0f); /* its fake profile out is unused: the fake getter is compiled out */
    s_exec.lb_seg = 3u; s_exec.lb_verdict_mask = 0x07u; s_exec.lb_run_s = 99.0f; s_exec.lb_resp_s = 99.0f; s_exec.lb_need_s = 99.0f; s_exec.lb_gap = true; s_exec.lb_resp_done = true; s_exec.lb_reheat = true; s_exec.lb_defer_tick = true; s_exec.lb_deferred_run = true; s_exec.lb_gap_s = 5.0f; s_exec.lb_gap_n = 2; s_exec.lb_over_s = 7.0f; s_exec.lb_reheat_s = 9.0f; /* LEADBACK: left over from an earlier run */
    bool ok = profile_executor_run(slot, err, sizeof(err));
    TEST_CHECK(ok, "profile_executor_run must start a profile read from the real store");
    TEST_CHECK(s_exec.lb_seg == 0u && s_exec.lb_verdict_mask == 0u && s_exec.lb_run_s == 0.0f && s_exec.lb_resp_s == 0.0f && s_exec.lb_need_s == 0.0f && !s_exec.lb_gap && !s_exec.lb_resp_done && !s_exec.lb_reheat && !s_exec.lb_defer_tick && !s_exec.lb_deferred_run && s_exec.lb_gap_s == 0.0f && s_exec.lb_gap_n == 0 && s_exec.lb_over_s == 0.0f && s_exec.lb_reheat_s == 0.0f, "LEADBACK: a run start clears the deferral latch, the remembered verdict and every clock");
    if (!ok) {
        printf("  run error: %s\n", err);
        return;
    }
    TEST_CHECK(s_exec.profile.segment_count == want->segment_count, "executor segment_count equals stored");
    TEST_CHECK(s_exec.profile.zone_mask == want->zone_mask, "executor zone_mask equals stored");
    TEST_CHECK(strcmp(s_exec.profile.name, want->name) == 0, "executor profile name equals stored");
    for (int i = 0; i < want->segment_count; i++) {
        pex_check_seg(&s_exec.profile.segments[i], &want->segments[i], i, ctx);
    }
    TEST_CHECK(s_exec.segment_index == 0, "executor starts at segment 0 of the stored profile");
    TEST_CHECK(fabsf(s_exec.target_c - 50.0f) < 0.01f, "executor target seeds from the reading");
    TEST_CHECK(fabsf(s_exec.profile.segments[0].target_c - want->segments[0].target_c) < 1e-6f,
               "segment 0 ramp target the executor will chase is the stored one");
    profile_executor_halt();
}

static void test_store_to_executor_multi_segment_profile(void)
{
    TEST_SECTION("store -> executor: multi-segment profile, middle slot");
    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "StoreLinkMid", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x01;
    p.segment_count = 4;
    p.segments[0] = zone_ramp_seg(120.5f, 80.0f, 5);
    p.segments[1] = zone_ramp_seg(573.0f, 150.0f, 0);
    p.segments[2] = zone_ramp_seg(1010.0f, 99.0f, 17);
    p.segments[3] = zone_ramp_seg(300.0f, 123.0f, 61);
    pex_store_then_run(3, &p, "mid slot");
}

static void test_store_to_executor_highest_slot_max_segments(void)
{
    TEST_SECTION("store -> executor: highest user slot, PROFILE_MAX_SEGMENTS segments");
    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "StoreLinkMax", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x01;
    p.segment_count = PROFILE_MAX_SEGMENTS;
    for (int i = 0; i < PROFILE_MAX_SEGMENTS; i++) {
        p.segments[i] = zone_ramp_seg(100.0f + 37.0f * (float)i, 50.0f + (float)i, (uint32_t)(i * 3 + 1));
    }
    pex_store_then_run(PROFILES_MAX_COUNT - 1, &p, "last slot");
}

// WP5a, docs/WITNESS_CONE.md sec 11 Q1 (a): trims that validate at start reach the executor; trims that no
// longer validate (a zone ceiling lowered after the save) are dropped for that firing while the SAVED profile keeps
// them; zero trims run exactly as before.
static void test_trims_at_start(void)
{
    TEST_SECTION("store -> executor: trims carried when valid, dropped (not blocked) when they no longer validate");
    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "TrimStart", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x01;
    p.segment_count = 3;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 5);
    p.segments[1] = zone_ramp_seg(1000.0f, 150.0f, 10);
    p.segments[2] = zone_ramp_seg(300.0f, 90.0f, 0);
    p.zone_trim_c[0] = 8.5f;
    p.trim_seg = 1; /* the peak */
    pex_store_then_run(4, &p, "trimmed");
    TEST_CHECK(s_exec.profile.zone_trim_c[0] == 8.5f && s_exec.profile.trim_seg == 1,
               "valid trims reach the executor's profile copy");

    /* Re-run with the zone ceiling lowered AFTER the save: 1000 + 8.5 > 1005 - 10. The profile still starts. */
    char err[160] = {0};
    warm_start_test_setup(&p, 50.0f); /* resets the zone stubs: set the lowered ceiling after it */
    g_stub_max_temp_c[0] = 1005.0f;
    TEST_CHECK(profile_executor_run(4, err, sizeof(err)), "a start whose trims no longer validate is NOT refused");
    TEST_CHECK(s_exec.profile.zone_trim_c[0] == 0.0f && s_exec.profile.trim_seg == PROFILE_TRIM_SEG_NONE,
               "the executor copy runs with zero trims and trim_seg NONE");
    TEST_CHECK(s_exec.profile.segments[1].target_c == 1000.0f && s_exec.profile.segment_count == 3,
               "the schedule itself is untouched");
    profile_executor_halt();
    profile_t stored;
    TEST_CHECK(profiles_http_get(4, &stored) && stored.zone_trim_c[0] == 8.5f && stored.trim_seg == 1,
               "the saved profile is unchanged");

    {
        uint8_t m = 0xEE, w = 0xEE, z = 0xEE;
        TEST_CHECK(profile_executor_get_trim_drop(&m, &w, &z), "the drop record is readable");
        TEST_CHECK(m == 0x01 && w == PROFILE_TRIM_OVER_CEILING && z == 0,
                   "the executor recorded the dropped zone mask, the reason and the zone");
    }

    /* A monitor-only zone drops them too. */
    warm_start_test_setup(&p, 50.0f);
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_zone_monitor_only[0] = true;
    bool ran = profile_executor_run(4, err, sizeof(err));
    g_stub_zone_monitor_only[0] = false;
    if (ran) {
        TEST_CHECK(s_exec.profile.zone_trim_c[0] == 0.0f, "a trim on a zone that no longer drives the run is dropped");
        profile_executor_halt();
    }

    /* The record is rewritten on every run: a clean start after a dropped one reports nothing dropped. */
    /* No warm_start_test_setup() here: it re-inits s_exec and would hide a record that is not reset per run. */
    g_stub_max_temp_c[0] = 1300.0f;
    s_exec.wzr_finish_req = true; s_exec.wzr_cand = 0x2; s_exec.wzr_cand_seen = 0x2; s_exec.wzr.held_s = 999.0f; s_exec.wzr.near_eval = true; /* weaktop: stale state of an earlier run */
    s_exec.zones[0].lead_backoff_c = -5.0f;
    TEST_CHECK(profile_executor_run(4, err, sizeof(err)), "clean start with valid trims");
    TEST_CHECK(!s_exec.wzr_finish_req && s_exec.wzr_cand == 0 && s_exec.wzr_cand_seen == 0 && s_exec.wzr.held_s == 0.0f && !s_exec.wzr.near_eval && s_exec.zones[0].lead_backoff_c == 0.0f,
               "weaktop: a run start clears the finish request, the candidate memory, the hold-back counters and the lead offsets");
    {
        uint8_t m = 0xEE, w = 0xEE;
        (void)profile_executor_get_trim_drop(&m, &w, NULL);
        TEST_CHECK(m == 0 && w == PROFILE_TRIM_OK, "the drop record is reset by the next run (no stale drop)");
    }
    profile_executor_halt();

    /* Zero trims: the executor copy is identical to the stored one. */
    p.zone_trim_c[0] = 0.0f;
    p.trim_seg = PROFILE_TRIM_SEG_NONE;
    pex_store_then_run(5, &p, "zero trims");
    TEST_CHECK(s_exec.profile.zone_trim_c[0] == 0.0f && s_exec.profile.trim_seg == PROFILE_TRIM_SEG_NONE,
               "zero trims stay zero");
}

// WP5a review L2: zone 0 is a heater, zone 1 is monitor-only and holds the trim. The run must start (zone 0 drives it)
// and the trim must be dropped because zone 1 does not drive the run -- i.e. the drive predicate is really consulted.
static void test_trim_on_monitor_only_zone_with_heater_zone0(void)
{
    TEST_SECTION("store -> executor: trim held by a monitor-only zone 1 (zone 0 a heater) starts and is dropped");
    profile_t p;
    memset(&p, 0, sizeof(p));
    strncpy(p.name, "TrimMon", PROFILE_NAME_MAX_LEN);
    p.zone_mask = 0x03;
    p.segment_count = 2;
    p.segments[0] = zone_ramp_seg(200.0f, 100.0f, 5);
    p.segments[1] = zone_ramp_seg(1000.0f, 150.0f, 10);
    p.zone_trim_c[1] = 7.0f;
    p.trim_seg = 1;
    g_stub_thermo_count = 2;
    g_stub_max_ramp_c_per_hr[1] = 500.0f;
    g_stub_max_temp_c[1] = 1300.0f;
    (void)profiles_http_start();
    uint8_t out_id = 0xFF, warns = 0;
    char err[160] = {0};
    g_stub_max_ramp_c_per_hr[0] = 500.0f;
    g_stub_max_temp_c[0] = 1300.0f;
    TEST_CHECK(profiles_http_save(6, &p, &out_id, &warns, err, sizeof(err)), "save ok");
    warm_start_test_setup(&p, 50.0f);
    g_stub_max_temp_c[0] = 1300.0f;
    g_stub_max_temp_c[1] = 1300.0f;
    g_stub_max_ramp_c_per_hr[0] = 500.0f;
    g_stub_max_ramp_c_per_hr[1] = 500.0f;
    g_stub_zone_monitor_only[1] = true;
    bool ran = profile_executor_run(6, err, sizeof(err));
    g_stub_zone_monitor_only[1] = false;
    TEST_CHECK(ran, "the run starts (zone 0 drives it)");
    if (ran) {
        uint8_t m = 0, w = 0, z = 0;
        (void)profile_executor_get_trim_drop(&m, &w, &z);
        TEST_CHECK(s_exec.profile.zone_trim_c[1] == 0.0f && s_exec.profile.trim_seg == PROFILE_TRIM_SEG_NONE,
                   "the monitor-only zone's trim is dropped");
        TEST_CHECK(m == 0x02 && w == PROFILE_TRIM_BAD_ZONE && z == 1, "recorded: zone 1, BAD_ZONE");
        profile_executor_halt();
    } else {
        printf("  run error: %s\n", err);
    }
    g_stub_thermo_count = 1;
}

int main(void)
{
    g_stub_thermo_count = 1; /* zone 0 configured so the real save accepts zone_mask 0x01 */
    fake_kv_reset_all();
    hal_kv_init_partition("profiles_nvs");
    hal_kv_init_partition(NULL);
    {
        /* Clean scratch cfg mount: start from no leftover profile files. */
        const char *base = "cfg_fs_test_store_link";
        (void)SL_MKDIR(base);
        cfg_fs_deinit();
        TEST_CHECK(cfg_fs_init(base, NULL) == ESP_OK, "cfg_fs mounts against the scratch dir");
        cfg_fs_entry_t ents[64];
        size_t n = 0;
        if (cfg_fs_list("", ents, 64, &n) == ESP_OK) {
            for (size_t i = 0; i < n; i++) {
                (void)cfg_fs_delete(ents[i].name);
            }
        }
    }
    test_store_to_executor_multi_segment_profile();
    test_store_to_executor_highest_slot_max_segments();
    test_trims_at_start();
    test_trim_on_monitor_only_zone_with_heater_zone0();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
