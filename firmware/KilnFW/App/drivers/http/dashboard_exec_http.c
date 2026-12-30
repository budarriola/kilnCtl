/* Profile executor family -- moved out of dashboard_http.c 2026-09-04
 * (ROADMAP.md M15, the 1500-line rule): GET /api/profile_exec,
 * /api/profile_plan, /api/control, /api/firing_history, /api/history.csv;
 * POST /api/profile_exec/{start,stop,pause,resume,ack_last_run}, POST
 * /api/safety/clear_trip. See dashboard_http_internal.h for the shared
 * s_dash/DASH_TAG seam. dashboard_plan_exec_fields() stays public API
 * (declared in dashboard_http.h) and is unchanged by this split. */

#include "persist_scratch.h" // persist_scratch_alloc(): PSRAM-first scratch (IRAMGATE)
#include "dashboard_http_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#include "autotune_engine.h"
#include "cone_table.h"
#include "boot_guard.h"
#include "danger_mode.h"
#include "dashboard_json.h"
#include "http_form.h"
#include "kiln_io_owner.h"
#include "ota_http.h"
#include "profile_executor.h"
#include "profile_feasibility.h"
#include "profile_plan_remaining.h"
#include "profiles_http.h"
#include "readiness_gate.h"
#include "esp_attr.h" /* EXT_RAM_BSS_ATTR */
#include "relay_authority.h"
#include "run_state.h"
#include "run_kinds.h" /* RUNK_JSON_MAX: COOLING M1 */
#include "safety_trip_words.h"
#include "sim_backend.h"
#include "system_mode_gate.h"
#include "unit_pref.h"
#include "watchdog_cfg.h"
#include "witness_run_store.h" /* WP10: tc_runs in the firing history */

/* ---- Profile executor (TODO.md section 6) --------------------------------- */

static const char *exec_state_name(profile_exec_state_t s)
{
    switch (s) {
    case PROFILE_EXEC_IDLE: return "idle";
    case PROFILE_EXEC_RUNNING: return "running";
    case PROFILE_EXEC_PAUSED: return "paused";
    case PROFILE_EXEC_DONE: return "done";
    case PROFILE_EXEC_FAULTED: return "faulted";
    default: return "unknown";
    }
}

/* ---- Planned-curve duration model -----------------------------------------
 *
 * Backs /api/profile_exec's total_planned_s/elapsed_s/remaining_s/
 * remaining_is_estimate and GET /api/profile_plan's polyline -- the actual
 * math and its one honesty rule (a zero/negative ramp_c_per_hr segment has
 * an UNKNOWN duration, not a zero one) live in
 * profile_feasibility_plan_curve() (profile_feasibility.h/.c), where they
 * are host-tested; this file only decides WHICH start_c to hand it and
 * shapes the JSON. */
#define PLAN_MAX_POINTS (PROFILE_MAX_SEGMENTS * 2 + 1)

/* start_c fallback for an idle/preview /api/profile_plan call (the profile
 * named isn't the one actually running, so there is no real starting
 * temperature to know yet) -- matches profile_feasibility.c's
 * FEASIBILITY_AMBIENT_C and profile_executor.c's FALLBACK_AMBIENT_C. Kept as
 * its own constant here (not a shared #include) for the same reason those
 * two don't share one: each caller asks a different question, at a
 * different time, and 20 C is coincidentally the right idle-room answer to
 * all of them, not a value one owns and the others borrow. */
#define PROFILE_PLAN_PREVIEW_AMBIENT_C 20.0f

/* Fills in the four exec-status timing fields from a status snapshot. IDLE reports elapsed 0 and everything else
 * unknown/absent -- there is no run to time.
 *
 * RUNNING/PAUSED (PLAN-LEFT, 2026-12-25): remaining is the plan still to come from the PRESENT commanded setpoint
 * (profile_plan_remaining_ex, the same calculation the LCD graph and the web graph's plan_ahead use), never the full plan
 * minus the elapsed time, which drifts after a ramp-lock wait, a pause, a power-loss resume, a finish-short or a changed
 * segment. total_planned_s is elapsed + remaining, so bar, "left" text and finish time agree. A wait on a condition (ramp
 * lock, zones not yet at temperature) is not predicted: the figure simply does not shrink while it waits. remaining is
 * UNKNOWN (null) when a segment STILL AHEAD has no determinable time (zero ramp rate, open-ended dwell); one already
 * finished does not matter. It is always flagged an estimate (ramp lock can overrun it).
 * DONE: remaining 0 exactly, total = elapsed (the run is over; the bar must not fall back to a stale plan total).
 * FAULTED: remaining unknown (nothing follows the schedule any more); total stays the full plan so the bar keeps the
 * place where the run stopped.
 * An all-zones autotune hands the executor open-ended dwells: the engine's own estimate is the only honest remaining time.
 *
 * Exported (2026-08-30, TODO.md 10.1a shared-backend rule) so ui_page_home.c's LCD progress bar reads the exact same numbers
 * /api/profile_exec reports on the web dashboard. Declared in dashboard_http.h. */
void dashboard_plan_exec_fields(const profile_exec_status_t *st, int64_t *out_total_planned_s,
                                uint32_t *out_elapsed_s, int64_t *out_remaining_s, bool *out_remaining_is_estimate)
{
    *out_elapsed_s = 0;
    *out_total_planned_s = -1;
    *out_remaining_s = -1;
    *out_remaining_is_estimate = false;

    if (st->state == PROFILE_EXEC_IDLE) {
        return;
    }

    *out_elapsed_s = st->total_elapsed_s;
    const bool live = (st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED);
    float left_s = 0.0f;
    bool known = false;
    if (live && st->segment_count > 0 && isfinite(st->target_c)) {
        float sr = 0.0f, sp = NAN, sd = NAN; /* G4SAG-R1 M6: while a deferral lasts, the measured climb from the reading to the peak (profile_plan_remaining_slow) */
        if (!profile_executor_get_defer_estimate(&sr, &sp, &sd)) sr = 0.0f;
        (void)profile_plan_remaining_slow(st->segments, st->segment_count, st->segment_index, st->dwelling,
                                          st->target_c, (float)st->dwell_remaining_s, NULL, 0, &left_s, &known, st->resume_climb_rate_c_per_hr, sr, sp, sd);
    }
    if (live && !known && st->profile_id == PROFILE_EXEC_AT_PROFILE_ID) {
        float est = autotune_engine_get_est_remaining_s();
        if (est >= 0.0f) {
            *out_remaining_s = (int64_t)(est + 0.5f);
            *out_total_planned_s = (int64_t)st->total_elapsed_s + *out_remaining_s;
            *out_remaining_is_estimate = true;
            return;
        }
    }

    switch (st->state) {
    case PROFILE_EXEC_DONE:
        *out_total_planned_s = (int64_t)st->total_elapsed_s;
        *out_remaining_s = 0;
        break;
    case PROFILE_EXEC_FAULTED:
        *out_total_planned_s = profile_feasibility_plan_curve(st->segments, st->segment_count, st->run_start_c,
                                                              NULL, 0, NULL);
        break;
    case PROFILE_EXEC_RUNNING:
    case PROFILE_EXEC_PAUSED:
    default:
        if (known) {
            *out_remaining_s = (int64_t)(left_s + 0.5f);
            *out_total_planned_s = (int64_t)st->total_elapsed_s + *out_remaining_s;
            *out_remaining_is_estimate = true;
        }
        break;
    }
}

void dashboard_plan_exec_fields_bar(const profile_exec_status_t *st, int64_t *out_total_planned_s,
                                    uint32_t *out_elapsed_s, int64_t *out_remaining_s, bool *out_remaining_is_estimate)
{
    dashboard_plan_exec_fields(st, out_total_planned_s, out_elapsed_s, out_remaining_s, out_remaining_is_estimate);
    if (st->profile_id != PROFILE_EXEC_AT_PROFILE_ID || *out_remaining_s < 0) return;
    uint32_t hold_max = 0u, need = 0u;
    autotune_engine_get_hold_times_s(&hold_max, &need);
    if (hold_max == 0u) return;
    const int64_t cap_left = *out_elapsed_s < 57600u ? 57600 - (int64_t)*out_elapsed_s : 0; /* the 16 h run cap */
    int64_t late = (int64_t)hold_max + (int64_t)need;
    if (late > cap_left) late = cap_left;
    /* One figure on the bar: the latest end of the hold plus the testing, clamped to the cap. The engine's own figure is the EARLIEST end; it is never shown above the latest one
     * (the dashboard sentence and the Zones page line cap their lower figure the same way), so the bar takes the latest end whether the earliest is below or above it. */
    *out_remaining_s = late;
    *out_total_planned_s = (int64_t)*out_elapsed_s + late;
}

/* append_witness_json()'s cone label lookup (cone_table index -> label); NULL for an index out of range. */
static const char *witness_cone_label(int idx)
{
    const cone_table_entry_t *e = (idx >= 0 && idx < cone_table_count()) ? cone_table_get(idx) : NULL;
    return e ? e->cone_label : NULL;
}

esp_err_t profile_exec_status_get_handler(httpd_req_t *req)
{
    profile_exec_status_t *st = persist_scratch_alloc(sizeof(*st));
    if (st == NULL) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory\"}");
    }
    profile_executor_get_status(st);
    if (st->profile_id == PROFILE_EXEC_AT_PROFILE_ID && st->state == PROFILE_EXEC_RUNNING) st->at_warmup_hold = autotune_engine_get_warmup_hold() ? 1u : 0u; /* ATCANDLE-L5: public, the left time is an upper bound */

    int64_t total_planned_s, remaining_s;
    uint32_t elapsed_s;
    bool remaining_is_estimate;
    dashboard_plan_exec_fields(st, &total_planned_s, &elapsed_s, &remaining_s, &remaining_is_estimate);
    char total_planned_buf[24], remaining_buf[24];
    if (total_planned_s < 0) {
        snprintf(total_planned_buf, sizeof(total_planned_buf), "null");
    } else {
        snprintf(total_planned_buf, sizeof(total_planned_buf), "%lld", (long long)total_planned_s);
    }
    if (remaining_s < 0) {
        snprintf(remaining_buf, sizeof(remaining_buf), "null");
    } else {
        snprintf(remaining_buf, sizeof(remaining_buf), "%lld", (long long)remaining_s);
    }

    /* Sized against the real worst case rather than an estimate (Opus
     * review round 3, blocker 1's own re-audit: the PRIOR "320, not 224"
     * pass here computed 320 from ~130 bytes of fixed keys + a 190-byte
     * fully-escaped fault_reason, but that arithmetic undercounted its own
     * fixed-keys estimate -- the real fixed-key total (heat_blocked/
     * heat_blocked_sources included) plus a 190-byte escaped fault_reason
     * is 401B, already over the 320 it shipped at, before this fix's own
     * three new fields (ff_hold_used_matrix/ff_hold_infeasible/
     * ff_membership_change_count, another ~95B) pushed it to 496B worst
     * case. 512 leaves real headroom. PID_EXPANSION_PLAN.md sec 7.2 added
     * two more (ramp_stretch_segment_s/ramp_stretch_total_s, 2x "%.2f" up
     * to 8B each = 16B of values + ~55B of keys = ~71B more), 567B worst
     * case now -- still real headroom against the 960-byte fixed part
     * below. The 960-byte fixed part covers the
     * run-level line (its own escaped reason, plus the four duration-model
     * fields added for the profile-plan contract -- at most ~48 bytes more)
     * plus the "last_run" object at ITS worst case. The httpd task runs on
     * an 8192-byte stack (wifi_provision_http.c) -- but httpd_worker was
     * measured at 64 bytes free of 8192 (0.8% headroom) after a live
     * 30-minute profile run with this buffer ON the stack, right next to
     * every other handler's own locals sharing that same task/stack across
     * calls (autotune_matrix_get_handler's ~1.2KB, zones_get_handler's
     * ~5.6KB, etc. -- see this file's own history for the running audit).
     * HEAP now, not stack, same fix and same reasoning as GET /api/status's
     * json above: freed on every return path, diagnosable 500 on malloc
     * failure instead of a near-miss stack overflow that would corrupt
     * memory on a board that commands kiln heaters. See
     * test_dashboard_json.c's own worst-case render for both this and
     * /api/control's buffer, so the next field added to either JSON shape
     * gets caught here instead of shipping silently truncated again.
     *
     * PID_EXPANSION_PLAN.md sec 7.3, DEFECT 4 fix: added one more run-level
     * field to the fixed part above, "ramp_dwell_credit_applied_s" -- the
     * one number saying how many seconds THIS run's dwell(s) were shortened
     * by ramp-assist dwell credit (s_exec_state_t.dwell_credit_applied_s,
     * profile_executor_internal.h; mirrored onto profile_exec_status_t.
     * ramp_dwell_credit_applied_s at profile_executor_status.c:257, which
     * this handler was reading into `st` but never serializing -- Opus
     * review of commit 5312e14, "the commit message claims it is reported
     * run-wide on /api/profile_exec; it is not"). Key+punctuation
     * (`"ramp_dwell_credit_applied_s":` then a trailing comma) is 32B
     * (28-char key + 2 quotes + colon + comma); value is "%.2f" at up to 8B
     * ("-1234.56", same worst-case width convention as every other float in
     * this format string) = 40B more, bringing the fixed part's worst case
     * to 567+40 = 607B, plus the "last_run" object at ITS worst case, per the
     * paragraph above.
     *
     * docs/audits/profile_executor_panic_2026-09-24.md: added two more run-
     * level fields, "mode_state_fault_latched" (bool, ~35B worst case) and
     * "mode_state_violation_count" (uint32, ~45B worst case at
     * "4294967295") -- ~80B more, 687B worst case now, still real headroom
     * against this 960-byte fixed allowance.
     *
     * 2026-09-25 (HP-02 latch leak): added "zone_blocked_mask" (uint8 as
     * %u, ~23B worst case: 17-char key + quotes/colon/comma + "255") --
     * relay_authority's own latched per-zone block mask, read-only, so a
     * stale latch (relay_authority.h's relay_authority_zone_latched_
     * blocked() doc comment) is observable from this route without needing
     * a new one (route count already 163/170). Not the first place this
     * value is reported -- dashboard_status_http.c:654 already serializes
     * the same value under the same key on GET /api/status; this is a
     * convenience copy for a caller already polling profile_exec. ~710B
     * worst case now, still real headroom. */
    char *json = heap_caps_malloc(DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/profile_exec: malloc(%u) failed for the response buffer",
                 (unsigned)DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        free(st);
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    profile_exec_weak_release_t wrs;
    profile_executor_get_weak_release(&wrs);
    if (st->state == PROFILE_EXEC_IDLE && !autotune_engine_is_active_unlocked() && !autotune_engine_allzones_active_unlocked()) /* the autotune relay phase runs with the executor idle */
        wrs.boot_fs = run_state_boot_finish_short(&wrs.boot_reason, &wrs.boot_mask) ? 1u : 0u; /* FSNOTICE-REBOOT: the last run's finished-short flag from the run-state record, until the next run starts */
    run_state_record_t *lr_buf = persist_scratch_alloc(sizeof(*lr_buf)); /* off the httpd task stack (116 B) */
    run_state_record_t *lr_rec = lr_buf;
    const bool lr_present = lr_buf != NULL && run_state_get_boot_record(lr_buf);
    uint8_t tm = 0, tw = 0, tz = 0; /* WP7b (WP5b hand-off): the peak trims the run start dropped (mask, profile_trim_verdict_t why, first zone) */
    (void)profile_executor_get_trim_drop(&tm, &tw, &tz);
    /* PLAN-LEFT: plan_ahead text and its point scratch, one off-stack block (the httpd stack has no room for the 200 B array). */
    char *pa_block = persist_scratch_alloc(sizeof(profile_plan_point_t) * (PROFILE_MAX_SEGMENTS * 2 + 1) + DASHBOARD_JSON_PLAN_AHEAD_MAX + RUNK_JSON_MAX);
    char *pa_text = NULL;
    if (pa_block != NULL) {
        pa_text = pa_block + sizeof(profile_plan_point_t) * (PROFILE_MAX_SEGMENTS * 2 + 1);
        (void)dashboard_json_render_plan_ahead(st, (profile_plan_point_t *)pa_block, PROFILE_MAX_SEGMENTS * 2 + 1, pa_text,
                                               DASHBOARD_JSON_PLAN_AHEAD_MAX);
    }
    char *runs_text = pa_block != NULL ? pa_block + sizeof(profile_plan_point_t) * (PROFILE_MAX_SEGMENTS * 2 + 1) + DASHBOARD_JSON_PLAN_AHEAD_MAX : NULL;
    if (runs_text != NULL && profile_executor_get_run_kinds_json(runs_text, RUNK_JSON_MAX) == 0u) runs_text = NULL; /* COOLING M1: what the firing did */
    const float at_test_c = st->profile_id == PROFILE_EXEC_AT_PROFILE_ID ? autotune_engine_get_test_c() : NAN; /* COOLING M3 */
    uint32_t at_hold_max = 0u, at_relay_need = 0u;   /* ATDWELL-A: public, so the logged-out dashboard shows the same hold sentence */
    if (st->profile_id == PROFILE_EXEC_AT_PROFILE_ID) autotune_engine_get_hold_times_s(&at_hold_max, &at_relay_need);
    size_t o = dashboard_json_format_exec_status(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, st, exec_state_name(st->state),
                                                 total_planned_buf, elapsed_s, remaining_buf, remaining_is_estimate, pa_text, &wrs,
                                                 lr_present ? lr_rec : NULL,
                                                 lr_present && run_state_boot_record_interrupted(),
                                                 lr_present ? run_state_phase_name((run_state_phase_t)lr_rec->phase) : NULL,
                                                 tm, tw, tz, witness_cone_label,
                                                 autotune_engine_allzones_active_unlocked(), at_hold_max, at_relay_need, runs_text, at_test_c);

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json, o);
    free(json);
    free(pa_block);
    free(lr_buf);
    free(st);
    return ret;
}

/* GET /api/profile_plan?id=<profile_id> -- the PLANNED curve as a polyline
 * ready to draw: one {"t","c"} point per ramp start/end and dwell
 * start/end (see plan_curve() above), CELSIUS always -- the web/LCD front
 * ends already own converting for unit_pref, this endpoint has no display
 * concerns.
 *
 * Starting temperature: if `id` names the profile the executor is actually
 * RUNNING/PAUSED/DONE/FAULTED on right now, this uses that run's captured
 * run_start_c -- the real reading segment 0's ramp started from -- so the
 * curve lines up with the live /api/profile_exec numbers for that firing.
 * Otherwise (idle preview, or a different profile than whatever is
 * running) there is no real starting temperature to know yet, so this
 * falls back to PROFILE_PLAN_PREVIEW_AMBIENT_C, same as
 * profile_feasibility.c's edit-time check -- see that module's doc comment
 * for why a constant beats a live cold-junction read here (a colour/curve
 * that shifts under a user who made no edit is worse than one a few degrees
 * stale). */
esp_err_t profile_plan_get_handler(httpd_req_t *req)
{
    char query[32];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "id missing");
        return ESP_OK;
    }
    char id_str[8];
    if (httpd_query_key_value(query, "id", id_str, sizeof(id_str)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "id missing");
        return ESP_OK;
    }
    char *end = NULL;
    long id = strtol(id_str, &end, 10);
    if (end == id_str || id < 0 || id > 255) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no such profile");
        return ESP_OK;
    }

    profile_t p;
    if (!profiles_http_get((uint8_t)id, &p)) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no such profile");
        return ESP_OK;
    }

    profile_exec_status_t *st = persist_scratch_alloc(sizeof(*st));
    if (st == NULL) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory\"}");
    }
    profile_executor_get_status(st);
    float start_c = PROFILE_PLAN_PREVIEW_AMBIENT_C;
    if (st->state != PROFILE_EXEC_IDLE && st->profile_id == (uint8_t)id) {
        start_c = st->run_start_c;
    }

    profile_plan_point_t points[PLAN_MAX_POINTS];
    size_t point_count = 0;
    int64_t total_s = profile_feasibility_plan_curve(p.segments, p.segment_count, start_c, points,
                                                     PLAN_MAX_POINTS, &point_count);

    char name_escaped[sizeof(p.name) * 2 + 1];
    json_escape(p.name, name_escaped, sizeof(name_escaped));

    /* Fixed part plus up to PLAN_MAX_POINTS (25 for PROFILE_MAX_SEGMENTS ==
     * 12) points at ~40 bytes each worst case ("{"t":123456.00,"c":-999.99},").
     * HEAP, not stack: this handler runs on the same httpd_worker task as
     * /api/profile_exec and /api/control (dashboard_http.c's own audit,
     * 64 bytes free of 8192 measured live) -- every large transient buffer
     * on this task's request path adds to the same high-water mark, so a
     * "comfortably inside 8192" argument made handler-by-handler was the
     * bug, not a fix. Freed on every return path. */
    const size_t json_cap = 192 + PLAN_MAX_POINTS * 48;
    char *json = heap_caps_malloc(json_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/profile_plan: malloc(%u) failed for the response buffer",
                 (unsigned)json_cap);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        free(st);
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    size_t o = 0;
    int n = snprintf(json, json_cap, "{\"profile_id\":%ld,\"name\":\"%s\",\"total_planned_s\":", id,
                     name_escaped);
    o = (n < 0 || (size_t)n >= json_cap) ? json_cap - 1 : (size_t)n;
    if (total_s < 0) {
        n = snprintf(json + o, json_cap - o, "null,\"points\":[");
    } else {
        n = snprintf(json + o, json_cap - o, "%lld,\"points\":[", (long long)total_s);
    }
    if (n > 0 && (size_t)n < json_cap - o) o += (size_t)n;
    for (size_t i = 0; i < point_count; i++) {
        n = snprintf(json + o, json_cap - o, "%s{\"t\":%.0f,\"c\":%.2f}", i == 0 ? "" : ",",
                    (double)points[i].t, (double)points[i].c);
        if (n < 0 || (size_t)n >= json_cap - o) break;
        o += (size_t)n;
    }
    if (o + 2 < json_cap) {
        json[o++] = ']';
        json[o++] = '}';
    }
    json[o < json_cap ? o : json_cap - 1] = '\0';

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json, o);
    free(json);
    free(st);
    return ret;
}

/* TODO.md 6A.9: "a live control-status endpoint... mode, setpoint, actual,
 * duty, PID term breakdown... guard state, and the reason for any ramp-lock
 * hold." Backed by the same profile_executor_get_status() as
 * /api/profile_exec; this is a separate endpoint (not just more fields on
 * that one) because 6A.9 asks for one and a tuning UI wants a stable,
 * control-focused shape independent of the exec-lifecycle one. One entry
 * per active zone now that TODO.md 6A.5 made concurrent multi-zone
 * execution real -- ramp_lock_held/ramp_lock_lagging_mask are shared
 * (there's one ramp per run, TODO.md 6A.5(d)), the rest is per zone. */
esp_err_t control_status_get_handler(httpd_req_t *req)
{
    profile_exec_status_t *st = persist_scratch_alloc(sizeof(*st));
    if (st == NULL) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory\"}");
    }
    profile_executor_get_status(st);

    /* Sized against the real worst case, not the previous estimate (Opus
     * review: 224/zone was already wrong before ff_hold_used_matrix/
     * ff_hold_infeasible existed -- the control_fields=true zone object was
     * 259B worst-case against a 224B budget, so append_zone_status_json()'s
     * own truncation guard (`if (n<0 || n>=cap-o) return o;`) was already
     * silently bailing on a 3-zone firing and this handler's caller still
     * appended the closing `}` on top of that partial buffer -- an
     * unterminated `"zones":[{...},{...` followed by `}`, invalid JSON,
     * with no error anywhere. Adding ff_hold_used_matrix/ff_hold_infeasible
     * made it 313B/zone (worst case, every field at its widest: 255 for an
     * ID/mask byte, -1234.56 for a plausible-worst actual_c, 4294967295 for
     * the sources mask) and pushed 3 zones to 1054B against 800 -- still
     * wrong, just more visibly so. round 3, item 3's ff_membership_change_
     * count field added another ~34B/zone worst case (381B/zone total).
     * 448/zone left real slack over that 381B measured worst case. ROADMAP
     * M15 B4 then added zone_duty_breakdown_t's twelve bd_* keys (~371B/zone
     * worst case) and raised the budget to 900/zone -- ~728B/zone measured
     * against 900, ~172B headroom; dashboard_json.h's
     * DASHBOARD_JSON_CONTROL_BUF_SIZE carries the per-key arithmetic. 256
     * fixed covers the state/zone_mask/target_c/ramp_lock header (~100B
     * worst case) with matching headroom. See
     * test_control_status_json_is_complete_and_well_formed_at_3_zones() --
     * this is the field that test exists to catch the next time someone
     * adds a key here without re-checking this budget.
     *
     * HEAP, not stack (same fix, same reasoning as /api/status and
     * /api/profile_exec above): httpd_worker was measured at 64 bytes free
     * of 8192 after a live run with this and /api/profile_exec's buffer
     * both on the stack. Freed on every return path; a malloc failure gets
     * a diagnosable 500 instead of a near-miss stack overflow. */
    char *json = heap_caps_malloc(DASHBOARD_JSON_CONTROL_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/control: malloc(%u) failed for the response buffer",
                 (unsigned)DASHBOARD_JSON_CONTROL_BUF_SIZE);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        free(st);
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    int n = snprintf(json, DASHBOARD_JSON_CONTROL_BUF_SIZE,
        "{\"state\":\"%s\",\"zone_mask\":%u,\"target_c\":%.2f,\"ramp_lock_held\":%s,"
        "\"ramp_lock_lagging_mask\":%u,",
        exec_state_name(st->state), st->zone_mask, (double)st->target_c, st->ramp_lock_held ? "true" : "false",
        st->ramp_lock_lagging_mask);
    size_t o = (n < 0 || (size_t)n >= DASHBOARD_JSON_CONTROL_BUF_SIZE)
                   ? DASHBOARD_JSON_CONTROL_BUF_SIZE - 1
                   : (size_t)n;
    o = append_zone_status_json(json, DASHBOARD_JSON_CONTROL_BUF_SIZE, o, st, true);
    if (o + 1 < DASHBOARD_JSON_CONTROL_BUF_SIZE) json[o++] = '}';
    json[o < DASHBOARD_JSON_CONTROL_BUF_SIZE ? o : DASHBOARD_JSON_CONTROL_BUF_SIZE - 1] = '\0';

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json, o);
    free(json);
    free(st);
    return ret;
}

/* GET /api/firing_history?profile_id=N -- PID_EXPANSION_PLAN.md Phase 7a-2/
 * 7a-3's last-PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH persisted runs for one
 * profile, newest-first, each with per-zone firing_stats + the PID gains in
 * force at completion. profile_id follows /api/profile_plan?id=N's own
 * parsing convention (dashboard_http.c's profile_plan_get_handler() above).
 * An unknown/never-run profile_id is NOT a 404 -- unlike /api/profile_plan,
 * this has nothing to look up in profiles_nvs to validate against (a
 * profile can be deleted and its history is still worth showing), so it
 * always answers 200 with an empty "records" array rather than guessing
 * whether the id ever existed. */
#define FH_TC_RUN_ITEM_MAX 640 /* one run's {"run_started_unix_s":..,"tc_run":[8 items]} */
esp_err_t firing_history_get_handler(httpd_req_t *req)
{
    char query[32];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "profile_id missing");
        return ESP_OK;
    }
    char id_str[8];
    if (httpd_query_key_value(query, "profile_id", id_str, sizeof(id_str)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "profile_id missing");
        return ESP_OK;
    }
    char *end = NULL;
    long id = strtol(id_str, &end, 10);
    if (end == id_str || id < 0 || id > 255) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad profile_id");
        return ESP_OK;
    }

    /* PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH (5) records, each up to
     * MAX31856_CHANNEL_COUNT active zones -- pulled off the stack via
     * profile_executor_get_firing_history() into a heap buffer (same
     * "large transient off the httpd_worker stack" discipline as every
     * other handler on this task, 64B free of 8192 measured live). Freed
     * before the records array too, once the JSON is rendered from it. */
    profile_firing_run_record_t *records = heap_caps_malloc(
        sizeof(profile_firing_run_record_t) * PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (records == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/firing_history: malloc(%u) failed for the records buffer",
                 (unsigned)(sizeof(profile_firing_run_record_t) * PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH));
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory\"}");
    }
    size_t record_count = profile_executor_get_firing_history((uint8_t)id, records,
                                                               PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH);

    /* Fixed part per record (escaped name at worst-case, run_started_unix_s/
     * duration_s/zone_mask) ~150B, plus up to MAX31856_CHANNEL_COUNT zone
     * objects at ~600B worst case each (kp/ki/kd plus the same firing_stats
     * shape append_zone_status_json() renders, see dashboard_json.h's own
     * 472B-per-zone sizing note -- this adds ~100B more for kp/ki/ki/zone
     * index/braces, rounded up to 600 for headroom), times
     * PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH records, plus a small wrapper. */
    const size_t json_cap = 64 + PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH *
                             (160 + MAX31856_CHANNEL_COUNT * 600) +
                             PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH * FH_TC_RUN_ITEM_MAX + 32; /* WP10 tc_runs */
    char *json = heap_caps_malloc(json_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/firing_history: malloc(%u) failed for the response buffer",
                 (unsigned)json_cap);
        free(records);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    size_t o = dashboard_format_firing_history_json(json, json_cap, (uint8_t)id, records, record_count);
    /* WP10: the stored cone-check summary of each run that has one, keyed by run_started_unix_s, appended as a
     * sibling array. Never fails the response: no stored summary just means no "tc_runs" entries. */
    if (o >= 2u && json[o - 2u] == ']' && json[o - 1u] == '}') {
        size_t w = o - 1u; /* overwrite the closing brace */
        w += (size_t)snprintf(json + w, json_cap - w, ",\"tc_runs\":[");
        bool first = true;
        witness_run_ring_t *ring = witness_run_store_load(); /* ONE load per request (heap), then a find per record */
        for (size_t i = 0; ring != NULL && i < record_count; i++) {
            witness_tc_sum_t sum;
            if (!witness_run_ring_find(ring, (uint8_t)id, records[i].run_started_unix_s, &sum)) continue;
            if (json_cap - w < FH_TC_RUN_ITEM_MAX + 3u) break; /* keep room for one more entry and the closing */
            /* straight into the response buffer: no stack copy of the items */
            const int n = snprintf(json + w, json_cap - w, "%s{\"run_started_unix_s\":%lu,\"tc_run\":", first ? "" : ",", (unsigned long)records[i].run_started_unix_s);
            if (n < 0) break;
            const size_t k = witness_run_store_items_json(&sum, json + w + (size_t)n, json_cap - w - (size_t)n - 3u);
            if (k == 0) break;
            w += (size_t)n + k;
            json[w++] = '}';
            first = false;
        }
        free(ring);
        w += (size_t)snprintf(json + w, json_cap - w, "]}");
        o = w;
    }
    free(records);

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json, o);
    free(json);
    return ret;
}

/* TODO.md section 0 / 6A.9: history ring buffer + CSV export, and the data
 * source for the dashboard graph. One row per sample; guard is
 * thermal_guard_trip_t (0 = none) so the graph can mark trips on the
 * timeline without a second request.
 *
 * 2026-09-01 (owner: "the duty cycle and all of the zones are not always
 * visible on the web graph"): the row used to carry ONE representative
 * zone's actual/duty -- every other zone only ever existed client-side in
 * the dashboard JS, gone on reload. profile_history_entry_t now carries
 * every zone's actual_c/duty/guard (profile_executor.h), so this widens to
 * one z<N>_actual_c,z<N>_duty,z<N>_guard triple per MAX31856_CHANNEL_COUNT
 * zone; desired_c stays a single column since it's one setpoint ramp shared
 * across a run's zones (TODO.md 6A.5), not per-zone data. A zone not active
 * in the run that produced a given row reads as an empty actual_c/duty field
 * (NAN) and guard 0 -- see profile_history_entry_t's own doc comment.
 * log_analysis.py (tools/PcTools) was updated for this column layout in the
 * same change.
 *
 * 2026-09-02 (opus review of 3f9b1a9/2a8ff7e): a trailing zone_mask column
 * was added -- THIS ROW's own zone_mask (captured at sample time,
 * profile_history_entry_t/history_slot_t), not the run currently active
 * when the request was served. Without it, a client averaging duty across
 * a row had nothing but the executor's CURRENT-run zone_mask to mask/divide
 * with, which is wrong whenever the executor is idle (mask 0, divide-by-
 * zero -> every historical duty point reads NaN) or the ring holds rows
 * from an earlier run with a different mask than the one now active.
 *
 * This is a display buffer covering roughly the last HISTORY_MAX_SAMPLES *
 * HISTORY_SAMPLE_PERIOD_S (currently 640 * 30s = ~5h20m), NOT a durable
 * record of a firing -- see HISTORY_MAX_SAMPLES's own doc comment
 * (profile_executor.h) for the sizing rationale. A firing longer than that
 * has its early history fall off the ring by design; this endpoint (and the
 * "Download CSV" affordance in the dashboard that hits it) exports whatever
 * the ring currently holds, not the whole firing. Durable, whole-firing
 * records are event_log.h's flash events (state transitions, faults) plus
 * the live debug-UART temperature feed -- this ring exists only to draw the
 * web/LCD graphs.
 *
 * Streamed in small batches via httpd_resp_send_chunk() rather than built
 * into one big buffer first: an earlier version allocated a full
 * HISTORY_MAX_SAMPLES-sized entries array (now ~13KB at the 2026-09-02 640-sample display-only sizing, previously ~58KB at 2880) *and* a full CSV text
 * buffer (~115KB) at once, and hit ESP_ERR_NO_MEM in practice against the
 * heap this board actually has free at runtime (Wi-Fi/lwIP/httpd already
 * hold a good chunk of it) -- the earlier size-report check only looked at
 * static DIRAM headroom, not the separate runtime heap this comes out of.
 * This version's peak allocation is one HISTORY_CSV_BATCH-sized entries
 * array plus one small text buffer, independent of how many samples exist. */
#define HISTORY_CSV_BATCH 128u
/* Wide enough for "elapsed,desired," plus 3 zone columns of up to
 * MAX31856_CHANNEL_COUNT zones ("-3276.7,100,255," worst case per zone,
 * ~16 bytes) with headroom -- computed off the zone count rather than
 * hand-picked so a future channel-count change can't silently truncate a
 * row. */
#define HISTORY_CSV_LINE_CAP (64u + 40u * MAX31856_CHANNEL_COUNT)

/* WEBGRAPH-C: GET /api/history.csv?whole=1 -- the whole-firing log (kiln_temp_log.h), the same one the LCD graph draws, with its per-zone rows.
 * Same route, same column names in the same order, one trailing column `phase` (0 no firing, 1 firing, 2 autotune, 3 relay check at the end of
 * an autotune, 4 cooling after the end). elapsed_s counts from the epoch's start in steps of X-Kiln-Log-Interval. A value that is not known
 * prints as "nan" exactly like the ring export (a gap in the kiln maximum, a zone without a reading or without a duty, the setpoint outside a
 * run, every z<N>_lead_c: the log keeps no lag lead). duty is a fraction 0..1 with 3 decimals as in the ring export, the MEAN over the slot.
 * Response headers: X-Kiln-Log-Epoch (changes when a new log starts within a boot: start second and a counter; not unique across a restart, so a page also starts over when Age goes down), X-Kiln-Log-Interval
 * (seconds between rows), X-Kiln-Log-Closed (1 once the log has cooled below 60 C and stopped growing), X-Kiln-Log-Age (seconds from the
 * epoch's start to the moment of the copy: a page places the log on its clock axis with it). httpd_resp_set_hdr() keeps the pointers, so the
 * header values live in the same heap block as the copy, freed after the last chunk.
 * The log is copied ONCE under s_exec.lock (one memcpy, at most about 16 KB, well under 1 ms) into PSRAM scratch and formatted from the copy,
 * so a halving during the download cannot mix two intervals. Out of memory answers 500 as the ring export does. */
typedef struct {
    ktl_snapshot_t snap;
    char epoch[24], interval[16], closed[4], age[16];
    char line[HISTORY_CSV_LINE_CAP + 32u];
} history_whole_t;

static __attribute__((noinline)) esp_err_t history_csv_whole(httpd_req_t *req)
{
    history_whole_t *w = persist_scratch_alloc(sizeof(*w));
    if (!w) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    (void)profile_executor_kiln_log_snapshot(&w->snap);
    snprintf(w->epoch, sizeof(w->epoch), "%llu", (unsigned long long)w->snap.epoch);
    snprintf(w->interval, sizeof(w->interval), "%lu", (unsigned long)w->snap.interval_s);
    snprintf(w->closed, sizeof(w->closed), "%u", w->snap.closed ? 1u : 0u);
    snprintf(w->age, sizeof(w->age), "%lu", (unsigned long)w->snap.age_s);
    httpd_resp_set_type(req, "text/csv");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"kiln_history_whole.csv\"");
    httpd_resp_set_hdr(req, "X-Kiln-Log-Epoch", w->epoch);
    httpd_resp_set_hdr(req, "X-Kiln-Log-Interval", w->interval);
    httpd_resp_set_hdr(req, "X-Kiln-Log-Closed", w->closed);
    httpd_resp_set_hdr(req, "X-Kiln-Log-Age", w->age);

    char *line = w->line;
    const size_t cap = sizeof(w->line);
    size_t o = (size_t)snprintf(line, cap, "elapsed_s,desired_c");
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) o += (size_t)snprintf(line + o, cap - o, ",z%u_actual_c,z%u_duty,z%u_guard", zi, zi, zi);
    o += (size_t)snprintf(line + o, cap - o, ",zone_mask");
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) o += (size_t)snprintf(line + o, cap - o, ",z%u_lead_c", zi);
    o += (size_t)snprintf(line + o, cap - o, ",phase\n");
    esp_err_t err = httpd_resp_send_chunk(req, line, (ssize_t)o);
    uint8_t phase = 0; /* a missed slot (no sample) carries the phase before it */
    for (uint32_t i = 0; i < w->snap.count && err == ESP_OK; i++) {
        const ktl_row_t *r = &w->snap.row[i];
        if (r->phase != KTL_PH_NONE) phase = r->phase;
        o = (size_t)snprintf(line, cap, "%lu,%.2f", (unsigned long)(i * w->snap.interval_s), (double)ktl_unpack(w->snap.set_dc[i]));
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const float duty = (r->duty[zi] == KTL_DUTY_NONE) ? NAN : (float)r->duty[zi] / 100.0f;
            o += (size_t)snprintf(line + o, cap - o, ",%.2f,%.3f,%u", (double)ktl_unpack(r->z_dc[zi]), (double)duty, (unsigned)r->guard[zi]);
        }
        o += (size_t)snprintf(line + o, cap - o, ",%u", (unsigned)r->zmask);
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) o += (size_t)snprintf(line + o, cap - o, ",%.2f", (double)NAN);
        o += (size_t)snprintf(line + o, cap - o, ",%u\n", (unsigned)phase);
        err = httpd_resp_send_chunk(req, line, (ssize_t)(o < cap ? o : cap - 1u));
    }
    if (err == ESP_OK) httpd_resp_send_chunk(req, NULL, 0);
    free(w);
    return ESP_OK;
}

/* ?whole=1 present (its own noinline frame: the 56 B of query buffers stay out of the handler's frame on the shared httpd stack). */
static __attribute__((noinline)) bool history_wants_whole(httpd_req_t *req)
{
    char q[48], v[8];
    return httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, "whole", v, sizeof(v)) == ESP_OK && strcmp(v, "1") == 0;
}

esp_err_t history_csv_get_handler(httpd_req_t *req)
{
    if (history_wants_whole(req)) return history_csv_whole(req);
    profile_history_entry_t *batch = persist_scratch_alloc(sizeof(profile_history_entry_t) * HISTORY_CSV_BATCH);
    char *line = persist_scratch_alloc(HISTORY_CSV_LINE_CAP);
    if (!batch || !line) {
        free(batch);
        free(line);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }

    httpd_resp_set_type(req, "text/csv");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"kiln_history.csv\"");

    size_t o = (size_t)snprintf(line, HISTORY_CSV_LINE_CAP, "elapsed_s,desired_c");
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && o < HISTORY_CSV_LINE_CAP; zi++) {
        o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, ",z%u_actual_c,z%u_duty,z%u_guard", zi, zi, zi);
    }
    /* zone_mask trails the per-zone triples (appended, not interleaved) so
     * an older parser keyed on column NAME (log_analysis.py's csv.
     * DictReader) keeps working unmodified -- see profile_history_entry_t's
     * own doc comment (profile_executor.h) for why this is THIS row's mask,
     * not the executor's current-run one. */
    if (o < HISTORY_CSV_LINE_CAP) o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, ",zone_mask");
    /* histlead: z<N>_actual_c is the MEASURED temperature (same as the tiles); the lag lead trails zone_mask, so every
     * existing column keeps its name and position. Controller value = z<N>_actual_c + z<N>_lead_c. */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && o < HISTORY_CSV_LINE_CAP; zi++) {
        o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, ",z%u_lead_c", zi);
    }
    if (o < HISTORY_CSV_LINE_CAP) o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, "\n");
    esp_err_t err = httpd_resp_send_chunk(req, line, o < HISTORY_CSV_LINE_CAP ? o : HISTORY_CSV_LINE_CAP - 1);

    size_t start = 0;
    while (err == ESP_OK) {
        size_t got = profile_executor_get_history(batch, start, HISTORY_CSV_BATCH);
        if (got == 0) break;
        for (size_t i = 0; i < got && err == ESP_OK; i++) {
            o = (size_t)snprintf(line, HISTORY_CSV_LINE_CAP, "%lu,%.2f", (unsigned long)batch[i].elapsed_s,
                                 (double)batch[i].desired_c);
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && o < HISTORY_CSV_LINE_CAP; zi++) {
                o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, ",%.2f,%.3f,%u",
                                      (double)batch[i].actual_c[zi], (double)batch[i].duty[zi], batch[i].guard[zi]);
            }
            if (o < HISTORY_CSV_LINE_CAP) o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, ",%u", batch[i].zone_mask);
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT && o < HISTORY_CSV_LINE_CAP; zi++) {
                o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, ",%.2f", (double)batch[i].lead_c[zi]);
            }
            if (o < HISTORY_CSV_LINE_CAP) o += (size_t)snprintf(line + o, HISTORY_CSV_LINE_CAP - o, "\n");
            err = httpd_resp_send_chunk(req, line, o < HISTORY_CSV_LINE_CAP ? o : HISTORY_CSV_LINE_CAP - 1);
        }
        start += got;
        if (got < HISTORY_CSV_BATCH) break; /* reached the end */
    }
    free(batch);
    free(line);
    if (err == ESP_OK) {
        httpd_resp_send_chunk(req, NULL, 0); /* terminates the chunked response */
    }
    return ESP_OK;
}

/* The three JSON refusal bodies of profile_exec_start_post_handler() live in
 * noinline helpers so their snprintf buffers (288 + 192 + 257 B) are not part
 * of the handler's own frame, which sits under profile_executor_run() on the
 * shared 8 KB httpd stack (check_httpd_task_stack_budget). The helpers run only
 * on the refusal paths, after which the handler returns; they are never on the
 * stack together with profile_executor_run(). */
static __attribute__((noinline)) esp_err_t start_send_gate_refusal(httpd_req_t *req, const char *item_key,
                                                                    const char *msg)
{
    char json[192 + 96];
    int n = snprintf(json, sizeof(json),
                     "{\"ok\":false,\"readiness_item\":\"%s\",\"error\":\"%s\"}",
                     item_key ? item_key : "", msg);
    httpd_resp_set_status(req, "409 Conflict");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, n < 0 ? 0 : (size_t)n);
}

static __attribute__((noinline)) esp_err_t start_send_run_failure(httpd_req_t *req, const char *err_msg)
{
    /* Decision 70: a faulted zone thermocouple ("tc_fault") or the cone latch ("tc_suspect") is a 409 that names its readiness item, so the page
     * links the zones page; profile_executor_run() is the one place that decides it, for every start path. */
    const char *gate_item = profile_executor_start_refusal_item();
    if (gate_item != NULL) return start_send_gate_refusal(req, gate_item, err_msg);
    char err_escaped[128 * 2 + 1];
    char json[sizeof(err_escaped) + 32]; /* ATWIN M3: the longest legal reply (two 15 character zone names in the guard 8 start text, each escaped) plus the JSON around it fits; no truncation */
    json_escape(err_msg, err_escaped, sizeof(err_escaped));
    int n = snprintf(json, sizeof(json), "{\"ok\":false,\"error\":\"%s\"}", err_escaped);
    if (n < 0) n = 0;
    if (n >= (int)sizeof(json)) n = (int)sizeof(json) - 1; /* never send bytes behind the buffer */
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, (size_t)n);
}

/* WP7b (WP5b hand-off): the start answer names the peak trims the start dropped ({"mask":0,...} when none). static buffer, like err_msg;
 * noinline so its few locals are not part of the handler's frame while profile_executor_run() (the deep call) runs. */
static __attribute__((noinline)) esp_err_t start_send_ok(httpd_req_t *req)
{
    static char ok_json[96];
    uint8_t tm = 0, tw = 0, tz = 0;
    (void)profile_executor_get_trim_drop(&tm, &tw, &tz);
    size_t ol = json_append_clamped(ok_json, sizeof(ok_json), 0, "{\"ok\":true,");
    ol = append_trim_drop_json(ok_json, sizeof(ok_json), ol, tm, tw, tz);
    (void)json_append_clamped(ok_json, sizeof(ok_json), ol, "}");
    return httpd_resp_sendstr(req, ok_json);
}

esp_err_t profile_exec_start_post_handler(httpd_req_t *req)
{
    /* system_mode_gate (slice 2): checked first, before even reading the
     * body -- retires recovery_start_refusal.h's separate, HTTP-only wording
     * (ui_aggregate_review_2026-09-08's finding that the recovery banner's
     * "Firing is NOT available" claim was never enforced by any route). Uses
     * the same recovery_mode fact readiness_gate_facts_t carries, collected
     * once and shared with the readiness call below. JSON, not plain text --
     * main_page.html's proceedToStart() calls r.json() on every response, so
     * a plain-text body throws in the parse and lands in .catch(), leaving an
     * operator who pressed Start in recovery mode looking at nothing (the bug
     * recovery_start_refusal.h's plain httpd_resp_sendstr() had). */
    char recovery_err[192];
    readiness_gate_facts_t facts;
    readiness_gate_collect(&facts);

    sys_mode_snapshot_t mode_snap;
    memset(&mode_snap, 0, sizeof(mode_snap));
    mode_snap.recovery_mode = facts.recovery_mode;
    if (system_mode_gate_check(SYS_ACTION_START_PROFILE, &mode_snap, recovery_err, sizeof(recovery_err))) {
        ESP_LOGW(DASH_TAG, "profile_exec/start refused by the system mode gate (recovery mode)");
        return start_send_gate_refusal(req, READINESS_GATE_KEY_RECOVERY_MODE, recovery_err);
    }

    /* THE READINESS INTERLOCK (readiness_gate.h). profile_executor_run()
     * enforces this for every start path -- this call is a LEGIBILITY
     * duplicate for the HTTP one only: it answers 409 Conflict with the
     * blocking item named in full, before the body is even read, instead of
     * the generic 400 the run() refusal path below produces. Deliberately
     * reuses recovery_err[] rather than adding a second ~200-byte local to a
     * frame that runs on the shared 8 KB httpd task stack
     * (check_httpd_task_stack_budget; see CLAUDE.md's httpd-stack-blob note),
     * and reuses the facts collected above rather than re-collecting them --
     * the recovery check has already returned by the time this writes.
     *
     * If this call were ever deleted, the firing would still be refused --
     * just with a less specific status and message. If profile_executor_run()'s
     * check were deleted, this one would NOT cover the LCD or benchproto start
     * paths. Do not "de-duplicate" by removing the one in run(). */
    readiness_gate_block_t gate_which = readiness_gate_evaluate(&facts, recovery_err, sizeof(recovery_err));
    if (gate_which != READINESS_GATE_OK) {
        const char *item_key = readiness_gate_item_key(gate_which);
        ESP_LOGW(DASH_TAG, "profile_exec/start refused by the readiness interlock (item %s)",
                 item_key ? item_key : "?");
        /* JSON, same envelope as the recovery refusal above: this
         * page's start handler (main_page.html's proceedToStart()) parses the
         * response with r.json() and shows result.error, so a plain-text body
         * would throw in the parse and land in its .catch() -- an operator
         * pressing Start would see NOTHING happen. "readiness_item" carries
         * the /api/readiness key so the page can name and link the one item
         * that blocked, instead of dropping the operator on a checklist of
         * eighteen to find it themselves.
         *
         * No json_escape() here, deliberately: readiness_gate_evaluate()'s
         * messages are guaranteed free of '"' and '\\' (constants, or the
         * safety_trip_words decode built at runtime; enforced by
         * test_readiness_gate.c's test_messages_are_json_safe() and the trip
         * decode loop), so escaping would only buy a
         * doubled ~400-byte scratch buffer on this shared stack -- the exact
         * httpd-stack-blob class CLAUDE.md warns about -- to protect against
         * an input that cannot occur. */
        return start_send_gate_refusal(req, item_key, recovery_err);
    }

    if (req->content_len <= 0 || req->content_len > 32) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body missing or too large");
        return ESP_OK;
    }
    char body[33];
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
            return ESP_OK;
        }
        received += (size_t)ret;
    }
    body[received] = '\0';

    char id_val[8];
    int id_len = http_form_find_field(body, "id", id_val, sizeof(id_val));
    long id = -1;
    if (id_len <= 0 || !http_form_parse_long(id_val, id_len, 0, 255, &id)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "id missing or invalid");
        return ESP_OK;
    }

    /* danger_mode.h's own refusal is one-directional (refuses to OPEN the
     * window during a firing) -- this is the other half: refuse to START a
     * firing while the window is already open. Unlike watchdog_cfg's
     * log-only bypass just below, this is a hard refusal, not a warning:
     * danger_mode_active() means kiln_io_owner.c's relay_on_blocked() is
     * skipping every safety-fault/OTA-update gate on these same four
     * relays, and the window can auto-expire-and-REBOOT mid-firing with no
     * warning to whatever profile_executor.c was doing at the time. A
     * firing must never start into that state; see danger_mode_request_
     * start()'s own PROFILE_EXEC_RUNNING/PAUSED refusal for the symmetric
     * check in the other direction. */
    if (danger_mode_blocks_start()) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_sendstr(req, "refused -- danger mode is active (diagnostics page); stop it first");
        return ESP_OK;
    }

    /* watchdog_cfg.h: a UI-only warning (main_page.html/ui_page_home.c's
     * extra confirmation dialogs) is bypassable with curl straight to this
     * endpoint. Do NOT refuse the start -- the owner wants this usable during
     * development -- but log it loudly server-side so it is never a silent
     * fact about a running firing. */
    if (watchdog_cfg_panic_disabled()) {
        ESP_LOGW(DASH_TAG, "profile_exec/start: id=%ld starting with the task-watchdog PANIC DISABLED -- "
                      "a hung task during this firing will NOT reboot the board", id);
    }

    /* static: off the shared httpd worker's stack (check_httpd_task_stack_budget.ps1); httpd runs one worker
     * task, so this handler is never re-entered concurrently (same convention as kiln_cfg_http.c). */
    static char err_msg[READINESS_GATE_MSG_CAP];
    err_msg[0] = '\0';
    if (!profile_executor_run((uint8_t)id, err_msg, sizeof(err_msg))) {
        return start_send_run_failure(req, err_msg);
    }
    return start_send_ok(req);
}

/* L4: the stop is decided here, from the live state, not from the page's last poll. A FAULTED executor with an all-zones engine still active (its relays
 * may be closed): the Stop ends the engine only and the executor's fault and trip reason stay, unless the request carries ack=1 (the page's fault-
 * acknowledge button), which is the explicit "clear this fault". Every other client (PcTools, LCD) sends no flag. Same route, same USER tier. */
esp_err_t profile_exec_stop_post_handler(httpd_req_t *req)
{
    char q[16];
    char v[4];
    const bool ack = httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, "ack", v, sizeof(v)) == ESP_OK && v[0] == '1';
    if (!ack && profile_executor_state_is_faulted() && autotune_engine_allzones_active()) {
        autotune_engine_abort_operator("stopped by the operator");
        return httpd_resp_sendstr(req, "ok");
    }
    profile_executor_halt();
    return httpd_resp_sendstr(req, "ok");
}

esp_err_t profile_exec_pause_post_handler(httpd_req_t *req)
{
    bool ok = profile_executor_pause();
    if (!ok) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nothing running to pause");
        return ESP_OK;
    }
    return httpd_resp_sendstr(req, "ok");
}

esp_err_t profile_exec_resume_post_handler(httpd_req_t *req)
{
    bool ok = profile_executor_resume();
    if (!ok) {
        /* Static, PSRAM: the full refusal text (up to READINESS_GATE_MSG_CAP) with its " -- resume" tail, and no httpd stack.
         * httpd runs one worker task, so this handler is never re-entered. */
        static EXT_RAM_BSS_ATTR char why[READINESS_GATE_MSG_CAP];
        if (profile_executor_resume_refusal(why, sizeof(why))) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, why);
            return ESP_OK;
        }
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nothing paused to resume");
        return ESP_OK;
    }
    return httpd_resp_sendstr(req, "ok");
}

/* Dismisses the previous-run breadcrumb (TODO.md 6A.3). Note what this does
 * NOT do: it does not touch the executor, the relays, or any live firing.
 * The only thing being acknowledged is that a human has read the record --
 * which is exactly why acknowledging must be an explicit action rather than
 * something the page does for the operator on load. Idempotent; 400 only
 * when there was nothing to acknowledge, so a double-click on a slow link
 * doesn't look like a failure worth investigating. */
esp_err_t profile_exec_ack_last_run_post_handler(httpd_req_t *req)
{
    if (!run_state_acknowledge()) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "no previous-run record to acknowledge");
        return ESP_OK;
    }
    return httpd_resp_sendstr(req, "ok");
}

/* CommonFW/docs/LINK_PROTOCOL.md sec 4, SAFETY_CMD_CLEAR_TRIP (0x0A) --
 * the GUI's path to acknowledging a Pico-latched trip. No body: the ESP
 * derives trip_mask itself from its own cached Pico DIAG state rather than
 * trusting a value supplied by the browser -- see
 * safety_link_send_clear_trip()'s doc comment in safety_link.h for the full
 * design (staleness bound, why a resend after conditions change is still
 * safe). Refusal reasons are reported honestly rather than folded into a
 * generic error, same convention as profile_exec_pause/resume above: an
 * operator staring at "refused" with no reason is an operator who reaches
 * for SWD. Success here only means the broadcast was handed to the UART --
 * it is not proof the Pico accepted it; the caller must watch the next
 * /api/status poll for the trip to actually clear, same as everywhere else
 * this driver observes Pico state via telemetry rather than an ACK. */
/* The ONE clear-trip path, shared by this route and the LCD Safety page
 * (ui_page_safety.c): no second copy of the refusals. ESP_ERR_INVALID_STATE
 * is safety_link_send_clear_trip()'s own refusal (no trip latched / stale
 * DIAG); ESP_ERR_NOT_FOUND here means the safety link was never wired up. */
esp_err_t dashboard_safety_clear_trip(void)
{
    if (!s_dash.safety) {
        return ESP_ERR_NOT_FOUND;
    }
    return safety_link_send_clear_trip(s_dash.safety);
}

esp_err_t safety_clear_trip_post_handler(httpd_req_t *req)
{
    esp_err_t err = dashboard_safety_clear_trip();
    if (err == ESP_ERR_NOT_FOUND) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "safety link not wired up");
        return ESP_OK;
    }
    if (err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(
            req, "{\"ok\":false,\"error\":\"no trip currently latched, or Pico diagnostics are stale\"}");
    }
    if (err == SAFETY_LINK_CLEAR_REFUSED_ESTOP) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"the E-stop is still pressed -- release it, then clear the trip\"}");
    }
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"send failed\"}");
    }
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* POST /api/safety/test_trip (ROUTE_TIER_ADMIN), docs/TEST_TRIP_PLAN.md sec 5.2.
 * Asks the Pico to latch SAFETY_TRIP_TEST (reason 4, mask 1<<(4-1)). It can
 * only ever CAUSE a trip: nothing here clears, masks or blinds one. Body must
 * carry confirm=1. Deliberately NOT mode-gated (a test trip during a firing is
 * the point of the test and a trip is the safe direction); the CSRF guard in
 * the route table still applies. The Pico enforces the 10 s rate limit; the
 * outcome it reports is mapped to a status here, never folded into a generic
 * error. */
#define TEST_TRIP_REASON 4u

static esp_err_t test_trip_reply(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

esp_err_t safety_test_trip_post_handler(httpd_req_t *req)
{
    char body[33] = {0};
    if (req->content_len > 0 && req->content_len <= 32) {
        size_t received = 0;
        while (received < (size_t)req->content_len) {
            int ret = httpd_req_recv(req, body + received, req->content_len - received);
            if (ret <= 0) {
                body[0] = '\0';
                break;
            }
            received += (size_t)ret;
        }
        body[received < sizeof(body) ? received : sizeof(body) - 1u] = '\0';
    }
    char confirm[4] = {0};
    bool confirmed = http_form_find_field(body, "confirm", confirm, sizeof(confirm)) > 0 &&
                     strcmp(confirm, "1") == 0;
    if (!confirmed) {
        return test_trip_reply(req, "400 Bad Request", "{\"ok\":false,\"error\":\"confirm_required\"}");
    }
    if (boot_guard_is_recovery_mode()) {
        return test_trip_reply(req, "409 Conflict", "{\"ok\":false,\"outcome\":\"recovery_mode\"}");
    }
    if (!s_dash.safety) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "safety link not wired up");
        return ESP_OK;
    }

    safety_link_test_trip_outcome_t outcome = SAFETY_LINK_TEST_TRIP_NO_REPLY;
    uint8_t trip_seq = 0u;
    esp_err_t err = safety_link_send_test_trip(s_dash.safety, &outcome, &trip_seq);

    char json[256];
    if (err == ESP_ERR_NOT_SUPPORTED || outcome == SAFETY_LINK_TEST_TRIP_LOCAL_PEER_TOO_OLD ||
        (err == ESP_OK && outcome == SAFETY_LINK_TEST_TRIP_REFUSED_PEER_VERSION)) {
        bool known = false;
        uint16_t peer = 0u;
        (void)safety_link_get_peer_version_status(s_dash.safety, &known, NULL, &peer, NULL);
        snprintf(json, sizeof(json), "{\"ok\":false,\"outcome\":\"pico_protocol_too_old\",\"pico_protocol\":%u}",
                 (unsigned)(known ? peer : 0u));
        return test_trip_reply(req, "501 Not Implemented", json);
    }
    if (err == ESP_ERR_TIMEOUT || outcome == SAFETY_LINK_TEST_TRIP_NO_REPLY ||
        outcome == SAFETY_LINK_TEST_TRIP_LOCAL_STALE) {
        const char *name = (outcome == SAFETY_LINK_TEST_TRIP_LOCAL_STALE) ? "link_stale" : "no_reply";
        snprintf(json, sizeof(json),
                 "{\"ok\":false,\"outcome\":\"%s\",\"detail\":\"check GET /api/safety status\"}", name);
        return test_trip_reply(req, "503 Service Unavailable", json);
    }
    if (outcome == SAFETY_LINK_TEST_TRIP_LOCAL_ALREADY_TRIPPED ||
        (err == ESP_OK && outcome == SAFETY_LINK_TEST_TRIP_REFUSED_ALREADY_TRIPPED)) {
        return test_trip_reply(req, "409 Conflict", "{\"ok\":false,\"outcome\":\"already_tripped\"}");
    }
    if (err != ESP_OK) {
        return test_trip_reply(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"send failed\"}");
    }
    switch (outcome) {
    case SAFETY_LINK_TEST_TRIP_ACCEPTED: {
        /* WP3 review LOW-2: report what the live DIAG shows, never the requested constants as if observed.
         * The Pico's TRIPPED DIAG may not have arrived yet (readback:false -> only the requested values are
         * given, under requested_*), and a real guard that won the same tick shows its own reason here
         * with is_test:false. Callers must still verify against DIAG, as safety_test_trip does. */
        safety_link_status_t st;
        memset(&st, 0, sizeof(st));
        bool readback = safety_link_get_status(s_dash.safety, &st) == ESP_OK && st.link_up &&
                        st.diag_ever_received && st.diag_since_reboot &&
                        st.diag_state == SAFETY_LINK_DIAG_STATE_TRIPPED &&
                        /* TRIPFX3 INFO-A: only the DIAG that names THIS trip occurrence */
                        st.diag_trip_seq_known && st.diag_trip_seq == trip_seq;
        if (readback) {
            snprintf(json, sizeof(json),
                     "{\"ok\":true,\"outcome\":\"accepted\",\"trip_seq\":%u,\"readback\":true,"
                     "\"trip_reason\":%u,\"trip_mask\":%u,\"is_test\":%s}",
                     (unsigned)trip_seq, (unsigned)st.diag_trip_reason, (unsigned)st.diag_trip_mask,
                     st.diag_trip_reason == TEST_TRIP_REASON ? "true" : "false");
        } else {
            snprintf(json, sizeof(json),
                     "{\"ok\":true,\"outcome\":\"accepted\",\"trip_seq\":%u,\"readback\":false,"
                     "\"requested_trip_reason\":%u,\"requested_trip_mask\":%u}",
                     (unsigned)trip_seq, TEST_TRIP_REASON, (unsigned)(1u << (TEST_TRIP_REASON - 1u)));
        }
        return test_trip_reply(req, "200 OK", json);
    }
    case SAFETY_LINK_TEST_TRIP_REFUSED_RATE_LIMIT:
        return test_trip_reply(req, "409 Conflict", "{\"ok\":false,\"outcome\":\"rate_limited\"}");
    case SAFETY_LINK_TEST_TRIP_REFUSED_UPDATING:
        return test_trip_reply(req, "409 Conflict", "{\"ok\":false,\"outcome\":\"updating\"}");
    case SAFETY_LINK_TEST_TRIP_REFUSED_BOOT_ID:
        return test_trip_reply(req, "409 Conflict", "{\"ok\":false,\"outcome\":\"boot_id_changed\"}");
    case SAFETY_LINK_TEST_TRIP_DUPLICATE:
        return test_trip_reply(req, "409 Conflict", "{\"ok\":false,\"outcome\":\"duplicate\"}");
    default:
        return test_trip_reply(req, "502 Bad Gateway", "{\"ok\":false,\"outcome\":\"bad_frame\"}");
    }
}

