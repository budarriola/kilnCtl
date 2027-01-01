// GET side of zones_http_handlers.c's split (2026-09-04, ROADMAP.md M15's
// 1500-line item) -- see zones_http_internal.h for the full split
// map. MOVE-ONLY: page_get_handler()/zones_json_escape()/
// safety_config_page_get_handler()/zones_get_handler(), unchanged, still
// declared non-static (as they already were) in zones_http_internal.h so
// zones_http.c's route table and zones_http_post_parse.c's
// zones_json_escape() caller keep reaching them the same way.

#include "../common/json_escape_ctl.h"
#include "../common/json_f32_exact.h" /* WIZ-A1 ruling 2: a stored float prints so that it reads back to the same float */
#include "zones_http_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "MAX31856.h"
#include "pid_fuzzy.h" /* pid_fuzzy_derive_bands() -- fuzzy_model_valid, see its call site below */
#include "safety_ceiling_sync.h" /* owner request 2026-09-10 -- Pico abs_max_temp_c tracking display */
#include "web_encoding.h"
#include "tc_suspect_store.h" /* decision 70: per-zone suspect-thermocouple state */

/* Embedded via EMBED_TXTFILES, pre-gzipped at configure time by
 * App/drivers/CMakeLists.txt -- same convention as every other *_page.html
 * in this component (see web_encoding.h's header comment for the flash-
 * budget reasoning that makes gzip the only stored representation). */
extern const uint8_t zones_page_html_gz_start[] asm("_binary_zones_page_html_gz_start");
extern const uint8_t zones_page_html_gz_end[] asm("_binary_zones_page_html_gz_end");
/* The safety-timings page (/settings/safety). Served from this file rather
 * than a module of its own because it edits the same zones_cfg_t record
 * through the same /api/zones endpoint -- see the page's own header comment
 * on why the two pages have to echo each other's fields back. */
extern const uint8_t safety_config_page_html_gz_start[] asm("_binary_safety_config_page_html_gz_start");
extern const uint8_t safety_config_page_html_gz_end[] asm("_binary_safety_config_page_html_gz_end");

/* ---- HTTP handlers --------------------------------------------------------- */

/* Same content-negotiation shape as diagnostics_http.c's send_gz_page():
 * web_client_accepts_gzip() covers the "no Accept-Encoding header" (legal,
 * served gzip per RFC 9110 s12.5.3) and "header present but excludes gzip"
 * (406, since this server keeps no uncompressed copy) cases; see
 * web_encoding.h for the full rationale. */
esp_err_t page_get_handler(httpd_req_t *req)
{
    if (!web_client_accepts_gzip(req)) {
        return web_send_gzip_not_acceptable(req, ZONES_HTTP_TAG, "zones_page.html");
    }
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    web_set_asset_cache_headers(req);
    return httpd_resp_send(req, (const char *)zones_page_html_gz_start,
                           (size_t)(zones_page_html_gz_end - zones_page_html_gz_start));
}

/* Same escaping convention as wifi_provision_http.c's json_escape -- a zone
 * name came from a POST body at some point, so it's untrusted-ish. Named
 * zones_json_escape (not json_escape) because dashboard_json.c has its own
 * copy with external linkage too; two same-named externally-linked symbols
 * collide at link time. */
void zones_json_escape(const char *src, char *out, size_t out_cap)
{
    kiln_json_escape_ctl(src, out, out_cap);
}

esp_err_t safety_config_page_get_handler(httpd_req_t *req)
{
    if (!web_client_accepts_gzip(req)) {
        return web_send_gzip_not_acceptable(req, ZONES_HTTP_TAG, "safety_config_page.html");
    }
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    web_set_asset_cache_headers(req);
    return httpd_resp_send(req, (const char *)safety_config_page_html_gz_start,
                           (size_t)(safety_config_page_html_gz_end - safety_config_page_html_gz_start));
}

esp_err_t zones_get_handler(httpd_req_t *req)
{
    /* HEAP, not stack -- this was easily the largest single transient
     * buffer on the httpd_worker task's request path (dashboard_http.c's
     * profile_exec/control/autotune_matrix/profile_plan handlers all share
     * this same task and stack; httpd_worker was measured at 64 bytes free
     * of 8192 live). At 5760 bytes this one buffer alone was more than 70%
     * of the entire 8192-byte task stack. Freed on every return path
     * (success and truncated). */
    const size_t json_cap = 7936; /* 7360 -> 7936 (WIZ-A1, 2026-12-31): the guard, heater and timing-profile floats print
                      * as F32_EXACT (up to 9 digits) instead of %.1f/%.3f; SPIRAM heap, no DRAM cost. Heap buffer (heap_caps_malloc below, not
                      * stack). Was 7360 and STILL 7360 as of `fuzzy_model_valid`
                      * (2026-09-14, GAP 2, docs/audits/observability_gaps_
                      * closed_2026-09-14.md): one new bool key/zone,
                      * "fuzzy_model_valid":true, (25 bytes) x
                      * MAX31856_CHANNEL_COUNT (3) = 75 bytes, spent out of
                      * the 854-byte headroom the zones_diag split (below)
                      * recovered, leaving 779 on paper; re-measured 475 bytes
                      * on 2026-10-12 (6885 of 7360 used) -- confirmed by
                      * test_zones_get_handler_max_width_response_fits_
                      * json_cap().
                      * STILL 7360 as of the 2026-09-14 zones_diag
                      * split (docs/audits/zones_diag_endpoint_split_2026-09-
                      * 14.md): coupling_tau_c%u/coupling_dead_time_c%u and
                      * model_fit_temp_c/model_fit_ambient_c moved OFF this
                      * handler onto GET /api/zones_diag (zones_diag_get_
                      * handler() below, its own separate, smaller json_cap),
                      * recovering headroom from 161 to 854 bytes -- confirmed
                      * by test_zones_get_handler_max_width_response_fits_
                      * json_cap(), not left at the stale pre-split figure the
                      * rest of this comment chain still describes below.
                      * STILL 7360 as of ZONES_CFG_VERSION 21->22
                      * (2026-09-06, progress_band_c, Opus review of
                      * 992f3954 item 3): the per-field comment chain below
                      * stopped being updated at v13, but every field added
                      * since (coupling_diag_k_dc, ease_off_window_mult,
                      * approach_rate_cap_c_per_hr, error_band_c/
                      * rate_band_c_per_s, settings_source_groups, and now
                      * progress_band_c) fits without a bump -- confirmed by
                      * test_zones_get_handler_max_width_response_fits_json_
                      * cap() (test_zones_http.c), which drives the REAL
                      * handler with every zone/profile/relay field pinned
                      * at its documented MAX bound rather than hand-
                      * estimating byte counts the way every entry below
                      * this one did. Measured worst-case render: 6465
                      * bytes, leaving 895 bytes of headroom -- no bump
                      * needed. Re-run that test (not a hand recount) before
                      * concluding a future field addition is still safe.
                      * 6528 -> 7360 (2026-09-01, ZONES_CFG_VERSION
                      * 12->13, the tuning-quality record): 11 new keys a
                      * zone (tuning_valid/method/rule/settled/extrapolation_
                      * converged/tau_consistent/baseline_c/step_ambient_c/
                      * raw_rise_c/rise_inf_c/seq), worst case ~35 bytes each
                      * ("tuning_extrapolation_converged":false, is the
                      * longest) = ~385 bytes/zone x MAX31856_CHANNEL_COUNT
                      * (3) zones = ~1155 bytes, leaving ~677 bytes of
                      * headroom in the 832 bytes this bump grants.
                      * 5760 -> 6528 (2026-08-31, ZONES_CFG_VERSION
                      * 11->12): coupling_tau_c%u/coupling_dead_time_c%u add
                      * two more indexed keys per cell alongside coupling_c%u.
                      * Worst case per cell is both new keys at once:
                      * "coupling_tau_c%u":86400.0, (~26 bytes) plus
                      * "coupling_dead_time_c%u":86400.0, (~32 bytes) = ~58
                      * bytes/cell x MAX31856_CHANNEL_COUNT^2 (9) cells =
                      * ~522 bytes, leaving ~246 bytes of headroom in the 768
                      * bytes this bump grants -- still adequate, not
                      * changing the size, just correcting this estimate.
                      * 5632 -> 5760 (2026-08-30, same-day follow-up,
                      * ZONES_CFG_VERSION 10->11): coupling_coeff/
                      * coupling_neighbor_zone (2 keys) replaced by
                      * MAX31856_CHANNEL_COUNT indexed coupling_c%u keys (3
                      * keys, ~20 bytes each worst case) -- net +1 key/zone,
                      * ~60 bytes across 3 zones, rounded up generously.
                      * 5120 -> 5632 (2026-08-30, PID_EXPANSION_PLAN.md Phase 4):
                      * four new per-zone keys/values (fuzzy_strength_pct,
                      * coupling_coeff, coupling_neighbor_zone, settings_source
                      * -- ~130 bytes a zone at worst, MAX31856_CHANNEL_COUNT
                      * zones), comfortably inside this bump.
                      * 4608 -> 5120 (2026-08-27+2, Tasks 1/2/3): one
                      * top-level safety_wiring object (~110 bytes) plus
                      * ct_warn_mask (~20 bytes), and two new per-zone keys
                      * (normal_current_measured/normal_current_a, ~50 bytes
                      * a zone) -- comfortably inside the ~500 bytes of
                      * headroom this bumps by.
                      * 4352 -> 4608 (2026-08-27, ZONES_CFG_VERSION 8->9,
                      * timing profiles): the nine v8 override keys/values move
                      * OFF each zone object and onto a new top-level
                      * timing_profiles array, one object per profile
                      * (name + the same nine keys/values that used to be
                      * inline on every zone, up to MAX31856_CHANNEL_COUNT of
                      * them) -- roughly what the per-zone removal frees up,
                      * since worst case (every zone its own profile) is the
                      * same MAX31856_CHANNEL_COUNT repeats of the same nine
                      * keys either way. Each zone object shrinks by those nine
                      * keys/values (~250 bytes) and grows by one
                      * "timing_profile":%u (~20 bytes); the net is a modest
                      * increase, not a decrease, because the new
                      * timing_profiles array also carries a name string per
                      * profile that the old inline fields never had. Sized
                      * with headroom rather than computed exactly, same
                      * discipline as every prior bump of this buffer.
                      * 2816 -> 4352 (2026-08-27) with the nine v8 per-zone
                      * overrides plus one global: nine float keys a zone,
                      * whose names alone run ~250 bytes before any values.
                      * 2688 -> 2816 (2026-08-27) with ct_mask: one small integer
                      * key/value per zone, well under the 128 bytes added.
                      * 1024 -> 1536 with heater_window_ms/min_on_ms/min_off_ms,
                      * 1536 -> 1792 with cross_zone_max_delta_c,
                      * 1792 -> 2048 with the three plant-model fields (their
                      * key names alone are ~50 bytes a zone before values),
                      * 2048 -> 2560 with the 8 guard-threshold overrides,
                      * 2560 -> 2688 with tc_type/safety_tc_type (2026-08-21):
                      * one small integer per zone plus one top-level field.
                      * thermo_mask (TODO.md 10.8) added ~20 bytes/zone --
                      * left inside the existing 2560 headroom rather than
                      * bumped again, MAX31856_CHANNEL_COUNT zones' worth of
                      * one small integer key is nowhere near what's left. */
    char *json = heap_caps_malloc(json_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(ZONES_HTTP_TAG, "GET /api/zones: malloc(%u) failed for the response buffer", (unsigned)json_cap);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    size_t o = 0;
    int n;

#define APPEND(...)                                                                              \
    do {                                                                                          \
        n = snprintf(json + o, json_cap - o, __VA_ARGS__);                                   \
        if (n < 0 || (size_t)n >= json_cap - o) {                                             \
            goto truncated;                                                                            \
        }                                                                                          \
        o += (size_t)n;                                                                            \
    } while (0)

    /* Task 3 (2026-08-27+2): the safety thermocouple/relay's LIVE reading,
     * read-only -- computed BEFORE the APPEND below so its values are
     * ordinary args, same as every other field here. See
     * zone_safety_wiring_t's doc comment for why UNSET (tc_temp_valid
     * false) renders distinct from a real 0/false rather than being folded
     * into the same field. Task 2 (2026-08-27+2): ct_warn_mask, computed the
     * same way -- bit N-1 = zone N is currently commanded on and its live
     * current mismatches its Task 1 measured normal, a WARNING never a trip
     * (zones_ct_mapping_mismatch()'s doc comment); 0 for any zone whose
     * normal was never measured. */
    zone_safety_wiring_t safety_wiring;
    zones_get_safety_wiring(&safety_wiring);
    uint8_t ct_warn_mask = zones_ct_mapping_warn_mask();

    /* 2026-09-15 (Opus review item 3): read the Pico's LIVE tc_type back
     * through safety_cfg_store's mirror rather than serving this ESP's own
     * possibly-stale s_zones.cfg.safety_tc_type -- see
     * zones_get_safety_pico_tc_type()'s doc comment.
     *
     * 2026-09-15 (Opus re-review N5): this used to fall back to the ESP's
     * own possibly-stale s_zones.cfg.safety_tc_type whenever the Pico's
     * value had never been fetched yet -- exactly the stale-mirror problem
     * this getter exists to avoid, just moved one level up. A "never
     * fetched" tc_type is UNKNOWN, not "whatever this ESP happened to
     * cache" -- the page must be able to tell the two apart (same
     * "pico_known" convention safety_ceiling below already uses), so
     * live_pico_tc_type now starts at 0 (a real, valid tc_type value) ONLY
     * when live_pico_tc_type_known is also true; a page must not render
     * safety_tc_type at all when the known flag is false. */
    uint8_t live_pico_tc_type = 0;
    bool live_pico_tc_type_known = zones_get_safety_pico_tc_type(&live_pico_tc_type);

    /* Owner request 2026-09-10: "if i change the max temp in the web gui it
     * should change it in the pico too" -- surface the RELATIONSHIP, not
     * just the raise/lower outcome of the last save. `target_c` is what
     * this page's own zone maxima currently imply the Pico's ceiling
     * SHOULD be (safety_ceiling_policy.h's formula); `pico_known`/
     * `pico_current_c` is what the Pico's cache actually last confirmed --
     * the two can legitimately differ (e.g. right after a raise the Pico
     * refused because it is ARMED), and the page is expected to show that
     * difference rather than hide it. */
    float ceiling_zone_max[MAX31856_CHANNEL_COUNT];
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        ceiling_zone_max[zi] = (zi < s_zones.cfg.thermo_count) ? s_zones.cfg.zones[zi].max_temp_c : 0.0f;
    }
    float ceiling_target_c = safety_ceiling_policy_target_c(ceiling_zone_max, MAX31856_CHANNEL_COUNT);
    float ceiling_pico_current_c = 0.0f;
    bool ceiling_pico_known = safety_ceiling_sync_get_current_pico_ceiling(&ceiling_pico_current_c);

    /* docs/audits/zones_diag_endpoint_split_2026-09-14.md sec 2 (opus review,
     * defect 2): /api/zones and /api/zones_diag are two separate requests
     * with no shared snapshot, and autotune_engine.c's finalize_fit() writes
     * BOTH sides of the pair (model_k_dc/model_tau_s here, model_fit_temp_c/
     * coupling_tau/dead_time on the diag route) -- a finalize landing
     * between the two GETs can pair a NEW gain with an OLD fit operating
     * point, exactly the misattribution model_fit_temp_c exists to prevent.
     * zones_config_generation() already exists and is already bumped by
     * every setter (zones_config_accessors.c) for exactly this "did config
     * change under me" purpose -- profile_executor.c already consumes it.
     * It was on neither response; emitting it here (and on /api/zones_diag
     * below) lets a client that fetches both detect the pair does not
     * belong together, rather than silently merging an impossible view. */
    uint32_t config_generation = zones_config_generation();
    APPEND("{\"generation\":%u,"
           "\"thermo_count\":%u,\"relay_count\":%u,\"max_simultaneous_relays\":%u,"
           "\"continue_on_zone_trip\":%s,\"safety_tc_type\":%u,\"safety_tc_type_known\":%s,"
           "\"pc_link_abort_silence_ms\":%s,\"heater_window_ms_max\":%.0f,"
           "\"kiln_volume_l\":%.1f,"
           /* docs/ON_OFF_ZONE.md step 6: the resolved-default numbers
            * zones_config_get_hyst_c()/_min_on_s()/_min_off_s() substitute
            * for a stored 0, derived from the SAME ZONE_HYST_C_DEFAULT/
            * ZONE_MIN_ON_OFF_S_DEFAULT macros those getters use
            * (zones_config_json.h) -- emitted once, top-level, rather than
            * hand-typed as a literal in zones_page.html, so the page's
            * placeholder text can never drift from the firmware default the
            * requirement 6 sync rule warns about (see
            * tools/check_safety_trip_words_sync.ps1 for the model this
            * avoids needing a copy of). */
           "\"on_off_hyst_c_default\":%.3f,\"on_off_min_on_off_s_default\":%u,"
           /* 2026-08-27+1 (owner request: name relays that are NOT in any
            * zone): relay_zone_owned_mask lets the page tell, without its
            * own recompute, which of relay_names[] below it should render
            * editable -- bit N-1 set iff relay N is currently claimed by
            * SOME zone (zone_owned_relay_mask(), same rule
            * rules_task.c/rules_http.c already enforce server-side). The
            * page still recomputes this live client-side too, from its own
            * in-progress checkbox state -- see zones_page.html's
            * clientOwnedRelayMask() -- since an operator can retick a relay
            * checkbox after this GET without reloading; this field is what a
            * fresh load (or a consumer that isn't this page) sees.
            * relay_names is DENSE over KILN_IO_RELAY_COUNT, index r == bit r
            * (relay r+1 on the wire), always emitted regardless of
            * relay_count or ownership -- a name persists whether or not its
            * relay is in use today, same "always emit, let the page decide
            * what to show" convention as zone_cfg_t's model_k_dc/etc above. */
           "\"relay_zone_owned_mask\":%u,"
           "\"safety_wiring\":{\"link_up\":%s,\"tc_temp_valid\":%s,\"tc_temp_c\":%.1f,"
           "\"tc_fault\":%u,\"relay_energized\":%s,\"tc_is_separate_sensor\":%s},"
           "\"ct_warn_mask\":%u,"
           "\"safety_ceiling\":{\"target_c\":%.1f,\"pico_known\":%s,\"pico_current_c\":%.1f},"
           "\"relay_names\":[",
           (unsigned)config_generation,
           s_zones.cfg.thermo_count, (unsigned)KILN_IO_RELAY_COUNT, s_zones.cfg.max_simultaneous_relays,
           s_zones.cfg.continue_on_zone_trip ? "true" : "false", live_pico_tc_type,
           live_pico_tc_type_known ? "true" : "false",
           F32_EXACT(s_zones.cfg.pc_link_abort_silence_ms), (double)ZONE_HEATER_WINDOW_MS_USE_MAX,
           (double)s_zones.cfg.kiln_volume_dl / 10.0,
           (double)ZONE_HYST_C_DEFAULT, (unsigned)ZONE_MIN_ON_OFF_S_DEFAULT,
           zone_owned_relay_mask(&s_zones.cfg),
           safety_wiring.link_up ? "true" : "false", safety_wiring.tc_temp_valid ? "true" : "false",
           (double)safety_wiring.tc_temp_c, safety_wiring.tc_fault, safety_wiring.relay_energized ? "true" : "false",
           safety_wiring.tc_is_separate_sensor ? "true" : "false",
           ct_warn_mask, (double)ceiling_target_c, ceiling_pico_known ? "true" : "false",
           (double)ceiling_pico_current_c);

    for (uint8_t r = 0; r < KILN_IO_RELAY_COUNT; r++) {
        char rn_escaped[RELAY_NAME_MAX_LEN * 2 + 1];
        zones_json_escape(s_relay_names.cfg.names[r], rn_escaped, sizeof(rn_escaped));
        APPEND("%s\"%s\"", r == 0 ? "" : ",", rn_escaped);
    }
    /* docs/ZONE_GRAPHIC_PLAN.md stage 2: one SMALL INTEGER per relay, not a
     * string per relay, for the json_cap budget's sake -- "relay_types":
     * [0,0,0,0] costs 24 bytes at KILN_IO_RELAY_COUNT == 4 against the
     * measured max-width headroom (see this file's json_cap comment and
     * test_zones_get_handler_max_width_response_fits_json_cap()), where a
     * per-relay string would cost several times that. Dense over
     * KILN_IO_RELAY_COUNT and indexed exactly like relay_names above, so
     * index r is relay r+1 on the wire (relay<N>_type on the POST).
     * RELAY_DEVICE_TYPE_UNSET (0) is a real, reportable value -- the page's
     * kgDeviceType() renders it as the unknown glyph, which is the honest
     * answer for a relay nobody has classified, not an error. The accessor
     * carries the long _relay_device_type_ name deliberately:
     * zones_config_get_relay_type() already exists and means the zone's
     * SWITCHING HARDWARE (SSR/contactor/mercury). */
    APPEND("],\"relay_types\":[");
    for (uint8_t r = 0; r < KILN_IO_RELAY_COUNT; r++) {
        relay_device_type_t dt = RELAY_DEVICE_TYPE_UNSET;
        (void)zones_config_get_relay_device_type((uint8_t)(r + 1), &dt);
        APPEND("%s%u", r == 0 ? "" : ",", (unsigned)dt);
    }
    APPEND("],\"timing_profiles\":[");
    /* 2026-08-27 (ZONES_CFG_VERSION 8->9): exactly timing_profile_count
     * entries, never padded out to MAX31856_CHANNEL_COUNT -- the page derives
     * "how many profiles exist" from this array's length (the same way it
     * already derives "how many zones exist" from thermo_count, not from
     * zones[]'s fixed capacity), and a POST replays that same dense
     * 0..count-1 range back as tp0_name.. (see zones_post_handler()'s own
     * comment on that loop). */
    for (uint8_t p = 0; p < s_zones.cfg.timing_profile_count; p++) {
        const zone_timing_profile_t *tp = &s_zones.cfg.timing_profiles[p];
        char tp_name_escaped[TIMING_PROFILE_NAME_MAX_LEN * 2 + 1];
        zones_json_escape(tp->name, tp_name_escaped, sizeof(tp_name_escaped));
        APPEND(
            "%s{\"index\":%u,\"name\":\"%s\","
            "\"guard_progress_duty_min\":%s,\"guard_progress_window_s\":%s,"
            "\"guard_drift_hysteresis_c\":%s,\"guard_frozen_eps_c\":%s,"
            "\"guard_cross_zone_period_s\":%s,\"bangbang_hysteresis_c\":%s,"
            "\"cooling_limited_margin_c\":%s,\"cooling_limited_hold_s\":%s,"
            "\"ramp_lock_band_c\":%s}",
            p == 0 ? "" : ",", p, tp_name_escaped,
            F32_EXACT(tp->guard_progress_duty_min), F32_EXACT(tp->guard_progress_window_s),
            F32_EXACT(tp->guard_drift_hysteresis_c), F32_EXACT(tp->guard_frozen_eps_c),
            F32_EXACT(tp->guard_cross_zone_period_s), F32_EXACT(tp->bangbang_hysteresis_c),
            F32_EXACT(tp->cooling_limited_margin_c), F32_EXACT(tp->cooling_limited_hold_s),
            F32_EXACT(tp->ramp_lock_band_c));
    }
    APPEND("],\"zones\":[");
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        const zone_cfg_t *z = &s_zones.cfg.zones[i];
        char name_escaped[ZONE_NAME_MAX_LEN * 2 + 1];
        zones_json_escape(z->name, name_escaped, sizeof(name_escaped));
        /* Task 1 (2026-08-27+2): this zone's measured normal current, if
         * any -- read-only, never round-tripped through POST (it is
         * measured data, not an operator-entered field; see
         * zones_config_get_normal_current()'s doc comment). */
        float normal_a = 0.0f;
        bool normal_measured = false;
        zones_config_get_normal_current(i, &normal_a, &normal_measured);
        /* GAP 2, docs/audits/observability_gaps_closed_2026-09-14.md: whether
         * THIS zone's fuzzy layer can actually run, independent of whether it
         * is CONFIGURED to (fuzzy_strength_pct > 0). 233ded79 made a zone
         * with no identified plant model fall back to plain PID rather than
         * run fuzzy on invented bands (docs/audits/fuzzy_no_model_no_fuzzy_
         * 2026-09-14.md); until now an operator could only infer that by
         * noticing model_k_dc read 0 alongside a non-zero fuzzy_strength_pct.
         * This calls the EXACT SAME predicate profile_executor_pid_tick.c's
         * resolve_fuzzy_bands() uses at the control tick (pid_fuzzy_derive_
         * bands()'s own model_valid check).
         *
         * docs/audits/zones_diag_endpoint_split_2026-09-14.md sec 6 (opus
         * review): this used to read z->model_k_dc/model_tau_s DIRECTLY and
         * call pid_fuzzy_derive_bands() itself, which only agreed with the
         * tick because zone_model_at() is (still, as of this fix) a
         * passthrough that ignores its T_c argument (zones_config_
         * accessors.c). `5d3bc854` added that seam specifically so T_c
         * becomes load-bearing later (gain scheduling) -- the day it does, a
         * direct read here would silently start answering a different
         * question than the tick, an unexpressed contract between two
         * pieces of state (this repo's "reset one side of a pair" class).
         * Fixed by calling zone_model_at() itself, the SAME function
         * resolve_fuzzy_bands() calls, so the two call sites can never
         * disagree about the DEFINITION of "does this zone have a model" --
         * routing through one owning function makes the equivalence
         * structural, not true-for-now. NAN is passed for T_c: this call
         * site has no live actual_c available (that lives in profile_
         * executor's zone_runtime_t, another area's owned code, and is only
         * meaningful while a run is active anyway -- outside a run there is
         * no live tick for this HTTP field to match). zone_model_at()
         * ignores T_c today so NAN is inert now, but it is deliberately NOT
         * 0.0 or a fit temperature -- grepping `zone_model_at(i, NAN` finds
         * this exact call site the day T_c stops being ignored, at which
         * point it needs the zone's live temperature threaded in, not a
         * placeholder. Side effect: zone_model_at() -> zones_config_
         * get_model() returns false for zone_index >= thermo_count, so a
         * zone past thermo_count (this loop runs MAX31856_CHANNEL_COUNT
         * times) now reads false here exactly as the tick would, instead of
         * a stale non-zero model_k_dc reading true -- closes the smaller,
         * currently-inert divergence the same review section noted. Raw
         * fact, not a verdict: a
         * client combines it with fuzzy_strength_pct itself (this file's
         * house convention throughout -- emit raw values, let the client
         * interpret) to show "fuzzy configured but inactive: no identified
         * plant model" only when strength > 0 and this reads false.
         * Belongs on /api/zones, not /api/zones_diag: this is operator-
         * facing state that changes what the control loop is doing right
         * now (same footing as fuzzy_strength_pct itself), not a diagnostic
         * for engineering use, and /api/zones is where fuzzy_strength_pct
         * already lives. Always emitted, same always-emit reasoning as every
         * other field above -- an absent key and a "valid" client default
         * must never mean the same thing. */
        float ht_model_k_dc = 0.0f, ht_model_tau_s = 0.0f, ht_model_dead_time_s = 0.0f;
        bool fuzzy_model_valid = zone_model_at(i, NAN, &ht_model_k_dc, &ht_model_tau_s,
                                                &ht_model_dead_time_s) &&
                                  pid_fuzzy_derive_bands(ht_model_k_dc, ht_model_tau_s, NULL, NULL);
        APPEND(
            "%s{\"index\":%u,\"name\":\"%s\",\"relay_mask\":%u,\"thermo_mask\":%u,\"cal_offset_c\":%s,"
            "\"tc_sheath_tau_s\":%s,"
            "\"pid_kp\":%s,\"pid_ki\":%s,\"pid_kd\":%s,\"max_ramp_c_per_hr\":%s,"
            "\"sanity_rate_c_per_min\":%s,\"control_mode\":%u,\"max_temp_c\":%s,"
            "\"min_temp_c\":%s,\"heater_window_ms\":%s,\"heater_min_on_ms\":%s,"
            "\"heater_min_off_ms\":%s,"
            "\"guard_wrong_dir_window_s\":%s,\"guard_wrong_dir_rate_c_per_min\":%s,"
            "\"guard_off_settle_s\":%s,\"guard_runaway_rate_c_per_min\":%s,"
            "\"guard_runaway_margin_c\":%s,\"guard_drift_period_s\":%s,"
            "\"guard_sensor_fault_debounce_ticks\":%s,\"guard_frozen_window_s\":%s,"
            "\"cross_zone_max_delta_c\":%s,"
            /* Emitted for every zone whether or not a model exists -- an
             * absent key and a zero would mean the same thing to a client,
             * and always emitting keeps the page's read-back-and-repost
             * round-trip (see the POST side) from depending on which zones
             * happen to have been autotuned. %.9g on K (2026-09-28, small-
             * gain-Ki loss fix) because a small-gain zone's fit can land in
             * the fractional range and the feedforward divides by it --
             * %.4f used to round a tuned value like 0.000034 to 0.0000 on
             * every narrow GET-merge-POST writer that re-posts this field
             * (control_set_zone_limits/_type/_coupling); %.9g is lossless
             * for a float32 (see zones_config_export_canonical()'s own
             * "%.9g" precedent, test_zones_http.c). */
            "\"model_k_dc\":%s,\"model_tau_s\":%s,\"model_dead_time_s\":%s,"
            /* tc_type is CONFIG, not a live reading, so it deliberately does
             * NOT go anywhere near kc-live-value on the page -- see
             * zones_page.html's rendering of this field. */
            "\"tc_type\":%u,\"ct_mask\":%u,"
            /* 2026-08-27 (ZONES_CFG_VERSION 8->9): replaces the nine v8
             * override fields that used to be inline here -- see this zone's
             * chosen profile in the top-level timing_profiles array above.
             * Always emitted (even for a zone past thermo_count), same
             * round-trip reasoning as every other always-emitted field here:
             * the page reads this back and reposts it. */
            /* PID_EXPANSION_PLAN.md Phase 4 (2026-08-30): always emitted for
             * every zone, same "read-back-and-repost round-trip" reasoning as
             * model_k_dc/etc above -- a page that reads this back and posts
             * it straight through untouched must never see an absent key
             * mean something different from a zero. */
            "\"timing_profile\":%u,\"normal_current_measured\":%s,\"normal_current_a\":%.3f,"
            /* RELAY_LIFE_BUDGET.md (ZONES_CFG_VERSION 19->20):
             * always emitted, same read-back-and-repost round-trip reasoning
             * as every other always-emitted field above -- the page reads
             * this back and reposts it as z%u_relaytype (POST side:
             * zones_http_post_parse.c). */
            "\"relay_type\":%u,"
            "\"fuzzy_strength_pct\":%s,\"fuzzy_model_valid\":%s,",
            i == 0 ? "" : ",", i, name_escaped, z->relay_mask, z->thermo_mask, F32_EXACT(z->cal_offset_c),
            F32_EXACT(z->tc_sheath_tau_s),
            F32_EXACT(z->pid_kp), F32_EXACT(z->pid_ki), F32_EXACT(z->pid_kd), F32_EXACT(z->max_ramp_c_per_hr),
            F32_EXACT(z->sanity_rate_c_per_min), z->control_mode, F32_EXACT(z->max_temp_c),
            F32_EXACT(z->min_temp_c), F32_EXACT(z->heater_window_ms), F32_EXACT(z->heater_min_on_ms),
            F32_EXACT(z->heater_min_off_ms),
            F32_EXACT(z->guard_wrong_dir_window_s), F32_EXACT(z->guard_wrong_dir_rate_c_per_min),
            F32_EXACT(z->guard_off_settle_s), F32_EXACT(z->guard_runaway_rate_c_per_min),
            F32_EXACT(z->guard_runaway_margin_c), F32_EXACT(z->guard_drift_period_s),
            F32_EXACT(z->guard_sensor_fault_debounce_ticks), F32_EXACT(z->guard_frozen_window_s),
            F32_EXACT(z->cross_zone_max_delta_c), F32_EXACT(z->model_k_dc),
            F32_EXACT(z->model_tau_s), F32_EXACT(z->model_dead_time_s), z->tc_type, z->ct_mask,
            z->timing_profile, normal_measured ? "true" : "false", (double)normal_a,
            z->relay_type, F32_EXACT(z->fuzzy_strength_pct), fuzzy_model_valid ? "true" : "false");
        /* docs/ON_OFF_ZONE.md step 6 (ZONES_CFG_VERSION 22->23's
         * zone_type/failsafe_state/hyst_c/min_on_s/min_off_s, unused by any
         * consumer until this pass): always emitted, same always-emit/
         * read-back-and-repost reasoning as relay_type/fuzzy_strength_pct
         * above. Emits the RAW stored value for hyst_c/min_on_s/min_off_s
         * (including the legal 0 "not configured" sentinel), same
         * convention progress_band_c/ease_off_window_mult use -- the page
         * shows what is actually stored, and separately renders the
         * resolved default (2.0 C / 30 s) for an operator who has not yet
         * set one. */
        APPEND("\"zone_type\":%u,\"failsafe_state\":%s,\"hyst_c\":%s,"
               "\"min_on_s\":%u,\"min_off_s\":%u,",
               z->zone_type, z->failsafe_state ? "true" : "false", F32_EXACT(z->hyst_c),
               (unsigned)z->min_on_s, (unsigned)z->min_off_s);
        /* ZONES_CFG_VERSION 14->15 (PID_EXPANSION_PLAN.md 3.2 follow-up): the
         * coupling identification's own diagonal cell -- see zone_cfg_t::
         * coupling_diag_k_dc's own doc comment. Always emitted, same always-
         * emit/read-back-and-repost reasoning as fuzzy_strength_pct/
         * coupling_c%u above. %.9g (2026-09-28) matches model_k_dc's own
         * precision -- same unit, same small-gain-zone concern, same fix. */
        APPEND("\"coupling_diag_k_dc\":%s,", F32_EXACT(z->coupling_diag_k_dc));
        /* ZONES_CFG_VERSION 16->17 (PID_EXPANSION_PLAN.md sec 3.6d): the
         * terminal ease-off taper window multiplier, now per-zone -- was a
         * single top-level "ease_off_window_mult" key applied to every zone
         * (see zone_cfg_t::ease_off_window_mult's own comment for why one
         * number could not give z0 alone a wider window). z%u_easeoffmult on
         * the POST side (parse_zone_fields()) is the matching wire name.
         * Emits the RAW stored value (including the legal 0 sentinel), not
         * the resolved-to-2.0 value zones_config_get_ease_off_window_mult()
         * would answer with -- same "the page shows what is actually stored,
         * not the default it resolves to" convention pc_link_abort_
         * silence_ms's own 0 uses above. Always emitted, same always-emit/
         * read-back-and-repost reasoning as coupling_diag_k_dc/model_k_dc
         * above. */
        APPEND("\"ease_off_window_mult\":%s,", F32_EXACT(z->ease_off_window_mult));
        /* ZONES_CFG_VERSION 17->18 (PID_EXPANSION_PLAN.md sec 3.6d /
         * PER_ZONE_TARGET_DESIGN_STUDY.md option (b)): the per-zone
         * approach-rate cap -- z%u_approachratecap on the POST side
         * (parse_zone_fields()). Emits the RAW stored value (0 = uncapped,
         * the legal sentinel), same "the page shows what is actually
         * stored" convention ease_off_window_mult above uses -- there is no
         * resolved/default value to show instead for this field (see
         * zones_config_get_approach_rate_cap_c_per_hr()'s own comment for
         * why 0 is answered verbatim, not substituted). Always emitted, same
         * always-emit/read-back-and-repost reasoning as every field above. */
        APPEND("\"approach_rate_cap_c_per_hr\":%s,", F32_EXACT(z->approach_rate_cap_c_per_hr));
        /* ZONES_CFG_VERSION 18->19 (PID_EXPANSION_PLAN.md sec 3.6g): the
         * fuzzy-PID membership-band widths -- z%u_errorband/z%u_rateband on
         * the POST side (parse_zone_fields()). Emits the RAW stored value
         * (including the legal 0 sentinel), same "the page shows what is
         * actually stored, not the resolved default" convention ease_off_
         * window_mult above uses (0 means "use the firmware default", see
         * zones_config_get_error_band_c()'s own comment). Always emitted,
         * same always-emit/read-back-and-repost reasoning as every field
         * above. */
        APPEND("\"error_band_c\":%s,\"rate_band_c_per_s\":%s,",
               F32_EXACT(z->error_band_c), F32_EXACT(z->rate_band_c_per_s));
        /* ZONES_CFG_VERSION 21->22 (docs/audits/consumer_without_producer_
         * 2026-09-06.md finding 1): guard 1's arrival band --
         * z%u_progressband on the POST side (parse_zone_fields()). Emits
         * the RAW stored value (including the legal 0 sentinel), same
         * "page shows what is actually stored, not the resolved default"
         * convention error_band_c above uses (0 means "use the firmware
         * default", see zones_config_get_progress_band_c()'s own comment).
         * Always emitted, same always-emit/read-back-and-repost reasoning
         * as every field above. */
        APPEND("\"progress_band_c\":%s,", F32_EXACT(z->progress_band_c));
        /* 2026-08-30 (ZONES_CFG_VERSION 10->11): the coupling row, one
         * indexed key per cell (z%u_coupling_c%u is the matching POST-side
         * wire name -- see parse_zone_fields()) rather than a JSON array, so
         * the same key-per-value convention this whole object already uses
         * for every other field extends here too, and a diff between two
         * saved configs stays a per-key diff rather than needing array-aware
         * tooling. Always emitted for every cell including the diagonal
         * (always 0) -- same always-emit, read-back-and-repost reasoning as
         * model_k_dc/timing_profile above. %.9g (2026-09-28), same fix as
         * model_k_dc/coupling_diag_k_dc above. */
        for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
            APPEND("\"coupling_c%u\":%s,", j, F32_EXACT(z->coupling_coeff[j]));
        }
        /* ZONES_CFG_VERSION 11->12's coupling_tau_s[]/coupling_dead_time_s[]
         * MOVED to GET /api/zones_diag (docs/audits/
         * zones_diag_endpoint_split_2026-09-14.md, following the recommended
         * path in docs/audits/zones_json_headroom_plan_2026-09-14.md sec 3a)
         * -- consumer search found these six keys/zone rendered nowhere in
         * zones_page.html, and zones_http_client.py already treats them as
         * an opaque, never-reposted passthrough (_ZONE_COUPLING_TAU_DEAD_
         * TIME_CELL_RE), so the operator page needed no second fetch to keep
         * working. See zones_diag_get_handler() below for the real emission
         * (same [affected][stepped] orientation, same always-emit
         * convention, unchanged). */
        /* ZONES_CFG_VERSION 12->13: the tuning-quality record (set 1 -- see
         * zone_cfg_t::tuning_valid's own doc comment), read-only here (the
         * POST side never accepts these back -- see this endpoint's own
         * comment on normal_current_measured/normal_current_a above for the
         * identical "measured data, not an operator-entered field"
         * reasoning). Always emitted, tuning_valid included, so the page can
         * tell "measured" from "unknown" without a missing key meaning
         * something different from a present-but-invalid one -- same
         * always-emit convention as model_k_dc/etc. */
        APPEND("\"tuning_valid\":%s,\"tuning_method\":%u,\"tuning_rule\":%u,"
               "\"tuning_settled\":%s,\"tuning_extrapolation_converged\":%s,\"tuning_tau_consistent\":%s,"
               "\"tuning_baseline_c\":%.2f,\"tuning_step_ambient_c\":%.2f,"
               "\"tuning_raw_rise_c\":%.2f,\"tuning_rise_inf_c\":%.2f,\"tuning_seq\":%u,",
               z->tuning_valid ? "true" : "false", z->tuning_method, z->tuning_rule,
               z->tuning_settled ? "true" : "false", z->tuning_extrapolation_converged ? "true" : "false",
               z->tuning_tau_consistent ? "true" : "false",
               (double)z->tuning_baseline_c, (double)z->tuning_step_ambient_c,
               (double)z->tuning_raw_rise_c, (double)z->tuning_rise_inf_c, (unsigned)z->tuning_seq);
        /* ZONES_CFG_VERSION 23->24's model_fit_temp_c/model_fit_ambient_c --
         * the operating point the plant model in model_k_dc/model_tau_s/
         * model_dead_time_s was actually fitted at -- MOVED to GET
         * /api/zones_diag (docs/audits/zones_diag_endpoint_split_2026-09-14.md):
         * grepped as zero hits in zones_page.html, and mcp_server_control.py's
         * _describe_model_fields() (the only tool consumer) now fetches the
         * diag endpoint alongside GET /api/zones instead. See
         * zones_diag_get_handler() below for the real emission (same
         * -273.15 ZONE_MODEL_FIT_TEMP_UNKNOWN sentinel convention,
         * unchanged, still emitted verbatim). */
        /* ZONES_CFG_VERSION 25->26's autotune_baseline_k_dc -- the K_dc
         * adaptive_tune_refine_zone_locked() anchors its plausibility ratio
         * test and blend target to (zones_config_accessors.h's own comment
         * on this field). Accepted on POST only as a preserved passthrough
         * (zones_http_post_parse.c has no z%u_ key for it -- adaptive_tune.c
         * is its only writer), never emitted here until now
         * (docs/audits/zones_get_autotune_baseline_exposure_2026-09-13.md):
         * write-only from the API's perspective meant neither an operator
         * nor a tool could read back what the ratchet anchor currently
         * holds, so 36f88d62's "don't let a whole-page POST zero it" fix and
         * 97288659's anchor itself were both unverifiable from outside the
         * firmware. 0 means "no baseline recorded yet" (same sentinel
         * convention model_k_dc/autotune_baseline_k_dc's own doc comment
         * use) -- emitted RAW, verbatim, same "the page shows what is
         * actually stored, 0 is a real round-trippable answer, never
         * resolved into a substituted number" convention hyst_c/coil_power_w
         * above use. %.4f matches model_k_dc's own precision -- same unit,
         * same small-gain-zone concern. Always emitted, same always-emit
         * convention as model_k_dc/model_fit_temp_c above. */
        APPEND("\"autotune_baseline_k_dc\":%.4f,", (double)z->autotune_baseline_k_dc);
        /* ZONES_CFG_VERSION 27->28 (C1): provenance of model_k_dc (0 none, 1 isolated step, 2
         * effective/all-zones). Always emitted; read-back clients must not need to know it. */
        APPEND("\"model_source\":%u,", (unsigned)z->model_source);
        /* ZONES_CFG_VERSION 24->25's coil_power_w -- per-coil nameplate
         * wattage override, 0 meaning "not overridden, use an equal share
         * of the whole-kiln max_expected_power_w nameplate sum" (see that
         * field's own comment in zones_config_json.h). Emits the RAW stored
         * value, same "0 is a real, round-trippable answer, never resolved
         * server-side into a substituted number" convention hyst_c/min_on_s/
         * min_off_s above use, and the same reason: a page that reads this
         * back and reposts it untouched must see the operator's own choice,
         * not this endpoint's guess at what the sum implies. */
        APPEND("\"coil_power_w\":%s,", F32_EXACT(z->coil_power_w));
        /* docs/ARCHITECTURE_DECISIONS.md#zones-page-clean-up-info-disclosure-schema-v20-v21-chartjs (ZONES_CFG_VERSION 20->21): emits both
         * forms. "settings_source_groups" is the real, current per-group
         * data -- one key per SRC_GROUP_NAMES entry, current page's own
         * source of truth. "settings_source" is kept, set to the LIMITS
         * group's value, purely so an older cached tab / older non-browser
         * client reading this JSON does not see the key vanish outright;
         * it is never authoritative once any group differs from another. */
        APPEND("\"settings_source_groups\":{");
        for (uint8_t g = 0; g < SRC_GROUP_COUNT; g++) {
            APPEND("\"%s\":%u%s", SRC_GROUP_NAMES[g], z->settings_source[g], (g + 1 < SRC_GROUP_COUNT) ? "," : "");
        }
        APPEND("},\"settings_source\":%u}", z->settings_source[SRC_GROUP_LIMITS]);
    }
    /* Decision 70: per-zone suspect-thermocouple state, 0 none / 1 warn (never blocks) / 2 blocks the next start. */
    APPEND("],\"tc_suspect\":[%u,%u,%u]}", (unsigned)tc_suspect_get(0), (unsigned)tc_suspect_get(1), (unsigned)tc_suspect_get(2));

#undef APPEND

    httpd_resp_set_type(req, "application/json");
    {
        esp_err_t ret = httpd_resp_send(req, json, o);
        free(json);
        return ret;
    }

    /* Reached only if `json` is too small for the config it holds. The old
     * behaviour was to send what had been written so far, which is a truncated
     * JSON document: the page's fetch throws on it, and the operator sees a
     * settings page stuck on "Loading" with no idea their zone config is fine
     * and only the response was too big. A 500 with a valid body at least says
     * what happened. Sizing `json` is the actual fix; this is the guard that
     * makes an undersized buffer visible instead of silent. */
truncated:
    ESP_LOGE(ZONES_HTTP_TAG, "GET /api/zones did not fit in %u bytes -- raise the buffer", (unsigned)json_cap);
    httpd_resp_set_status(req, "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json");
    {
        esp_err_t ret = httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"zone config did not fit in the response "
                                  "buffer -- this is a firmware sizing bug, not a bad configuration\"}");
        free(json);
        return ret;
    }
}

/* GET /api/zones_diag (docs/audits/zones_diag_endpoint_split_2026-09-14.md,
 * implementing docs/audits/zones_json_headroom_plan_2026-09-14.md sec 3a):
 * the read-only, tool/diagnostics-oriented per-zone fields that
 * zones_get_handler() above used to always emit -- coupling_tau_c%u/
 * coupling_dead_time_c%u and model_fit_temp_c/model_fit_ambient_c -- split
 * into their own route once a consumer search (zones_page.html, grepped
 * directly: zero hits for any of these six keys/zone) confirmed the
 * operator-facing page never rendered them, only tools did
 * (zones_http_client.py's opaque coupling_tau/dead_time passthrough,
 * mcp_server_control.py's _describe_model_fields()). NOT split: tuning_*
 * (11 keys/zone, the single biggest group by far) -- re-verifying the plan's
 * own consumer claim found zones_page.html's renderTuningQuality()
 * (data.zones from the SAME /api/zones fetch, no second request) actually
 * renders every one of those 11 fields in a live table, so moving them
 * would have broken the operator page or forced it into a second fetch on
 * page load; the plan's "tuning_* is diagnostics-only" premise was wrong,
 * caught by this task's own re-verification step rather than trusted from
 * the doc. autotune_baseline_k_dc was left in place too -- not on the
 * task's given move list, and moving it was not asked for here.
 *
 * Same buffer-sizing discipline as zones_get_handler(): a HEAP buffer (not
 * an httpd-worker-stack local), sized against
 * test_zones_diag_get_handler_max_width_response_fits_json_cap()
 * (test_zones_http.c) rather than hand-estimated, same reasoning as that
 * test's zones_get_handler sibling. This is a NEW, small buffer -- not an
 * enlargement of the existing 7360-byte json_cap in zones_get_handler(),
 * which stays untouched and must still never simply be grown (see that
 * function's own json_cap comment for the two-panics/httpd-worker-stack
 * history behind that rule). */
esp_err_t zones_diag_get_handler(httpd_req_t *req)
{
    const size_t json_cap = 2048; /* C3 (loss model, 6 keys/zone) widened 1024 -> 2048; measured worst case (MAX31856_CHANNEL_COUNT=3
                      * zones, every coupling_tau_c%u/coupling_dead_time_c%u/
                      * model_fit_temp_c/model_fit_ambient_c pinned at its
                      * documented MAX bound) is confirmed by
                      * test_zones_diag_get_handler_max_width_response_fits_
                      * json_cap() (test_zones_http.c) -- see that test's own
                      * printed headroom rather than trusting this comment's
                      * arithmetic to stay in sync by hand. */
    char *json = heap_caps_malloc(json_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(ZONES_HTTP_TAG, "GET /api/zones_diag: malloc(%u) failed for the response buffer",
                 (unsigned)json_cap);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    size_t o = 0;
    int n;

#define APPEND(...)                                                                              \
    do {                                                                                          \
        n = snprintf(json + o, json_cap - o, __VA_ARGS__);                                   \
        if (n < 0 || (size_t)n >= json_cap - o) {                                             \
            goto truncated;                                                                            \
        }                                                                                          \
        o += (size_t)n;                                                                            \
    } while (0)

    /* Dense over MAX31856_CHANNEL_COUNT, same "always emit, index-keyed"
     * convention zones_get_handler() uses for its own "zones" array --
     * "index" lets a consumer that only fetched this endpoint (no merge
     * against GET /api/zones) still line the two arrays up by zone number. */
    /* "generation": same zones_config_generation() value /api/zones now also
     * emits (see that handler's own comment) -- lets a client that fetches
     * both endpoints detect a config write landed between the two requests
     * instead of silently merging a gain from one generation with an
     * operating point from another. */
    APPEND("{\"generation\":%u,\"zones\":[", (unsigned)zones_config_generation());
    for (uint8_t i = 0; i < MAX31856_CHANNEL_COUNT; i++) {
        const zone_cfg_t *z = &s_zones.cfg.zones[i];
        APPEND("%s{\"index\":%u,", i == 0 ? "" : ",", i);
        /* coupling_tau_c%u/coupling_dead_time_c%u: identical orientation,
         * precision and always-emit-every-cell-including-the-diagonal
         * convention as zones_get_handler()'s own former copy of this loop
         * (see that function's comment on the field it left behind). */
        for (uint8_t j = 0; j < MAX31856_CHANNEL_COUNT; j++) {
            APPEND("\"coupling_tau_c%u\":%.1f,\"coupling_dead_time_c%u\":%.1f,", j,
                   (double)z->coupling_tau_s[j], j, (double)z->coupling_dead_time_s[j]);
        }
        /* model_fit_temp_c/model_fit_ambient_c: -273.15 (ZONE_MODEL_FIT_
         * TEMP_UNKNOWN) still means "no operating point recorded", emitted
         * verbatim, same sentinel convention as before the move. */
        APPEND("\"model_fit_temp_c\":%.2f,\"model_fit_ambient_c\":%.2f,",
               (double)z->model_fit_temp_c, (double)z->model_fit_ambient_c);
        /* ZONES_CFG_VERSION 28->29 (C3): the two-term loss model, read-only like the fit context above (no POST
         * key; the whole-page POST carries it over). loss_source 0 = none, with every parameter 0. %.9g: a float
         * round-trips. Lives here, not on /api/zones, so the zones page response keeps its headroom. */
        APPEND("\"loss_source\":%u,\"loss_alpha\":%.9g,\"loss_beta\":%.9g,\"loss_t_amb_c\":%.9g,"
               "\"loss_t_lo_c\":%.9g,\"loss_t_hi_c\":%.9g}",
               (unsigned)z->loss_source, (double)z->loss_alpha, (double)z->loss_beta, (double)z->loss_t_amb_c,
               (double)z->loss_t_lo_c, (double)z->loss_t_hi_c);
    }
    APPEND("]}");

#undef APPEND

    httpd_resp_set_type(req, "application/json");
    {
        esp_err_t ret = httpd_resp_send(req, json, o);
        free(json);
        return ret;
    }

truncated:
    ESP_LOGE(ZONES_HTTP_TAG, "GET /api/zones_diag did not fit in %u bytes -- raise the buffer",
             (unsigned)json_cap);
    httpd_resp_set_status(req, "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json");
    {
        esp_err_t ret = httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"zone diagnostics config did not fit in "
                                  "the response buffer -- this is a firmware sizing bug\"}");
        free(json);
        return ret;
    }
}
