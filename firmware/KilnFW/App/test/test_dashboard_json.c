// Host tests for App/drivers/http/dashboard_json.c -- json_escape()/
// append_zone_status_json(), split out of dashboard_http.c specifically so
// they could be host-tested at all (that file #includes lvgl_port.h at file
// scope, which pulls in the LCD/touch driver stack and does not compile on
// MSVC -- see dashboard_json.h's own doc comment). This file #includes
// dashboard_json.c directly, same convention as test_zones_http.c/
// test_profiles_http.c/etc: the whole point is to exercise the REAL
// production function, not a reimplementation of it.
//
// Opus review, round 3, blocker 1: dashboard_http.c's /api/control handler
// sized its JSON buffer at 128 + MAX31856_CHANNEL_COUNT*224 bytes -- already
// too small for the pre-existing (259B) worst-case per-zone object, and
// this fix's own two new fields (ff_hold_used_matrix/ff_hold_infeasible)
// pushed it to 313B, landing 3 zones at 1054B against an 800B budget.
// append_zone_status_json()'s own truncation guard
// (`if (n<0 || n>=cap-o) return o;`) bails silently, and the caller (the
// real handler, reproduced here) still appends the closing brace on top of
// the truncated buffer -- an unterminated `"zones":[{...},{...` + `}`,
// invalid JSON, with no error anywhere. Fixed by raising the per-zone
// allowance to 384/256 fixed (dashboard_http.c:1548-1568's own comment has
// the sizing math); this test renders the actual worst case at 3 zones and
// checks the result is complete, not just "didn't crash".
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/persist/relay_cycles.h" /* RELAY_CYCLES_COUNT -- relay_life mirror below */

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/http/dashboard_json.c"
#include "../drivers/safety/safety_trip_words.h"
#include "../drivers/control/cooling_estimate.h" /* COOLING: the "cooling" object in the status worst case */
#include "../drivers/control/run_kinds.h" /* COOLING M1 */

// ---------------------------------------------------------------------------
// Small helpers: fill a profile_exec_status_t with the WORST-CASE field
// widths every %-format spec in append_zone_status_json() can produce, at
// MAX31856_CHANNEL_COUNT (3 in this repo -- see uart_task_ids.h's
// THERMO_CHANNEL_COUNT) active zones -- the exact scenario that was
// truncating.

static void fill_worst_case_zone(profile_exec_zone_status_t *z, uint8_t zi)
{
    z->active = true;
    z->actual_c = -1234.56f;         /* "%.2f" worst case this test exercises */
    z->tc_lag_corr_cc = INT16_MIN;   /* "%.2f" of -327.68: widest the int16 centi-degC field prints */
    z->actual_valid = true;
    z->relay_commanded_on = false;
    z->duty = -1.234f;               /* "%.3f" */
    /* Heat-work object (~125 B worst case, /api/profile_exec shape only). */
    z->heatwork.valid = true;
    z->heatwork.cone = "05HALF";
    z->heatwork.active = true;
    z->heatwork.eq_valid = true;
    z->heatwork.eq_c = -1234.5f;
    z->heatwork.has_target = true;
    z->heatwork.target_cone = "05HALF";
    z->heatwork.pct = 100.0f;
    z->heatwork.next_cone = "05HALF"; /* widest label, same as cone/target_cone */
    z->heatwork.next_pct = 100.0f;
    z->control_mode = 255;           /* "%u" on a uint8_t */
    z->ridethru = 6u; z->ridethru_follow = -128; /* j7ride: rt 2 + rtj7 (bit 4), widest "%d" */
    z->faulted = true;
    /* Fault reason at its full 95-char capacity (96-byte buffer, see
     * profile_executor.h), every character a '"' -- json_escape()'s worst
     * case, doubling every byte. */
    memset(z->fault_reason, '"', sizeof(z->fault_reason) - 1);
    z->fault_reason[sizeof(z->fault_reason) - 1] = '\0';
    z->fault_guard = 255;
    z->pid_p = -12.3456f; z->pid_i = -12.3456f; z->pid_d = -12.3456f; z->pid_ff = -12.3456f; /* "%.4f" */
    z->cooling_limited = true; z->cool_slow = true;
    z->heat_blocked = true;
    z->heat_blocked_sources = 0xFFFFFFFFu; /* "%lu" worst case */
    /* HP-02 (2026-09-27): relay starvation reporting, same worst-case
     * convention -- the widest "%.1f" dashboard_json.h's sizing note budgets
     * (10B, "-1234567.0") and the uint8_t max for "%u". */
    z->relay_starved_s = -1234567.0f;
    z->relay_denied_reason = 255;
    z->ff_hold_used_matrix = true;
    z->ff_hold_infeasible = true;
    z->ff_membership_change_count = 0xFFFFFFFFu; /* "%lu" worst case, same as heat_blocked_sources */
    /* ROADMAP.md M15 B4: zone_duty_breakdown_t worst case -- every field at
     * the same -1234.xxxx magnitude used throughout this helper, matching
     * dashboard_json.h's DASHBOARD_JSON_CONTROL_BUF_SIZE sizing comment. */
    z->duty_breakdown.ff_hold = -1234.5678f;
    z->duty_breakdown.ff_climb = -1234.5678f;
    z->duty_breakdown.coupling_correction = -1234.5678f;
    z->duty_breakdown.ff_rate_pretaper_c_per_s = -1234.56789f;
    z->duty_breakdown.ff_rate_posttaper_c_per_s = -1234.56789f;
    z->duty_breakdown.kp_effective = -1234.56789f;
    z->duty_breakdown.ki_effective = -1234.56789f;
    z->duty_breakdown.kd_effective = -1234.56789f;
    z->duty_breakdown.post_clamp_total = -1234.5678f;
    z->duty_breakdown.load_cap_boost = -1234.5678f;
    z->duty_breakdown.final_commanded = -1234.5678f;
    /* PID_EXPANSION_PLAN.md sec 7.1/7.4: sustained-lag reporting worst case. */
    z->ramp_lag_sustained = true;
    z->ramp_lag_held_s = -1234.56f;
    z->ramp_lag_commanded_rate_c_per_hr = -1234.56f;
    z->ramp_lag_achieved_rate_c_per_hr = -1234.56f;
    /* PID_EXPANSION_PLAN.md sec 7.3: dwell credit worst case. */
    z->ramp_dwell_credit_s = -1234.56f;
    /* firing_stats worst case (PID_EXPANSION_PLAN.md Phase 7a dashboard
     * wiring, dashboard_json.h's DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE sizing
     * note): every %.2f/%.4f field at its widest plausible negative value,
     * every %lu/%u field at its type's max. */
    z->firing_stats.mean_error_c = -1234.56f;
    z->firing_stats.max_overshoot_c = 1234.56f;
    z->firing_stats.max_overshoot_elapsed_s = 0xFFFFFFFFu;
    z->firing_stats.max_overshoot_segment = 255;
    z->firing_stats.max_undershoot_c = 1234.56f;
    z->firing_stats.max_undershoot_elapsed_s = 0xFFFFFFFFu;
    z->firing_stats.max_undershoot_segment = 255;
    z->firing_stats.iae_raw_c_s = -123456.78f;
    z->firing_stats.iae_normalized = -1234.5678f;
    z->firing_stats.ramp_err_mean_c = -1234.56f;
    z->firing_stats.ramp_err_max_c = -1234.56f;
    z->firing_stats.dwell_err_mean_c = -1234.56f;
    z->firing_stats.dwell_err_max_c = -1234.56f;
    z->firing_stats.sample_count = 0xFFFFFFFFu;
    z->firing_stats.excluded_sample_count = 0xFFFFFFFFu;
    z->firing_stats.duration_s = 0xFFFFFFFFu;
    /* docs/audits/iter_tune_decision_2026-09-07.md prep: start_temp_c is
     * live-only (profile_exec_zone_status_t, NOT profile_exec_firing_
     * stats_t -- see that field's own comment for why), same worst-case
     * magnitude convention as the rest of this helper. */
    z->start_temp_c = -1234.56f;
    (void)zi;
}

static void fill_worst_case_status(profile_exec_status_t *st)
{
    memset(st, 0, sizeof(*st));
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        fill_worst_case_zone(&st->zones[zi], zi);
    }
    /* docs/audits/profile_executor_panic_2026-09-24.md: worst-case both new
     * run-level fields too, same discipline as every other field here. */
    st->mode_state_fault_latched = true;
    st->mode_state_violation_count = 0xFFFFFFFFu; /* "%lu" worst case */
    /* Spare-relay WP-3: every aux claimed, widest rule_reason. */
    for (uint8_t ai = 0; ai < AUX_OUTPUTS_COUNT; ai++) {
        st->aux[ai].claimed = true;
        st->aux[ai].commanded_on = false; /* "false" is the widest bool */
        st->aux[ai].actuated_on = false;
        st->aux[ai].rule_reason = 255;
        st->aux[ai].on_time_s = 0xFFFFFFFFu;
        st->aux[ai].switch_count = 0xFFFFFFFFu;
    }
}

/* True iff `json` is a syntactically complete, balanced JSON object: starts
 * with '{', ends with '}', and every '[' has a matching ']' before the
 * final '}' -- cheap enough for a host test, and exactly the property a
 * silent truncation breaks (an unterminated array followed by a bare '}'
 * fails this: brace balance goes wrong, or the string doesn't end on '}'
 * with balance restored). Not a full JSON parser -- doesn't need to be, the
 * defect class here is truncation, not malformed values. */
static bool json_looks_complete(const char *s)
{
    size_t len = strlen(s);
    if (len == 0 || s[0] != '{' || s[len - 1] != '}') return false;
    int depth = 0;
    bool in_string = false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_string) {
            if (c == '\\') { i++; continue; } /* skip the escaped char */
            if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') { in_string = true; continue; }
        if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') {
            depth--;
            if (depth < 0) return false;
        }
    }
    return !in_string && depth == 0;
}

static void test_control_status_json_is_complete_and_well_formed_at_3_zones(void)
{
    TEST_SECTION("append_zone_status_json(control_fields=true) -- the /api/control shape at 3 "
                 "worst-case-width active zones must produce a COMPLETE, balanced JSON object "
                 "containing both ff_hold_used_matrix and ff_hold_infeasible -- not a silently "
                 "truncated one");

    profile_exec_status_t st;
    fill_worst_case_status(&st);

    /* Reproduces control_status_get_handler() (dashboard_http.c) exactly:
     * same buffer size MACRO (item 3, firmware cleanup pass -- this used to be
     * a hardcoded duplicate of the handler's size expression, so a revert of
     * the handler's buffer would leave this test green; now both the handler
     * and this test reference DASHBOARD_JSON_CONTROL_BUF_SIZE, defined once in
     * dashboard_json.h), same fixed header, same trailing '}'. */
    char json[DASHBOARD_JSON_CONTROL_BUF_SIZE];
    int n = snprintf(json, sizeof(json),
        "{\"state\":\"%s\",\"zone_mask\":%u,\"target_c\":%.2f,\"ramp_lock_held\":%s,"
        "\"ramp_lock_lagging_mask\":%u,",
        "running", 255, -1234.56, "false", 255);
    size_t o = (n < 0 || (size_t)n >= sizeof(json)) ? sizeof(json) - 1 : (size_t)n;
    o = append_zone_status_json(json, sizeof(json), o, &st, true);
    if (o + 1 < sizeof(json)) json[o++] = '}';
    json[o < sizeof(json) ? o : sizeof(json) - 1] = '\0';

    TEST_CHECK(json_looks_complete(json), "the rendered /api/control JSON must be a complete, "
              "brace/bracket-balanced object -- a truncated 'zones' array followed by the appended "
              "'}' fails this check");
    TEST_CHECK(strstr(json, "\"ff_hold_used_matrix\"") != NULL, "must contain ff_hold_used_matrix "
              "somewhere -- the whole point of wiring it through");
    TEST_CHECK(strstr(json, "\"ff_hold_infeasible\"") != NULL, "must contain ff_hold_infeasible");
    TEST_CHECK(strstr(json, "\"ff_membership_change_count\"") != NULL, "must contain ff_membership_change_count");
    TEST_CHECK(strstr(json, "\"bd_ff_hold\"") != NULL, "must contain the M15 B4 duty breakdown's bd_ff_hold");
    TEST_CHECK(strstr(json, "\"bd_coupling_correction\"") != NULL, "must contain bd_coupling_correction");
    TEST_CHECK(strstr(json, "\"bd_pre_clamp_total\"") != NULL, "must contain the derived bd_pre_clamp_total");
    TEST_CHECK(strstr(json, "\"bd_load_cap_boost\"") != NULL, "must contain bd_load_cap_boost -- previously "
              "invisible off-board entirely");
    TEST_CHECK(strstr(json, "\"bd_final_commanded\"") != NULL, "must contain bd_final_commanded");
    TEST_CHECK(strstr(json, "\"relay_starved_s\":-1234567.0") != NULL,
              "must contain relay_starved_s at its worst-case width (HP-02 starvation reporting)");
    TEST_CHECK(strstr(json, "\"tc_lag_corr_c\":-327.68,") != NULL,
              "control JSON carries the sheath-lag correction (raw = actual_c - tc_lag_corr_c)");
    TEST_CHECK(strstr(json, "\"relay_denied_reason\":255") != NULL, "must contain relay_denied_reason");
    /* All 3 zones must actually be present, not just zone 0 before a bail. */
    int zone_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"zone\":")) != NULL; p += 7) zone_objects++;
    TEST_CHECK(zone_objects == 3, "all 3 active zones must be present in the array, not truncated "
              "partway through");
}

static void test_exec_status_json_is_complete_and_well_formed_at_3_zones(void)
{
    TEST_SECTION("append_zone_status_json(control_fields=false) -- the /api/profile_exec shape at "
                 "3 worst-case-width active zones must also be complete and contain both new keys "
                 "(reviewer's own note: this one was already sized correctly, ~1753B against 1920B "
                 "-- checked here in the same test so a future field addition is caught for BOTH "
                 "shapes, not just the one that broke this time)");

    profile_exec_status_t st;
    fill_worst_case_status(&st);

    /* Reproduces profile_exec_status_get_handler()'s zones-array portion --
     * that handler's full header includes run-level/last_run fields this
     * test does not need to reproduce; the truncation risk this fix cares
     * about is entirely inside append_zone_status_json() and its buffer,
     * which this exercises directly at the same per-zone budget, now shared
     * via DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE (dashboard_json.h) rather than
     * a hardcoded duplicate of dashboard_http.c's size expression (item 3,
     * firmware cleanup pass). */
    char json[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
    int n = snprintf(json, sizeof(json), "{");
    size_t o = (size_t)n;
    o = append_zone_status_json(json, sizeof(json), o, &st, false);
    if (o + 1 < sizeof(json)) json[o++] = '}';
    json[o < sizeof(json) ? o : sizeof(json) - 1] = '\0';

    TEST_CHECK(json_looks_complete(json), "the rendered /api/profile_exec JSON must be complete");
    TEST_CHECK(strstr(json, "\"actual_valid\":true,\"tc_lag_corr_cc\":-32768,\"cool_slow\":true,\"relay_on\"") != NULL,
               "exec shape carries the sheath-lag correction in centi-degC at its widest (the page shows measured = actual_c - lag)");
    {
        int hw_objects = 0;
        for (const char *p = json; (p = strstr(p, "\"heatwork\":{\"active\":true,\"cone\":\"05HALF\",\"target_cone\":\"05HALF\",\"pct\":100.0,\"eq_c\":-1234.5,\"next_cone\":\"05HALF\",\"next_pct\":100.0}")) != NULL; p += 20)
            hw_objects++;
        TEST_CHECK(hw_objects == 3, "every zone carries the heatwork object with the documented shape");
        { /* the last cone in the table has no next cone: both next fields are null (the page then shows its plain text) */
            profile_exec_status_t st3;
            fill_worst_case_status(&st3);
            st3.zones[0].heatwork.next_cone = NULL;
            st3.zones[0].heatwork.next_pct = 0.0f;
            char j3[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
            size_t o3 = (size_t)snprintf(j3, sizeof(j3), "{");
            o3 = append_zone_status_json(j3, sizeof(j3), o3, &st3, false);
            TEST_CHECK(strstr(j3, "\"eq_c\":-1234.5,\"next_cone\":null,\"next_pct\":null}") != NULL, "no next cone: next_cone and next_pct are null");
        }
    }
    {   /* j7ride L4: ridethru 6 = mode 2 with the J7 bit: "rt":2 and the "rtj7":1 flag in every zone; an ordinary zone has no flag */
        int rtj7 = 0;
        for (const char *p = json; (p = strstr(p, "\"rt\":2,\"rtf\":-128,\"rtj7\":1")) != NULL; p += 10) rtj7++;
        TEST_CHECK(rtj7 == 3, "j7ride: a J7 ride-through zone carries \"rt\":2 and \"rtj7\":1 (all 3 worst-case zones)");
        profile_exec_status_t st2;
        fill_worst_case_status(&st2);
        for (uint8_t zi = 0; zi < 3; zi++) st2.zones[zi].ridethru = 2u;
        char j2[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
        int n2 = snprintf(j2, sizeof(j2), "{");
        size_t o2 = append_zone_status_json(j2, sizeof(j2), (size_t)n2, &st2, false);
        j2[o2 < sizeof(j2) ? o2 : sizeof(j2) - 1] = '\0';
        TEST_CHECK(strstr(j2, "\"rt\":2") != NULL && strstr(j2, "rtj7") == NULL, "j7ride: an ordinary thermocouple ride-through zone has no rtj7 flag");
        TEST_CHECK(strstr(j2, "rtc") == NULL, "no rtc flag (the time cap was removed)");
        for (uint8_t zi = 0; zi < 3; zi++) st2.zones[zi].ridethru = 9u;
        o2 = append_zone_status_json(j2, sizeof(j2), (size_t)n2, &st2, false);
        j2[o2 < sizeof(j2) ? o2 : sizeof(j2) - 1] = 0;
        TEST_CHECK(strstr(j2, "rtc") == NULL, "a stray bit 8 never emits rtc");
        for (uint8_t zi = 0; zi < 3; zi++) st2.zones[zi].ridethru = 9u; /* g4follow: mode 1 + the cause bit */
        o2 = append_zone_status_json(j2, sizeof(j2), (size_t)n2, &st2, false);
        j2[o2 < sizeof(j2) ? o2 : sizeof(j2) - 1] = 0;
        TEST_CHECK(strstr(j2, "\"rt\":1") != NULL && strstr(j2, "\"rtg4\":1") != NULL && strstr(j2, "rtj7") == NULL, "g4follow: the hand-off zone carries rtg4 and no rtj7");
        for (uint8_t zi = 0; zi < 3; zi++) st2.zones[zi].ridethru = 14u; /* J7 form and the cause: the cause wins, one flag */
        o2 = append_zone_status_json(j2, sizeof(j2), (size_t)n2, &st2, false);
        j2[o2 < sizeof(j2) ? o2 : sizeof(j2) - 1] = 0;
        TEST_CHECK(strstr(j2, "\"rtg4\":1") != NULL && strstr(j2, "rtj7") == NULL, "g4follow: a J7 zone handed off by guard 4 says the guard cause, not the connector");
        for (uint8_t zi = 0; zi < 3; zi++) st2.zones[zi].ridethru = 1u;
        o2 = append_zone_status_json(j2, sizeof(j2), (size_t)n2, &st2, false);
        j2[o2 < sizeof(j2) ? o2 : sizeof(j2) - 1] = 0;
        TEST_CHECK(strstr(j2, "rtg4") == NULL, "g4follow: an ordinary lost-thermocouple ride-through never carries rtg4");
        /* worst case: the cause flag takes the J7 flag's place, same size, so the 192-byte hw_json bound is unchanged */
        for (uint8_t zi = 0; zi < 3; zi++) { st2.zones[zi].ridethru = 10u; st2.zones[zi].ridethru_follow = -128; }
        o2 = append_zone_status_json(j2, sizeof(j2), (size_t)n2, &st2, false);
        j2[o2 < sizeof(j2) ? o2 : sizeof(j2) - 1] = 0;
        TEST_CHECK(strstr(j2, "\"rt\":2,\"rtf\":-128,\"rtg4\":1") != NULL, "g4follow: rtg4 at the widest follow value");
    }
    TEST_CHECK(strstr(json, "\"ff_hold_used_matrix\"") != NULL, "must contain ff_hold_used_matrix");
    TEST_CHECK(strstr(json, "\"ff_hold_infeasible\"") != NULL, "must contain ff_hold_infeasible");
    TEST_CHECK(strstr(json, "\"ff_membership_change_count\"") != NULL, "must contain ff_membership_change_count");
    TEST_CHECK(strstr(json, "\"relay_starved_s\":-1234567.0") != NULL,
              "must contain relay_starved_s at its worst-case width (HP-02 starvation reporting)");
    TEST_CHECK(strstr(json, "\"relay_denied_reason\":255") != NULL, "must contain relay_denied_reason");
    int zone_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"zone\":")) != NULL; p += 7) zone_objects++;
    TEST_CHECK(zone_objects == 3, "all 3 active zones must be present");

    /* PID_EXPANSION_PLAN.md Phase 7a dashboard wiring: firing_stats must be
     * nested inside EVERY zone object, not just appended once at the end --
     * a naive implementation that only formats the last zone's stats (or
     * drops them on truncation) would still pass the "somewhere in the
     * string" check strstr() alone gives. */
    int stats_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"firing_stats\":{")) != NULL; p += 16) stats_objects++;
    TEST_CHECK(stats_objects == 3, "all 3 zones must carry their own nested firing_stats object");
    TEST_CHECK(strstr(json, "\"excluded_sample_count\"") != NULL,
              "excluded_sample_count must be present -- the untrustworthy-run signal an operator "
              "needs to see, not just an internal accumulator");
    TEST_CHECK(strstr(json, "\"iae_normalized\"") != NULL, "must contain iae_normalized");
    TEST_CHECK(strstr(json, "\"mean_error_c\"") != NULL, "must contain mean_error_c");

    /* docs/audits/iter_tune_decision_2026-09-07.md prep: start_temp_c is
     * live-only, present in every zone object, same "not just once at the
     * end" discipline as firing_stats above. */
    int start_temp_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"start_temp_c\":")) != NULL; p += 15) start_temp_objects++;
    TEST_CHECK(start_temp_objects == 3, "all 3 zones must carry start_temp_c");

    /* PID_EXPANSION_PLAN.md sec 7.1/7.4: sustained-lag fields must survive
     * the same worst-case 3-zone render, present in every zone object. */
    int lag_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"ramp_lag_sustained\":")) != NULL; p += 22) lag_objects++;
    TEST_CHECK(lag_objects == 3, "all 3 zones must carry ramp_lag_sustained");
    TEST_CHECK(strstr(json, "\"ramp_lag_held_s\"") != NULL, "must contain ramp_lag_held_s");
    TEST_CHECK(strstr(json, "\"ramp_lag_commanded_rate_c_per_hr\"") != NULL,
              "must contain ramp_lag_commanded_rate_c_per_hr");
    TEST_CHECK(strstr(json, "\"ramp_lag_achieved_rate_c_per_hr\"") != NULL,
              "must contain ramp_lag_achieved_rate_c_per_hr");

    /* PID_EXPANSION_PLAN.md sec 7.3: dwell credit must survive the same
     * worst-case render, present in every zone object. */
    int dwell_credit_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"ramp_dwell_credit_s\":")) != NULL; p += 22) dwell_credit_objects++;
    TEST_CHECK(dwell_credit_objects == 3, "all 3 zones must carry ramp_dwell_credit_s");
}

/* dashboard_format_firing_history_json() -- GET /api/firing_history's body.
 * Same worst-case-render-must-stay-complete discipline as the two tests
 * above, at PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH records x
 * MAX31856_CHANNEL_COUNT active zones each, exercising the real production
 * function (not a reimplementation), same convention as every other test in
 * this file. */
static void fill_worst_case_run_record(profile_firing_run_record_t *rec, uint8_t index)
{
    memset(rec, 0, sizeof(*rec));
    rec->profile_id = index;
    memset(rec->profile_name, 'A', sizeof(rec->profile_name) - 1);
    rec->profile_name[sizeof(rec->profile_name) - 1] = '\0';
    rec->run_started_unix_s = 0xFFFFFFFFu;
    rec->duration_s = 0xFFFFFFFFu;
    rec->zone_mask = 0xFFu;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        profile_firing_zone_record_t *zr = &rec->zones[zi];
        zr->active = true;
        zr->kp = -12.34567f; zr->ki = -12.34567f; zr->kd = -12.34567f; /* "%.5f" worst case */
        profile_exec_zone_status_t tmp;
        fill_worst_case_zone(&tmp, zi);
        zr->stats = tmp.firing_stats;
    }
}

static void test_firing_history_json_is_complete_and_well_formed_at_full_depth(void)
{
    TEST_SECTION("dashboard_format_firing_history_json() -- PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH "
                 "worst-case-width records at 3 active zones each must produce a COMPLETE, balanced "
                 "JSON document, every record and every zone present");

    profile_firing_run_record_t records[PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH];
    for (size_t i = 0; i < PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH; i++) {
        fill_worst_case_run_record(&records[i], (uint8_t)i);
    }

    const size_t json_cap = 64 + PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH * (160 + MAX31856_CHANNEL_COUNT * 600);
    char *json = malloc(json_cap);
    TEST_CHECK(json != NULL, "malloc must succeed on a host with plenty of heap");
    if (json == NULL) return;

    size_t o = dashboard_format_firing_history_json(json, json_cap, 7, records,
                                                     PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH);
    TEST_CHECK(o == strlen(json), "the returned offset must match the actual rendered length");
    TEST_CHECK(json_looks_complete(json), "the rendered /api/firing_history JSON must be a complete, "
              "balanced object");

    int record_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"profile_name\":")) != NULL; p += 15) record_objects++;
    TEST_CHECK(record_objects == PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH,
              "all 5 records must be present, not truncated partway through");

    int zone_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"zone\":")) != NULL; p += 7) zone_objects++;
    TEST_CHECK(zone_objects == PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH * MAX31856_CHANNEL_COUNT,
              "every zone of every record must be present (5 records x 3 zones)");

    TEST_CHECK(strstr(json, "\"kp\":-12.34567") != NULL, "kp must round-trip at its worst-case width");
    TEST_CHECK(strstr(json, "\"excluded_sample_count\"") != NULL, "excluded_sample_count must be present here too");

    free(json);

    /* Sanity: an empty history (never-run profile) must still be a valid,
     * complete document with an empty records array -- not an error, not a
     * truncated one. */
    char empty_json[64];
    size_t eo = dashboard_format_firing_history_json(empty_json, sizeof(empty_json), 9, NULL, 0);
    TEST_CHECK(json_looks_complete(empty_json), "zero records must still render a complete JSON object");
    TEST_CHECK(strstr(empty_json, "\"records\":[]") != NULL, "zero records must render an empty array, "
              "not an open one");
    (void)eo;

    /* Truncation case: a buffer far too small for even one worst-case
     * record must still close every array/object it opened. */
    char tiny[80];
    size_t to = dashboard_format_firing_history_json(tiny, sizeof(tiny), 3, records, 1);
    TEST_CHECK(json_looks_complete(tiny), "a truncated firing_history render must still be complete, "
              "balanced JSON -- the same truncation discipline append_zone_status_json() already has");
    (void)to;
}

static void test_json_escape_doubles_every_quote_and_backslash(void)
{
    TEST_SECTION("json_escape() -- sanity: every '\"'/'\\\\' is escaped, output always NUL-terminated, "
                 "truncates rather than overflows a too-small destination");
    char out[8];
    json_escape("ab\"c", out, sizeof(out));
    TEST_CHECK(strcmp(out, "ab\\\"c") == 0, "a single quote must become \\\"");
    char tiny[3];
    json_escape("\"\"\"\"\"", tiny, sizeof(tiny)); /* must not overflow a 3-byte destination */
    TEST_CHECK(strlen(tiny) < sizeof(tiny), "must truncate, never overflow, a too-small buffer");
}

/* F5 (WEB_UI_XSS_AUDIT_2026-10-09): control bytes must become \u00XX, never ride raw. */
static void test_json_escape_control_bytes(void)
{
    TEST_SECTION("json_escape() -- control bytes and DEL are \\u00XX-escaped, truncation never splits an escape");
    char out[32];
    json_escape("a\nb\x01" "c\x7f", out, sizeof(out));
    TEST_CHECK(strcmp(out, "a\\u000ab\\u0001c\\u007f") == 0, "newline, 0x01 and DEL escaped");
    char tiny[8];
    json_escape("\x01\x01", tiny, sizeof(tiny));
    TEST_CHECK(strcmp(tiny, "\\u0001") == 0, "second escape does not fit: dropped whole, not half-written");
    for (const char *q = out; *q; q++) {
        TEST_CHECK((unsigned char)*q >= 0x20 && (unsigned char)*q != 0x7f, "no raw control byte in output");
    }
}

/* Item 2, firmware cleanup pass: truncation used to bail silently -- the
 * array was left open, and the caller's own trailing '}' turned that into
 * unparseable JSON served with HTTP 200 and no error anywhere. Proves the
 * fix two ways: (1) the rendered document is still complete/balanced even
 * when the buffer is deliberately far too small to hold every zone, and
 * (2) the truncation is actually SIGNALLED (ESP_LOGE, counted here via
 * stubs/esp_log.h's g_esp_loge_calls spy) rather than silent. Negative-tested
 * by hand against a reverted copy of append_zone_status_json() (the "return o"
 * bail with no goto/log) before this was written into the file -- see the
 * firmware cleanup report for the quoted FAIL output; not re-run here since
 * this file always exercises the current, fixed production function. */
/* Spare-relay WP-3: the trailing "aux" array of /api/profile_exec. */
static void test_exec_status_json_carries_aux_array(void)
{
    TEST_SECTION("append_zone_status_json(control_fields=false) -- the aux array lists exactly the "
                 "claimed aux outputs, fits the buffer beside 3 worst-case zones, and is absent "
                 "from the /api/control shape");

    char *json = malloc(DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE);
    TEST_CHECK(json != NULL, "malloc must succeed");
    if (json == NULL) return;

    /* Worst case: all 4 aux claimed next to 3 worst-case zones. */
    profile_exec_status_t st;
    fill_worst_case_status(&st);
    size_t o = (size_t)snprintf(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "{");
    o = append_zone_status_json(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, o, &st, false);
    if (o + 1 < DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE) json[o++] = '}';
    json[o < DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE ? o : DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE - 1] = '\0';
    TEST_CHECK(json_looks_complete(json), "3 worst-case zones + 4 aux must render complete JSON");
    int aux_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"relay\":")) != NULL; p += 8) aux_objects++;
    TEST_CHECK(aux_objects == 4, "all 4 claimed aux must be present");
    TEST_CHECK(strstr(json, "\"relay\":4,\"commanded_on\":false,\"actuated_on\":false,\"rule_reason\":255,\"on_time_s\":4294967295,\"switch_count\":4294967295}]") != NULL,
              "the last aux object must be intact and close the array");

    /* Mixed: only aux 2 (index 1) claimed, ON, reason NONE. */
    memset(&st, 0, sizeof(st));
    st.aux[1].claimed = true;
    st.aux[1].commanded_on = true;
    st.aux[1].actuated_on = true;
    st.aux[1].on_time_s = 42;
    st.aux[1].switch_count = 2;
    o = (size_t)snprintf(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "{");
    o = append_zone_status_json(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, o, &st, false);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json), "single-aux render must be complete JSON");
    TEST_CHECK(strstr(json, "\"aux\":[{\"relay\":2,\"commanded_on\":true,\"actuated_on\":true,"
                            "\"rule_reason\":0,\"on_time_s\":42,\"switch_count\":2}]") != NULL,
              "only the claimed aux is listed, 1-based relay number, true values");

    /* Nothing claimed: empty array. */
    memset(&st, 0, sizeof(st));
    o = (size_t)snprintf(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "{");
    o = append_zone_status_json(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, o, &st, false);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(strstr(json, "\"aux\":[]") != NULL, "no claimed aux -> empty array");

    /* /api/control shape does not carry it. */
    fill_worst_case_status(&st);
    o = (size_t)snprintf(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "{");
    o = append_zone_status_json(json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, o, &st, true);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(strstr(json, "\"aux\":") == NULL, "control_fields=true must not render aux");
    free(json);
}

static void test_truncation_is_logged_and_still_produces_valid_json(void)
{
    TEST_SECTION("append_zone_status_json() -- a buffer far too small for even one zone must still "
                 "yield complete, balanced JSON (the array gets closed even on truncation) AND must "
                 "signal the truncation via ESP_LOGE, not fail silently");

    profile_exec_status_t st;
    fill_worst_case_status(&st);

    /* Deliberately tiny: room for the "{" header and "\"zones\":[" but not
     * even one full worst-case zone object. */
    char json[48];
    int n = snprintf(json, sizeof(json), "{");
    size_t o = (size_t)n;
    g_esp_loge_calls = 0;
    o = append_zone_status_json(json, sizeof(json), o, &st, false);
    if (o + 1 < sizeof(json)) json[o++] = '}';
    json[o < sizeof(json) ? o : sizeof(json) - 1] = '\0';

    TEST_CHECK(json_looks_complete(json), "a truncated render must still be complete/balanced JSON, "
              "not an unterminated 'zones' array followed by a bare '}'");
    TEST_CHECK(g_esp_loge_calls >= 1, "truncation must be logged (ESP_LOGE), not silent -- the exact "
              "defect this fix removes: HTTP 200 with invalid JSON and no error anywhere");

    /* Sanity: this buffer really did truncate (didn't just happen to fit) --
     * otherwise the checks above would be vacuous. */
    int zone_objects = 0;
    for (const char *p = json; (p = strstr(p, "\"zone\":")) != NULL; p += 7) zone_objects++;
    TEST_CHECK(zone_objects < 3, "test setup sanity: the buffer must actually be too small to hold "
              "all 3 worst-case zones, or this test cannot tell the fix from a no-op");
}

/* Coordinator review, 2026-08-31: autotune_matrix_get_handler()'s RGA block
 * used to do `o += snprintf(json+o, json_cap-o, ...)` with no re-clamp after
 * the cells loop's single clamp -- snprintf returns the WOULD-BE length even
 * when truncated, so a long enough chain of appends can walk `o` past
 * `json_cap`, and the next call's `json_cap - o` then wraps a size_t into a
 * huge value and writes out of bounds. Unreachable at today's
 * MAX31856_CHANNEL_COUNT (json_cap comfortably covers the RGA block's real
 * output), but that handler lives in dashboard_http.c, which cannot compile
 * on the host (see this file's own header comment) -- so the fix moved into
 * json_append_clamped() (dashboard_json.c), the ONE place both the handler
 * and this test call, and this test proves the general property directly:
 * an arbitrarily long chain of appends into a deliberately tiny buffer can
 * NEVER push the returned offset past `cap - 1`, however many more calls a
 * future channel-count/zone-count increase adds. A one-byte canary placed
 * immediately after the buffer detects the exact out-of-bounds write the
 * old unclamped pattern could produce; if this regresses to the unclamped
 * pattern, the canary gets overwritten and this test fails. */
static void test_json_append_clamped_never_walks_past_cap(void)
{
    TEST_SECTION("json_append_clamped() -- a long chain of appends into a too-small buffer must never "
                 "push the offset past cap-1, however many calls follow (the RGA-block heap-overflow "
                 "class, generalized past today's MAX31856_CHANNEL_COUNT)");

    /* +1 canary byte the real buffer must never reach, whatever `o` does. */
    char buf[17];
    buf[16] = (char)0xAA;
    const size_t cap = 16;

    size_t o = 0;
    o = json_append_clamped(buf, cap, o, "{\"zone_count\":%u,\"cells\":[", 3u);
    TEST_CHECK(o <= cap - 1, "offset must never exceed cap-1 after the very first oversized append");

    /* Simulate a MUCH larger n/zone_count than today's 3 -- e.g. an 8-zone
     * board -- by chaining far more appends than this 16-byte buffer could
     * ever hold, exactly the shape autotune_matrix_get_handler's cells/RGA
     * loops produce. */
    for (int i = 0; i < 200; i++) {
        o = json_append_clamped(buf, cap, o, "{\"i\":%u,\"j\":%u,\"valid\":true,\"k\":%.3f}", i, i,
                                (double)i);
        TEST_CHECK(o <= cap - 1, "offset must stay <= cap-1 after every single append in a long chain, "
                  "not just the first or last one");
    }
    o = json_append_clamped(buf, cap, o, "]}");
    TEST_CHECK(o <= cap - 1, "the final append must also respect the clamp");
    TEST_CHECK(buf[16] == (char)0xAA, "the canary byte immediately past the buffer must be untouched -- "
              "this is the exact byte the old unclamped `o += snprintf(...)` pattern could corrupt once "
              "`cap - o` wrapped");
}

/* dashboard_http.c's httpd_worker stack-overflow fix (64B free of 8192
 * measured live, 2026-08-31): profile_exec_status_get_handler() and
 * control_status_get_handler() now malloc() DASHBOARD_JSON_PROFILE_EXEC_
 * BUF_SIZE / DASHBOARD_JSON_CONTROL_BUF_SIZE off the HEAP instead of
 * declaring `char json[...]` on the stack -- same buffer size, same macro,
 * only WHERE the bytes live changed. This proves that move didn't
 * accidentally shrink the usable capacity (an off-by-one in a malloc(cap)
 * vs. a `char json[cap]` would show up here as the render silently no
 * longer fitting all 3 worst-case zones) and that a malloc'd buffer renders
 * byte-for-byte the same complete, balanced JSON the stack version did. */
static void test_heap_allocated_worst_case_render_matches_stack_sizing(void)
{
    TEST_SECTION("malloc(DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE)/malloc(DASHBOARD_JSON_CONTROL_BUF_SIZE) "
                 "-- the heap-allocated buffers the real handlers now use must still hold the full "
                 "3-zone worst case, exactly like the stack-sized test above");

    profile_exec_status_t st;
    fill_worst_case_status(&st);

    char *pe_json = malloc(DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE);
    TEST_CHECK(pe_json != NULL, "malloc(DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE) must succeed on a host "
              "with plenty of heap -- a NULL here would be a test-environment problem, not the fix");
    if (pe_json != NULL) {
        int n = snprintf(pe_json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "{");
        size_t o = (size_t)n;
        o = append_zone_status_json(pe_json, DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, o, &st, false);
        if (o + 1 < DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE) pe_json[o++] = '}';
        pe_json[o < DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE ? o : DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE - 1] = '\0';
        TEST_CHECK(json_looks_complete(pe_json), "the heap-rendered /api/profile_exec JSON must be complete");
        int zone_objects = 0;
        for (const char *p = pe_json; (p = strstr(p, "\"zone\":")) != NULL; p += 7) zone_objects++;
        TEST_CHECK(zone_objects == 3, "all 3 active zones must fit in the heap buffer, same as the "
                  "stack-sized version");
        free(pe_json);
    }

    char *ctl_json = malloc(DASHBOARD_JSON_CONTROL_BUF_SIZE);
    TEST_CHECK(ctl_json != NULL, "malloc(DASHBOARD_JSON_CONTROL_BUF_SIZE) must succeed on a host "
              "with plenty of heap");
    if (ctl_json != NULL) {
        int n = snprintf(ctl_json, DASHBOARD_JSON_CONTROL_BUF_SIZE,
            "{\"state\":\"%s\",\"zone_mask\":%u,\"target_c\":%.2f,\"ramp_lock_held\":%s,"
            "\"ramp_lock_lagging_mask\":%u,",
            "running", 255, -1234.56, "false", 255);
        size_t o = (n < 0 || (size_t)n >= DASHBOARD_JSON_CONTROL_BUF_SIZE)
                       ? DASHBOARD_JSON_CONTROL_BUF_SIZE - 1
                       : (size_t)n;
        o = append_zone_status_json(ctl_json, DASHBOARD_JSON_CONTROL_BUF_SIZE, o, &st, true);
        if (o + 1 < DASHBOARD_JSON_CONTROL_BUF_SIZE) ctl_json[o++] = '}';
        ctl_json[o < DASHBOARD_JSON_CONTROL_BUF_SIZE ? o : DASHBOARD_JSON_CONTROL_BUF_SIZE - 1] = '\0';
        TEST_CHECK(json_looks_complete(ctl_json), "the heap-rendered /api/control JSON must be complete");
        int zone_objects = 0;
        for (const char *p = ctl_json; (p = strstr(p, "\"zone\":")) != NULL; p += 7) zone_objects++;
        TEST_CHECK(zone_objects == 3, "all 3 active zones must fit in the heap buffer");
        free(ctl_json);
    }
}

// Task B: the probe and identify STEPPING sub-phases were previously
// indistinguishable on the wire -- both report state=="stepping" (see
// autotune_state_name() above, deliberately unchanged: PcTools and this
// page's own captured .jsonl fixtures match that string literally). The new
// "sub_phase" field is what a client uses instead. Proves all three cases:
// probing, identifying, and "no sub-phase" (a plain/relay run, or any state
// other than STEPPING) -- the last one guards against a field that reads
// "probe" by leftover memory rather than genuine absence.
static void test_autotune_status_json_reports_sub_phase_distinctly(void)
{
    TEST_SECTION("dashboard_format_autotune_status_json() -- \"sub_phase\" distinguishes target mode's "
                 "probe and identify STEPPING sub-phases, without touching the wire-compatible \"state\" "
                 "string");
    autotune_engine_status_t st;
    char json[2048];

    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_STEPPING;
    st.target_mode = true;
    st.probe_phase = true;
    dashboard_format_autotune_status_json(json, sizeof(json), &st);
    TEST_CHECK(strstr(json, "\"state\":\"stepping\"") != NULL, "state must still read \"stepping\" -- "
              "wire compatibility with PcTools/main_page.html is not touched");
    TEST_CHECK(strstr(json, "\"sub_phase\":\"probe\"") != NULL, "PHASE 1 (probe) must report sub_phase=probe");

    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_STEPPING;
    st.target_mode = true;
    st.probe_phase = false;
    dashboard_format_autotune_status_json(json, sizeof(json), &st);
    TEST_CHECK(strstr(json, "\"sub_phase\":\"identify\"") != NULL,
              "PHASE 2 (identify) must report sub_phase=identify, distinctly from probe");

    // Negative control: a plain (non-target-mode) STEPPING run has no
    // sub-phase at all -- must read "", not stale/garbage "probe" or
    // "identify" from probe_phase's zero-initialized value happening to
    // match one of the two branches by accident.
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_STEPPING;
    st.target_mode = false;
    st.probe_phase = false;
    dashboard_format_autotune_status_json(json, sizeof(json), &st);
    TEST_CHECK(strstr(json, "\"sub_phase\":\"\"") != NULL,
              "a plain duty-based run must report sub_phase as an empty string, not a stale probe/identify "
              "label");

    // Negative control: target_mode still true, but no longer STEPPING
    // (e.g. DONE) -- sub_phase must clear even though target_mode/probe_
    // phase fields could still carry meaningful values for other purposes.
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_DONE;
    st.target_mode = true;
    st.probe_phase = false;
    dashboard_format_autotune_status_json(json, sizeof(json), &st);
    TEST_CHECK(strstr(json, "\"sub_phase\":\"\"") != NULL,
              "sub_phase must read empty outside STEPPING, even for a target-mode run that just finished");
}

// C2 (owner 2026-12-13): the relay plant-model status fields.
static void test_autotune_status_json_reports_relay_model_fields(void)
{
    TEST_SECTION("dashboard_format_autotune_status_json() -- relay_model_ok / relay_model_needs_confirm / relay_t0_c / "
                 "relay_model_note, finite even before T0 exists");
    autotune_engine_status_t st;
    char json[2048];
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_DONE;
    st.method = AUTOTUNE_METHOD_RELAY;
    st.relay_model_ok = true;
    st.relay_model_needs_confirm = true;
    st.relay_t0_c = 63.0f;
    snprintf(st.relay_model_note, sizeof(st.relay_model_note), "kiln started at 63C (above 40C); model not saved unless confirmed");
    dashboard_format_autotune_status_json(json, sizeof(json), &st);
    TEST_CHECK(strstr(json, "\"relay_model_ok\":true") && strstr(json, "\"relay_model_needs_confirm\":true") &&
                   strstr(json, "\"relay_t0_c\":63.0") && strstr(json, "\"relay_model_max_start_c\":40.0") &&
                   strstr(json, "model not saved unless confirmed"),
               "model ok + needs confirm + T0 + cut + note are on the wire");
    memset(&st, 0, sizeof(st));
    st.relay_t0_c = NAN;
    dashboard_format_autotune_status_json(json, sizeof(json), &st);
    TEST_CHECK(strstr(json, "nan") == NULL && strstr(json, "\"relay_model_ok\":false") && strstr(json, "\"relay_t0_c\":0.0"),
               "an unset T0 (NaN) is written as 0.0, never a bare nan");
}

// /api/autotune worst case: every free-text field at full length and made of quotes (each escapes to two bytes),
// every number at its widest. Must fit DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE, the cap the handler allocates, and still
// end as a closed document.
static void test_autotune_status_json_worst_case_fits_buffer(void)
{
    TEST_SECTION("dashboard_format_autotune_status_json() -- worst-case render fits DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE");
    static autotune_engine_status_t st;
    static char json[4096];
    memset(&st, 0, sizeof(st));
    st.state = AUTOTUNE_ENGINE_ABORTED;
    st.method = AUTOTUNE_METHOD_RELAY;
    st.zone_index = 7; st.elapsed_s = 4294967295u; st.sample_count = 65535u;
    st.actual_c = -1234.56f; st.actual_valid = true; st.duty = 1.0f;
    memset(st.abort_reason, '"', sizeof(st.abort_reason) - 1);
    memset(st.relay.invalid_reason, '"', sizeof(st.relay.invalid_reason) - 1);
    memset(st.proposed_gains.refusal_reason, '"', sizeof(st.proposed_gains.refusal_reason) - 1);
    memset(st.relay_model_note, '"', sizeof(st.relay_model_note) - 1);
    st.model.valid = st.model.settled = st.model.extrapolation_converged = st.model.tau_consistent_with_gain = true;
    st.model.k_gain_c_per_duty = -99999.999f; st.model.tau_s = -99999.9f; st.model.dead_time_s = -99999.9f;
    st.model.baseline_c = st.model.final_c = st.model.raw_rise_c = st.model.rise_inf_c = -1234.56f;
    st.step_ambient_c = -1234.56f;
    st.proposed_gains.kp = st.proposed_gains.ki = st.proposed_gains.kd = -99999.99999f;
    st.predicted_max_ramp_c_per_hr = -99999.9f;
    st.relay_setpoint_c = -1234.5f; st.relay_amplitude_duty = -1.0f; st.relay_hysteresis_c = -20.0f;
    st.relay_cycles_seen = st.relay_cycles_target = 65535u;
    st.relay.valid = true; st.relay.ku = -99999.99999f; st.relay.tu_s = -99999.9f; st.relay.amplitude_c = -1234.56f;
    st.relay.cycles_used = -2147483647;
    st.relay_model_ok = st.relay_model_needs_confirm = true; st.relay_t0_c = -1234.5f;
    st.external_write_reserved = true; st.external_write_reserved_zone = 255;
    int n = dashboard_format_autotune_status_json(json, sizeof(json), &st);
    printf("  /api/autotune worst case: %d of %d bytes\n", n, (int)DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE);
    TEST_CHECK(n > 0 && n < (int)DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE, "worst-case document fits the handler's buffer with the NUL");
    TEST_CHECK(n > 2 && json[n - 1] == '}' && json[n - 2] == '"', "and is closed (the escaped note is the last field)");
    char small[256];
    int n2 = dashboard_format_autotune_status_json(small, sizeof(small), &st);
    TEST_CHECK(n2 > 0 && strlen(small) < sizeof(small), "a too-small buffer is truncated safely, never overrun");
}

// ---------------------------------------------------------------------------
// GET /api/status worst-case render -- opus review, "the ~100B headroom
// figure everyone has been reasoning from was a one-off manual measurement,
// not a check". status_get_handler() itself (dashboard_http.c) cannot be
// host-tested directly (that file #includes lvgl_port.h at file scope --
// see this file's own top comment / dashboard_json.h's DASHBOARD_JSON_
// STATUS_BUF_SIZE comment), so this mirrors its APPEND sequence field by
// field, using the SAME literal format strings dashboard_http.c's
// status_get_handler() uses (copy them back in sync by hand if that
// handler's field list ever changes -- there is no other seam) and, where
// the handler calls a real shared helper (json_escape(), safety_trip_
// words_short/_cause/_remedy/_cause_numbered(), safety_fault_source_
// words()), THIS test calls that same real, production function rather
// than reimplementing its output -- only the plain %-format fields (counter
// widths, bool literals) are hand-picked worst-case literals, matching this
// project's own documented sizing method (dashboard_http.c's
// status_get_handler() doc comment: "a standalone harness mirroring this
// file's own APPEND macro against every field above at its documented
// worst width").
//
// worst_of_all_reasons() finds the actual longest output any of these
// functions can produce over every reason code, rather than hand-counting
// characters in a table entry that can silently grow past whatever was
// counted by hand.
static uint8_t worst_of_all_reasons(const char *(*fn)(uint8_t), size_t *out_len)
{
    uint8_t best = 0;
    size_t best_len = 0;
    for (int r = 0; r <= 255; r++) {
        size_t l = strlen(fn((uint8_t)r));
        if (l > best_len) { best_len = l; best = (uint8_t)r; }
    }
    if (out_len) *out_len = best_len;
    return best;
}

#define STATUS_APPEND(...)                                                                          \
    do {                                                                                             \
        int n_ = snprintf(json + o, cap - o, __VA_ARGS__);                                           \
        if (n_ < 0 || (size_t)n_ >= cap - o) { return false; }                                        \
        o += (size_t)n_;                                                                              \
    } while (0)

/* Renders the worst-case /api/status body into json[cap]. Returns false
 * (mirroring status_get_handler()'s own `goto truncated`) the instant any
 * one field would not fit -- never writes a partial/invalid document past
 * that point, same discipline the real handler has. `extra_field` appends
 * one more plausible field (same shape as the flush_last_us/flush_max_us/
 * flush_count trio DISPLAY_ST7796_PLAN.md 9.1 actually added) AFTER every
 * other field, to prove the field-creep failure mode: a real field added
 * without re-running this sizing check. */
static bool render_worst_case_status_json(char *json, size_t cap, size_t channel_count,
                                          bool extra_field, size_t *out_len)
{
    size_t o = 0;

    STATUS_APPEND("{\"io_ready\":%s", "true");

    /* relays: KILN_IO_RELAY_COUNT objects, "false" (5 chars) is wider than
     * "true" (4) for the worst case. */
    STATUS_APPEND(",\"relays\":[");
    for (uint8_t relay = 1; relay <= KILN_IO_RELAY_COUNT; relay++) {
        STATUS_APPEND("%s{\"relay\":%u,\"on\":%s}", relay == 1 ? "" : ",", relay, "false");
    }
    STATUS_APPEND("]");
    STATUS_APPEND(",\"io_read_failed\":true");

    /* Spare-relay WP-6: the REAL dashboard_json_append_aux() (not a copy), worst
     * case = all 4 enabled, unclaimed and ON ("manual" is the widest source
     * and needs ON, "true"+"manual" beats "false"+"rule"/"off"). */
    if (!dashboard_json_append_aux(json, cap, &o, 0x0Fu, 0x00u, 0x0Fu)) { return false; }

    STATUS_APPEND(",\"relay_cycles\":[");
    for (uint8_t r = 0; r < KILN_IO_RELAY_COUNT; r++) {
        STATUS_APPEND("%s%lu", r == 0 ? "" : ",", (unsigned long)0xFFFFFFFFu);
    }
    STATUS_APPEND("]");

    /* RELAY_LIFE_BUDGET.md -- opus review finding: this mirror
     * had never been updated for relay_life[]/relay_life_tier, so the
     * headroom assertion below was vacuous. Widths match dashboard_json.h's
     * DASHBOARD_JSON_STATUS_BUF_SIZE comment's own worst-case entry: type
     * "contactor" (9 chars, widest of contactor/mercury/ssr), cycles/rated
     * at uint32 widest, percent at the widest %.2f this codebase's own
     * relay_cycles_budget() can currently produce through relay_cycles_
     * set_type()'s only live caller (rated_override always 0, so rated comes
     * from the type table -- RELAY_RATED_LIFE_CONTACTOR=100000 -- giving
     * cycles=4294967295 a percent of ~4294967.30; rated is still rendered at
     * its full uint32 width below since relay_cycles_set_type()'s signature
     * allows a nonzero override even though nothing calls it with one today,
     * so this stays a real bound rather than one tied to today's callers),
     * tier "error" (5 chars, widest of none/warn/error). */
    STATUS_APPEND(",\"relay_life\":[");
    for (uint8_t r = 0; r < RELAY_CYCLES_COUNT; r++) {
        STATUS_APPEND(
            "%s{\"relay\":%u,\"type\":\"%s\",\"cycles\":%lu,\"rated\":%s,\"percent\":%s,\"tier\":\"%s\"}",
            r == 0 ? "" : ",", 4u, "contactor", (unsigned long)0xFFFFFFFFu, "4294967295",
            "4294967.30", "error");
    }
    STATUS_APPEND("]");
    STATUS_APPEND(",\"relay_life_tier\":\"%s\"", "error");

    STATUS_APPEND(",\"thermo_ready\":%s", "true");
    STATUS_APPEND(",\"thermo_spi_wedged\":%s", "true");
    STATUS_APPEND(",\"flush_last_us\":%u,\"flush_max_us\":%u,\"flush_count\":%u",
                  0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu);

    STATUS_APPEND(",\"channels\":[");
    for (size_t i = 0; i < channel_count; i++) {
        STATUS_APPEND(
            "%s{\"channel\":%u,\"temp_c\":%s,\"cj_c\":%s,\"valid\":%s,\"fault_status\":%u,"
            "\"spi_failed\":%s,\"stale\":%s,\"age_ms\":%s%s}",
            i == 0 ? "" : ",", 255u, "-1234.56", "-1234.56", "false", 255u, "false", "false",
            "4294967295", ",\"unassigned\":true");
    }
    STATUS_APPEND("]");

    STATUS_APPEND(",\"safety_ready\":%s", "false");
    STATUS_APPEND(",\"zones_config_valid\":%s", "false");

    /* Pre-existing gap found 2026-09-22 while adding the two S1/S8 fields
     * below: safety_tc_reconfig_gave_up (2026-09-16) is emitted UNCONDITIONALLY
     * on the main status endpoint (dashboard_status_http.c) right here but was
     * never added to this mirror -- backfilled now rather than left short next
     * to the two new fields immediately below it. */
    STATUS_APPEND(",\"safety_tc_reconfig_gave_up\":%s", "false");
    /* 2026-09-22: S1/S8 ship disabled-by-zero, surfaced on the main status
     * endpoint too (dashboard_status_http.c, same site as
     * safety_tc_reconfig_gave_up just above). "true" is the same length as
     * "false" minus one char either way is fine here -- these are plain
     * booleans, worst case is "false" (5 bytes, one longer than "true"). */
    STATUS_APPEND(",\"safety_s1_abs_max_disabled\":%s", "false");
    STATUS_APPEND(",\"safety_s8_rate_guard_disabled\":%s", "false");
    /* 2026-09-23: same "main status endpoint too" convention as the two
     * fields just above, for SaftyFW's config_store_write_volatile()
     * RAM-only-install tracking (dashboard_status_http.c). "false" is again
     * the wider boolean rendering. */
    STATUS_APPEND(",\"config_volatile_dirty\":%s", "false");

    STATUS_APPEND(",\"safety_temp_c\":%.2f", -1234.56);
    /* Emitted UNCONDITIONALLY by dashboard_status_http.c and missing from this
     * mirror entirely until the 2026-09-16 review -- "false" is the wider of
     * the two boolean renderings, so it is the worst case. */
    STATUS_APPEND(",\"safety_tc_is_separate_sensor\":%s", "false");
    STATUS_APPEND(",\"enclosure_temp_c\":%.2f", -1234.56);
    STATUS_APPEND(",\"power_w\":%.1f", -1234.5);

    STATUS_APPEND(",\"ct_current_a\":[");
    for (unsigned ci = 0; ci < 3; ci++) {
        STATUS_APPEND("%s%.3f", ci == 0 ? "" : ",", -1234.567);
    }
    STATUS_APPEND("]");

    /* LINK_PROTOCOL.md Frame E, 2026-09-06 -- raw ADC counts, missing from
     * this mirror entirely until the opus review caught it. uint16_t widest
     * is 65535 (5 digits), 3 channels comma-joined. */
    STATUS_APPEND(",\"ct_counts\":%s", "[");
    for (unsigned ci = 0; ci < 3; ci++) {
        STATUS_APPEND("%s%u", ci == 0 ? "" : ",", 65535u);
    }
    STATUS_APPEND("]");

    /* CT_COMMISSIONING_PLAN.md step 4 -- real-amps display. "per_zone" (8
     * chars) is the worst case of the two topology strings, wider than
     * "summed" (6). */
    STATUS_APPEND(",\"ct_topology\":\"%s\"", "per_zone");
    STATUS_APPEND(",\"ct_fitted\":[");
    for (unsigned ci = 0; ci < 3; ci++) {
        STATUS_APPEND("%s%s", ci == 0 ? "" : ",", "false");
    }
    STATUS_APPEND("]");
    /* null is wider than any real zone index (0..4, one digit). */
    STATUS_APPEND(",\"ct_summed_attrib_zone\":%s", "null");

    STATUS_APPEND(",\"safety_relay_energized\":%s", "false");
    STATUS_APPEND(",\"safety_heating_enabled\":%s", "false");
    STATUS_APPEND(",\"safety_tripped\":%s", "false");
    STATUS_APPEND(",\"heat_block_sources\":%lu", (unsigned long)0xFFFFFFFFu);
    {
        char hb_words[160];
        STATUS_APPEND(",\"heat_block_sources_words\":\"%s\"",
                      safety_fault_source_words(0x3Fu, hb_words, sizeof(hb_words)));
    }
    STATUS_APPEND(",\"zone_blocked_mask\":%u", 255u);

    STATUS_APPEND(",\"self_protocol_version\":%u", 65535u);
    STATUS_APPEND(",\"link_version_known\":%s", "true");
    STATUS_APPEND(",\"link_version_compatible\":%s", "false");
    STATUS_APPEND(",\"peer_protocol_version\":%u", 65535u);
    STATUS_APPEND(",\"drdy_provider\":%s", "false");
    STATUS_APPEND(",\"j7_ride_ready\":%s", "false");

    STATUS_APPEND(",\"diag_ever_received\":%s", "true");
    {
        size_t wlen;
        uint8_t reason = worst_of_all_reasons(safety_trip_words_short, &wlen);
        STATUS_APPEND(",\"diag_trip_reason\":%u", 255u);
        STATUS_APPEND(",\"diag_trip_reason_words\":\"%s\"", safety_trip_words_short(reason));
        uint8_t reason_cause = worst_of_all_reasons(safety_trip_words_cause, &wlen);
        STATUS_APPEND(",\"diag_trip_reason_cause\":\"%s\"", safety_trip_words_cause(reason_cause));
        uint8_t reason_remedy = worst_of_all_reasons(safety_trip_words_remedy, &wlen);
        STATUS_APPEND(",\"diag_trip_reason_remedy\":\"%s\"", safety_trip_words_remedy(reason_remedy));
        STATUS_APPEND(",\"diag_warn_mask\":%u", 65535u);
        STATUS_APPEND(",\"diag_trip_mask\":%u", 65535u);
        STATUS_APPEND(",\"diag_state\":%u", 255u);
        STATUS_APPEND(",\"trip_is_test\":%s", "false");
        /* 2026-09-16: this mirror models the DEFAULT /api/status document.
         * diag_boot_reason and the three link frame counters
         * (diag_context_frames_ok/_bad, diag_tx_frames_dropped) are no longer
         * part of it -- they moved to the small ?diag=1 document -- and
         * diag_boot_stack_overflow/_malloc_failed/_assert_failed were removed
         * from the firmware outright. That is what bounds this document: the
         * honest render of the old field list was 5353 bytes against a
         * 5248-byte buffer. If any of them is ever served from the default
         * document again, it MUST be added back here in the same breath, or
         * this file goes back to reporting headroom the firmware does not
         * have. */
        STATUS_APPEND(",\"diag_age_ms\":%u", 65535u);
        STATUS_APPEND(",\"diag_context_age_100ms\":%u", 255u);
    }

    STATUS_APPEND(",\"trip_event_ever_received\":%s", "true");
    {
        size_t wlen;
        uint8_t reason = worst_of_all_reasons(safety_trip_words_short, &wlen);
        STATUS_APPEND(",\"trip_reason\":%u", 255u);
        STATUS_APPEND(",\"trip_reason_words\":\"%s\"", safety_trip_words_short(reason));
        {
            /* Real safety_trip_words_cause_numbered(), pathological float
             * magnitude on every numbered field it can carry (this header's
             * own comment: "%.2f of 1e38 is ~45 chars") -- brute-forced
             * over every reason code for the actual longest sentence this
             * function can produce, same worst_of_all_reasons() discipline
             * as the plain tables above. */
            char cause_buf[320];
            size_t best_len = 0;
            uint8_t best_reason = 0;
            char best_buf[320];
            for (int r = 0; r <= 255; r++) {
                const float huge3[3] = { -1e38f, -1e38f, -1e38f };
                safety_trip_words_cause_numbered((uint8_t)r, -1e38f, -1e38f, huge3, 254u,
                                                 cause_buf, sizeof(cause_buf));
                size_t l = strlen(cause_buf);
                if (l > best_len) { best_len = l; best_reason = (uint8_t)r; memcpy(best_buf, cause_buf, l + 1); }
            }
            (void)best_reason;
            STATUS_APPEND(",\"trip_reason_cause\":\"%s\"", best_buf);
        }
        uint8_t reason_remedy = worst_of_all_reasons(safety_trip_words_remedy, &wlen);
        STATUS_APPEND(",\"trip_reason_remedy\":\"%s\"", safety_trip_words_remedy(reason_remedy));
        STATUS_APPEND(",\"trip_event_age_ms\":%lu", (unsigned long)0xFFFFFFFFu);
        STATUS_APPEND(",\"trip_safety_tc_c\":%.1f", -1234.5);
        STATUS_APPEND(",\"trip_deciding_threshold\":%.1f", -1234.5);
        STATUS_APPEND(",\"trip_fault_sources\":%lu", (unsigned long)0xFFFFFFFFu);
        STATUS_APPEND(",\"trip_fault_sources_valid\":%s", "true");
        {
            char tf_words[160];
            STATUS_APPEND(",\"trip_fault_sources_words\":\"%s\"",
                          safety_fault_source_words(0x3Fu, tf_words, sizeof(tf_words)));
        }
    }

    STATUS_APPEND(",\"recovery_mode\":%s", "false");
    STATUS_APPEND(",\"factory_reset_in_flight\":%s", "false");
    STATUS_APPEND(",\"safety_build_known\":%s", "true");
    {
        char commit_raw[65], commit_esc[65 * 2 + 1];
        char dt_raw[33], dt_esc[33 * 2 + 1];
        memset(commit_raw, '"', sizeof(commit_raw) - 1); commit_raw[sizeof(commit_raw) - 1] = '\0';
        memset(dt_raw, '"', sizeof(dt_raw) - 1); dt_raw[sizeof(dt_raw) - 1] = '\0';
        json_escape(commit_raw, commit_esc, sizeof(commit_esc));
        json_escape(dt_raw, dt_esc, sizeof(dt_esc));
        STATUS_APPEND(",\"safety_build_dirty\":%s", "false");
        STATUS_APPEND(",\"safety_build_commit\":\"%s\"", commit_esc);
        STATUS_APPEND(",\"safety_build_datetime\":\"%s\"", dt_esc);
        STATUS_APPEND(",\"safety_config_version\":%u", 255u);
        STATUS_APPEND(",\"safety_config_crc\":%u", 65535u);
    }

    /* 2026-09-15 review follow-up (item E): MEDIUM 6 added a divergence
     * boolean AND an escaped reason string to dashboard_status_http.c
     * without adding either here, so this file'"'"'s headroom assertion had
     * stopped covering the real document -- exactly the field-creep failure
     * test_status_json_mutation_field_creep_goes_red() exists to catch,
     * missed because the mirror was not updated.
     *
     * Mirroring them revealed the document no longer fits: 5400 bytes
     * against DASHBOARD_JSON_STATUS_BUF_SIZE=5248, i.e. -152 bytes of
     * headroom, which in production is an HTTP 500 for the whole status
     * document. The handler now emits only the bare flag, under a shorter
     * key, and no reason string -- see its own comment for why the buffer
     * was not enlarged instead. "false" is the wider of the two boolean
     * renderings, so it is the worst case. */
    STATUS_APPEND(",\"safety_diverged\":%s", "false");
    STATUS_APPEND(",\"ct_leak\":%s", "false");

    STATUS_APPEND(",\"nvs_sections\":[");
    for (size_t i = 0; i < 4; i++) {
        STATUS_APPEND("%s{\"name\":\"%s\",\"present\":%s,\"mounted\":%s}", i == 0 ? "" : ",",
                      "profiles_nvs", "false", "false");
    }
    STATUS_APPEND("]");

    {
        char fwv_raw[32], fwv_esc[32 * 2 + 1];
        char fwb_raw[40], fwb_esc[40 * 2 + 1];
        memset(fwv_raw, '"', sizeof(fwv_raw) - 1); fwv_raw[sizeof(fwv_raw) - 1] = '\0';
        memset(fwb_raw, '"', sizeof(fwb_raw) - 1); fwb_raw[sizeof(fwb_raw) - 1] = '\0';
        json_escape(fwv_raw, fwv_esc, sizeof(fwv_esc));
        json_escape(fwb_raw, fwb_esc, sizeof(fwb_esc));
        STATUS_APPEND(",\"fw_version_known\":%s", "true");
        STATUS_APPEND(",\"fw_version\":\"%s\"", fwv_esc);
        STATUS_APPEND(",\"fw_build\":\"%s\"", fwb_esc);
    }
    STATUS_APPEND(",\"uptime_s\":%lu", (unsigned long)0xFFFFFFFFu);
    /* Longest of reset_reason_name()'s fixed set (dashboard_http.c) --
     * "software (esp_restart)", not escaped in the real handler either
     * (fixed internal strings, never operator/peer-supplied). */
    STATUS_APPEND(",\"reset_reason\":\"%s\"", "software (esp_restart)");
    STATUS_APPEND(",\"heap_internal\":{\"free\":%lu,\"largest_free_block\":%lu,\"min_free\":%lu,\"total\":%lu}",
                  (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu,
                  (unsigned long)0xFFFFFFFFu);
    STATUS_APPEND(",\"heap_internal_largest_low\":{\"bytes\":%lu,\"at_uptime_s\":%lu}",
                  (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu);
    STATUS_APPEND(",\"heap_spiram\":{\"free\":%lu,\"largest_free_block\":%lu,\"min_free\":%lu,\"total\":%lu}",
                  (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu,
                  (unsigned long)0xFFFFFFFFu);
    STATUS_APPEND(",\"heap_dma\":{\"free\":%lu,\"largest_free_block\":%lu,\"min_free\":%lu,\"total\":%lu}",
                  (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu, (unsigned long)0xFFFFFFFFu,
                  (unsigned long)0xFFFFFFFFu);

    STATUS_APPEND(",\"flash_size\":%lu", (unsigned long)0xFFFFFFFFu);
    STATUS_APPEND(",\"flash_partition_size\":%lu", (unsigned long)0xFFFFFFFFu);
    STATUS_APPEND(",\"flash_used\":%lu", (unsigned long)0xFFFFFFFFu);

    STATUS_APPEND(",\"temp_unit\":\"%s\"", "F");

    /* 2026-09-02, forthcoming "ramp assist" feature: worst case is "false" (5
     * bytes) not "true" (4) -- mirrors dashboard_http.c's own APPEND exactly. */
    STATUS_APPEND(",\"ramp_assist_enabled\":%s", "false");

    STATUS_APPEND(",\"time_synced\":%s", "true");
    STATUS_APPEND(",\"time_now_epoch\":%lld", (long long)9999999999LL);
    STATUS_APPEND(",\"time_last_sync_epoch\":%lld", (long long)9999999999LL);
    {
        char tz[64];
        memset(tz, 'Z', sizeof(tz) - 1);
        tz[sizeof(tz) - 1] = '\0';
        STATUS_APPEND(",\"time_tz\":\"%s\"", tz);
    }

    STATUS_APPEND(",\"watchdog_panic_disabled\":%s", "true");
    STATUS_APPEND(",\"touch_calibrated\":%s", "false");
    /* Mirrors dashboard_status_http.c's touch_cal_supported. Worst case is
     * the LONGEST value touch_cal_support_name() can return -- "unknown" and
     * "no_touch" are shorter, so "self_calibrating" is the one that must be
     * budgeted for here. */
    STATUS_APPEND(",\"touch_cal_supported\":\"%s\"", "self_calibrating");
    /* Mirrors the cfg_fs ask-first refusal branch: both fields, with the
     * longest reason cfg_fs_mount.c can hold (s_format_pending_reason[160] ->
     * 159 chars). Worst case is an admin/auth-off caller, who sees the reason. */
    {
        char why[160];
        memset(why, 'r', sizeof(why) - 1);
        why[sizeof(why) - 1] = '\0';
        STATUS_APPEND(",\"cfg_fs_format_pending\":true");
        STATUS_APPEND(",\"cfg_fs_format_reason\":\"%s\"", why);
    }

    /* COOLING: the "cooling" object at its widest, produced by the REAL writer (cooling_report_json). */
    {
        cooling_report_t cr;
        memset(&cr, 0, sizeof(cr));
        cr.info.state = COOLING_COOLING;
        cr.info.sensor = 2;
        cr.info.rate_valid = true;
        cr.info.rate_c_per_h = 192000.0f;
        cr.info.eta_valid = true;
        cr.info.eta_s = COOLING_ETA_MAX_S;
        cr.info.hot_c = -300.0f;
        cr.info.safe_c = 148.9f;
        cr.src = 2;
        for (int i = 0; i < COOLING_TBL_N; i++) cr.tbl_s[i] = COOLING_ETA_MAX_S;
        char cj[COOLING_JSON_MAX];
        const size_t cn = cooling_report_json(&cr, cj, sizeof(cj));
        TEST_CHECK(cn > 0 && cn < COOLING_JSON_MAX, "the cooling object fits COOLING_JSON_MAX at its widest");
        STATUS_APPEND("%s", cj);
    }

    if (extra_field) {
        /* A plausible future field of the same shape/width as the real
         * flush_last_us/flush_max_us/flush_count trio this endpoint already
         * grew once (DISPLAY_ST7796_PLAN.md 9.1) -- exercises the exact
         * failure mode the opus review is worried about: a field added
         * without re-running the sizing check. */
        STATUS_APPEND(",\"mock_new_stat_us\":%u,\"mock_new_stat_max_us\":%u", 0xFFFFFFFFu, 0xFFFFFFFFu);
    }

    STATUS_APPEND("}");

    if (out_len) *out_len = o;
    return true;
}
#undef STATUS_APPEND

static void test_status_json_worst_case_render_fits_documented_buffer(void)
{
    TEST_SECTION("render_worst_case_status_json() -- GET /api/status's actual worst-case render "
                 "(opus review: the '~100B headroom' figure was folklore, never defended by a "
                 "check) must fit DASHBOARD_JSON_STATUS_BUF_SIZE, with real, measured headroom "
                 "reported here rather than assumed");

    char big[8192];
    size_t worst_len = 0;
    bool ok = render_worst_case_status_json(big, sizeof(big), MAX31856_CHANNEL_COUNT, false, &worst_len);
    TEST_CHECK(ok, "the worst-case render must fit comfortably in an 8192-byte scratch buffer, or "
              "this test's own measurement buffer is too small (raise `big`, not a real bug)");
    TEST_CHECK(worst_len == strlen(big), "the returned length must match the rendered string");

    printf("  /api/status worst-case render: %zu bytes (strlen), against "
          "DASHBOARD_JSON_STATUS_BUF_SIZE=%d -- measured headroom = %ld bytes\n",
          worst_len, (int)DASHBOARD_JSON_STATUS_BUF_SIZE,
          (long)DASHBOARD_JSON_STATUS_BUF_SIZE - (long)worst_len);

    TEST_CHECK(worst_len < DASHBOARD_JSON_STATUS_BUF_SIZE, "the real worst-case render must fit "
              "DASHBOARD_JSON_STATUS_BUF_SIZE with room for the NUL terminator -- a failure here "
              "means the shipped buffer is genuinely too small, not a test artifact");
    /* A minimum real margin, not just ">0": catches the buffer being sized
     * down to a hair's width of the worst case, same "too tight by this
     * file's own rule of thumb" standard dashboard_http.c's own comment
     * applies to itself (it grew 4096->4224 rather than leave ~19B). */
    TEST_CHECK((long)DASHBOARD_JSON_STATUS_BUF_SIZE - (long)worst_len >= 50,
              "headroom has shrunk below this file's own 50-byte minimum margin -- raise "
              "DASHBOARD_JSON_STATUS_BUF_SIZE in dashboard_json.h");

    /* Sanity: this really did render the full, complete document, not a
     * truncated one that happened to return true. */
    TEST_CHECK(json_looks_complete(big), "the worst-case render must itself be complete, balanced "
              "JSON -- a bug in this mirror, not the production handler, would show up here");
}

static void test_status_json_mutation_shrink_buffer_goes_red(void)
{
    TEST_SECTION("MUTATION 1/2 -- shrinking the buffer to just under the measured worst case must "
                 "make the worst-case render fail (prove the check can actually fail)");

    char big[8192];
    size_t worst_len = 0;
    bool ok0 = render_worst_case_status_json(big, sizeof(big), MAX31856_CHANNEL_COUNT, false, &worst_len);
    TEST_CHECK(ok0, "setup: the unshrunk render must succeed, or this mutation test proves nothing");

    /* Exactly the measured worst length -- one byte short of what
     * STATUS_APPEND's `n_ >= cap - o` check needs to leave room for the
     * final NUL. Must go red. */
    char *tight = malloc(worst_len);
    TEST_CHECK(tight != NULL, "malloc must succeed on a host with plenty of heap");
    if (tight != NULL) {
        size_t got_len = 0;
        bool ok = render_worst_case_status_json(tight, worst_len, MAX31856_CHANNEL_COUNT, false, &got_len);
        printf("  RED (expected): render_worst_case_status_json() into a %zu-byte buffer (worst "
              "case is %zu bytes) returned %s\n", worst_len, worst_len, ok ? "true (BUG)" : "false");
        TEST_CHECK(!ok, "a buffer exactly at (not over) the worst-case length must be reported as "
                  "too small -- this is the exact class of bug a stale/reverted "
                  "DASHBOARD_JSON_STATUS_BUF_SIZE would reintroduce");
        free(tight);
    }
}

static void test_status_json_mutation_field_creep_goes_red(void)
{
    TEST_SECTION("MUTATION 2/2 -- a plausible new field added to /api/status without re-running "
                 "this sizing check must overflow a buffer sized for the OLD worst case (the real "
                 "failure mode: 'fields were added all night')");

    char big[8192];
    size_t worst_len_before = 0;
    bool ok0 = render_worst_case_status_json(big, sizeof(big), MAX31856_CHANNEL_COUNT, false,
                                             &worst_len_before);
    TEST_CHECK(ok0, "setup: the render without the new field must succeed");

    /* A buffer sized to exactly hold the OLD worst case (+1 for the NUL --
     * this is what "the field list grew but nobody bumped the constant"
     * looks like: the buffer is the same size it always was). */
    char *old_size_buf = malloc(worst_len_before + 1);
    TEST_CHECK(old_size_buf != NULL, "malloc must succeed on a host with plenty of heap");
    if (old_size_buf != NULL) {
        size_t got_len = 0;
        bool ok = render_worst_case_status_json(old_size_buf, worst_len_before + 1,
                                                 MAX31856_CHANNEL_COUNT, /*extra_field=*/true, &got_len);
        printf("  RED (expected): adding one plausible new field (~%d bytes) without raising the "
              "buffer from its old %zu-byte worst case returned %s\n",
              (int)strlen(",\"mock_new_stat_us\":4294967295,\"mock_new_stat_max_us\":4294967295"),
              worst_len_before, ok ? "true (BUG -- field creep would go undetected)" : "false");
        TEST_CHECK(!ok, "adding a new field without raising the buffer size must be caught, not "
                  "silently absorbed by unaccounted headroom");
        free(old_size_buf);
    }

    /* And the positive control: the SAME new field, in a buffer that DOES
     * budget for it, must succeed -- proves the field itself isn't simply
     * broken/unreachable in this mirror. */
    char with_room[8192];
    size_t got_len2 = 0;
    bool ok2 = render_worst_case_status_json(with_room, sizeof(with_room), MAX31856_CHANNEL_COUNT,
                                             /*extra_field=*/true, &got_len2);
    TEST_CHECK(ok2, "the new field must render successfully once the buffer actually budgets for it");
    TEST_CHECK(got_len2 > worst_len_before, "the new field must actually add bytes, or this whole "
              "mutation test is vacuous");
}

/* ---------------------------------------------------------------------------
 * Mirror discipline for the standalone `?diag=1` document.
 *
 * status_get_handler() answers GET /api/status?diag=1 with a separate, much
 * smaller document built into the SAME json[DASHBOARD_JSON_STATUS_BUF_SIZE]
 * allocation and through the same APPEND() macro, so the same `goto truncated`
 * turns any overflow into an HTTP 500 for the whole document. Nothing else in
 * this repo can render that shape on the host -- dashboard_http.c pulls in
 * lvgl_port.h -- so, exactly as for the default document, this hand-mirror is
 * the only thing policing its size and its field set.
 *
 * Keep render_diag_json() byte-for-byte in step with the `if (want_diag_detail)`
 * block of status_get_handler(): same keys, same order, same format specifiers.
 * A field added there and not here makes the size assertion below vacuous --
 * which is precisely the defect class that let the default document overflow.
 * ------------------------------------------------------------------------ */

#define DIAG_APPEND(...)                                                       \
    do {                                                                       \
        int n_ = snprintf(json + o, cap - o, __VA_ARGS__);                     \
        if (n_ < 0 || (size_t)n_ >= cap - o) { return false; }                 \
        o += (size_t)n_;                                                       \
    } while (0)

/* Renders the `?diag=1` body into json[cap]. Returns false -- mirroring the
 * handler's own `goto truncated` -- the instant any append would not fit. */
static bool render_diag_json(char *json, size_t cap, bool ever_received,
                             unsigned boot_reason, unsigned long frames_ok,
                             unsigned long frames_bad, unsigned long tx_dropped,
                             unsigned long log_dropped, bool tc_reconfig_gave_up,
                             bool s1_abs_max_disabled, bool s8_rate_guard_disabled,
                             bool extra_field, size_t *out_len)
{
    size_t o = 0;

    DIAG_APPEND("{\"ok\":true,\"diag_ever_received\":%s",
                ever_received ? "true" : "false");
    if (ever_received) {
        DIAG_APPEND(",\"diag_boot_reason\":%u", boot_reason);
        DIAG_APPEND(",\"diag_context_frames_ok\":%lu", frames_ok);
        DIAG_APPEND(",\"diag_context_frames_bad\":%lu", frames_bad);
        DIAG_APPEND(",\"diag_tx_frames_dropped\":%lu", tx_dropped);
        /* 2026-09-20: this mirror had drifted from the handler by TWO fields
         * before it was caught by the log_frames_dropped review --
         * safety_tc_reconfig_gave_up (added 2026-09-16) was never mirrored
         * either, so the "worst case" this file measured had been short by
         * ~38 bytes for four days. Exactly the vacuity this block's own
         * header comment warns about. */
        DIAG_APPEND(",\"diag_log_frames_dropped\":%lu", log_dropped);
        DIAG_APPEND(",\"safety_tc_reconfig_gave_up\":%s",
                    tc_reconfig_gave_up ? "true" : "false");
        /* 2026-09-22: same drift risk as above -- keep step with
         * dashboard_status_http.c's ?diag=1 block's own two new appends
         * for S1/S8 shipping disabled-by-zero. */
        DIAG_APPEND(",\"safety_s1_abs_max_disabled\":%s",
                    s1_abs_max_disabled ? "true" : "false");
        DIAG_APPEND(",\"safety_s8_rate_guard_disabled\":%s",
                    s8_rate_guard_disabled ? "true" : "false");
    }
    /* Not emitted by the handler -- the mutation test's stand-in for a field
     * added to the diag document without checking that it still fits. */
    if (extra_field) {
        DIAG_APPEND(",\"diag_future_counter\":%lu", 4294967295UL);
    }
    DIAG_APPEND("}");

    if (out_len) { *out_len = o; }
    return true;
}

#undef DIAG_APPEND

/* Widest the diag document can ever be: every numeric field at the maximum
 * width its C type admits (diag_boot_reason is uint8_t, the three counters are
 * uint32_t -- dashboard_http.h:293,306-308), and the gate true. The gate-false
 * literal is one byte longer but omits six fields, so gate-true is the worst
 * case; the size test below asserts that relationship rather than assuming it. */
static bool render_worst_case_diag_json(char *json, size_t cap, bool extra_field,
                                        size_t *out_len)
{
    return render_diag_json(json, cap, /*ever_received=*/true, 255u,
                            4294967295UL, 4294967295UL, 4294967295UL, 4294967295UL,
                            /*tc_reconfig_gave_up=*/false,
                            /*s1_abs_max_disabled=*/false, /*s8_rate_guard_disabled=*/false,
                            extra_field, out_len);
}

static void test_diag_json_worst_case_render_fits_documented_buffer(void)
{
    char json[DASHBOARD_JSON_STATUS_BUF_SIZE];
    size_t worst_len = 0;
    bool ok = render_worst_case_diag_json(json, sizeof(json), /*extra_field=*/false,
                                          &worst_len);
    TEST_CHECK(ok, "the worst-case ?diag=1 render must not truncate inside "
              "DASHBOARD_JSON_STATUS_BUF_SIZE -- the handler shares that one buffer "
              "with the default document");

    /* The gate-false shape must also fit, and must be the shorter of the two.
     * If it ever grows past the gate-true shape the worst case has moved and
     * the measurement below stops being a worst case. */
    size_t gate_false_len = 0;
    bool ok_false = render_diag_json(json, sizeof(json), /*ever_received=*/false,
                                     255u, 4294967295UL, 4294967295UL, 4294967295UL,
                                     4294967295UL, /*tc_reconfig_gave_up=*/false,
                                     /*s1_abs_max_disabled=*/false,
                                     /*s8_rate_guard_disabled=*/false,
                                     /*extra_field=*/false, &gate_false_len);
    TEST_CHECK(ok_false, "the diag_ever_received=false ?diag=1 render must also fit");
    TEST_CHECK(gate_false_len < worst_len,
              "the diag_ever_received=false shape must stay shorter than the true "
              "shape, or this file measures the wrong branch as the worst case");

    printf("  [diag] worst-case ?diag=1 render: %zu bytes, buffer %d, headroom %ld "
           "(gate-false shape: %zu bytes)\n",
           worst_len, (int)DASHBOARD_JSON_STATUS_BUF_SIZE,
           (long)DASHBOARD_JSON_STATUS_BUF_SIZE - (long)worst_len, gate_false_len);

    TEST_CHECK(worst_len < DASHBOARD_JSON_STATUS_BUF_SIZE,
              "the real worst-case ?diag=1 render must fit the documented buffer");
    TEST_CHECK((long)DASHBOARD_JSON_STATUS_BUF_SIZE - (long)worst_len >= 50,
              "?diag=1 headroom has shrunk below this file's own 50-byte minimum "
              "margin -- raise DASHBOARD_JSON_STATUS_BUF_SIZE in dashboard_json.h");
}

static void test_diag_json_content_is_complete_and_correctly_valued(void)
{
    char json[DASHBOARD_JSON_STATUS_BUF_SIZE];
    size_t len = 0;

    /* Distinctive, non-round values: a mis-wired field would have to coincide
     * with one of these to pass by accident. */
    bool ok = render_diag_json(json, sizeof(json), /*ever_received=*/true,
                               /*boot_reason=*/37u,
                               /*frames_ok=*/123456789UL,
                               /*frames_bad=*/7UL,
                               /*tx_dropped=*/4294967295UL,
                               /*log_dropped=*/6543UL,
                               /*tc_reconfig_gave_up=*/true,
                               /*s1_abs_max_disabled=*/true,
                               /*s8_rate_guard_disabled=*/true,
                               /*extra_field=*/false, &len);
    TEST_CHECK(ok, "the populated ?diag=1 document must render");
    TEST_CHECK(len == strlen(json), "the reported length must match the rendered string");
    TEST_CHECK(len > 0 && json[0] == '{' && json[len - 1] == '}',
              "the ?diag=1 document must be a single brace-delimited object");

    /* Every field the diag handler emits, present AND correctly valued. */
    TEST_CHECK(strstr(json, "\"ok\":true") != NULL,
              "?diag=1 must carry the ok envelope flag the dashboard checks");
    TEST_CHECK(strstr(json, "\"diag_ever_received\":true") != NULL,
              "diag_ever_received must be present and true here");
    TEST_CHECK(strstr(json, "\"diag_boot_reason\":37") != NULL,
              "diag_boot_reason must be present and carry its own value -- it is the "
              "only surface left for the Pico's last-boot reason now that the three "
              "decoded booleans are gone");
    TEST_CHECK(strstr(json, "\"diag_context_frames_ok\":123456789") != NULL,
              "diag_context_frames_ok must be present and correctly valued");
    TEST_CHECK(strstr(json, "\"diag_context_frames_bad\":7") != NULL,
              "diag_context_frames_bad must be present and correctly valued");
    TEST_CHECK(strstr(json, "\"diag_tx_frames_dropped\":4294967295") != NULL,
              "diag_tx_frames_dropped must be present and correctly valued at the "
              "full uint32_t width");
    TEST_CHECK(strstr(json, "\"diag_log_frames_dropped\":6543") != NULL,
              "diag_log_frames_dropped must be present and correctly valued -- the "
              "Pico's log_task.c drop counter, KILNLINK_PROTOCOL_VERSION 15 -> 16");
    TEST_CHECK(strstr(json, "\"safety_tc_reconfig_gave_up\":true") != NULL,
              "safety_tc_reconfig_gave_up must be present and correctly valued");
    TEST_CHECK(strstr(json, "\"safety_s1_abs_max_disabled\":true") != NULL,
              "safety_s1_abs_max_disabled must be present and correctly valued");
    TEST_CHECK(strstr(json, "\"safety_s8_rate_guard_disabled\":true") != NULL,
              "safety_s8_rate_guard_disabled must be present and correctly valued");

    /* The removed decodes must not silently come back as re-added bytes. */
    TEST_CHECK(strstr(json, "diag_boot_stack_overflow") == NULL,
              "diag_boot_stack_overflow was removed as a pure bit-decode of "
              "diag_boot_reason -- it must not reappear");
    TEST_CHECK(strstr(json, "diag_boot_malloc_failed") == NULL,
              "diag_boot_malloc_failed was removed as a pure bit-decode -- it must "
              "not reappear");
    TEST_CHECK(strstr(json, "diag_boot_assert_failed") == NULL,
              "diag_boot_assert_failed was removed as a pure bit-decode -- it must "
              "not reappear");

    /* The gate: with no DIAG frame ever received the six detail fields are
     * absent entirely, not zero-valued -- safety_page.html must be able to tell
     * "never received" from "received, counters are zero". */
    size_t gated_len = 0;
    bool gated_ok = render_diag_json(json, sizeof(json), /*ever_received=*/false,
                                     37u, 123456789UL, 7UL, 4294967295UL, 6543UL,
                                     /*tc_reconfig_gave_up=*/true,
                                     /*s1_abs_max_disabled=*/true,
                                     /*s8_rate_guard_disabled=*/true,
                                     /*extra_field=*/false, &gated_len);
    TEST_CHECK(gated_ok, "the gated ?diag=1 document must render");
    TEST_CHECK(strstr(json, "\"diag_ever_received\":false") != NULL,
              "the gated document must still report diag_ever_received:false");
    TEST_CHECK(strstr(json, "diag_boot_reason") == NULL,
              "diag_boot_reason must be absent when no DIAG frame has been received");
    TEST_CHECK(strstr(json, "diag_context_frames_ok") == NULL,
              "diag_context_frames_ok must be absent when the gate is false");
    TEST_CHECK(strstr(json, "diag_context_frames_bad") == NULL,
              "diag_context_frames_bad must be absent when the gate is false");
    TEST_CHECK(strstr(json, "diag_tx_frames_dropped") == NULL,
              "diag_tx_frames_dropped must be absent when the gate is false");
    TEST_CHECK(strstr(json, "diag_log_frames_dropped") == NULL,
              "diag_log_frames_dropped must be absent when the gate is false");
    TEST_CHECK(strstr(json, "safety_tc_reconfig_gave_up") == NULL,
              "safety_tc_reconfig_gave_up must be absent when the gate is false");
    TEST_CHECK(strstr(json, "safety_s1_abs_max_disabled") == NULL,
              "safety_s1_abs_max_disabled must be absent when the gate is false");
    TEST_CHECK(strstr(json, "safety_s8_rate_guard_disabled") == NULL,
              "safety_s8_rate_guard_disabled must be absent when the gate is false");
}

/* Proves the size assertion above is load-bearing: a field added to the diag
 * document with the buffer shrunk to the current worst case must fail to
 * render, exactly as the handler's APPEND() would `goto truncated`. */
static void test_diag_json_mutation_field_creep_goes_red(void)
{
    char probe[DASHBOARD_JSON_STATUS_BUF_SIZE];
    size_t worst_len_before = 0;
    bool ok0 = render_worst_case_diag_json(probe, sizeof(probe), /*extra_field=*/false,
                                           &worst_len_before);
    TEST_CHECK(ok0, "baseline worst-case ?diag=1 render must succeed");

    /* Budget exactly the current worst case (+1 for the NUL) and add a field. */
    char tight[DASHBOARD_JSON_STATUS_BUF_SIZE];
    size_t got = 0;
    bool ok1 = render_worst_case_diag_json(tight, worst_len_before + 1,
                                           /*extra_field=*/true, &got);
    printf("  [diag] RED (expected): adding one plausible new field (~%d bytes) with "
           "no headroom past the %zu-byte worst case returned %s\n",
           (int)strlen(",\"diag_future_counter\":4294967295"), worst_len_before,
           ok1 ? "true (BUG -- diag field creep would go undetected)" : "false");
    TEST_CHECK(!ok1, "a field added to the ?diag=1 document with no headroom left "
              "must be caught, not silently truncated into an HTTP 500");

    /* Positive control: the same field must genuinely add bytes once the buffer
     * budgets for it, or the mutation above proves nothing. */
    size_t got2 = 0;
    bool ok2 = render_worst_case_diag_json(tight, sizeof(tight), /*extra_field=*/true,
                                           &got2);
    TEST_CHECK(ok2, "the new diag field must render once the buffer budgets for it");
    TEST_CHECK(got2 > worst_len_before,
              "the new diag field must actually add bytes, or this mutation test is "
              "vacuous");
}

/* Spare-relay WP-6: /api/status "aux" block. */
static void test_status_aux_block_content_and_source(void)
{
    TEST_SECTION("dashboard_json_append_aux -- one object per ENABLED aux only, source = rule when "
                 "claimed, manual when unclaimed+ON, off when unclaimed+OFF");
    char buf[256];
    size_t o = 0;
    buf[0] = '\0';
    TEST_CHECK(dashboard_json_append_aux(buf, sizeof(buf), &o, 0x00u, 0x00u, 0x0Fu), "no aux enabled renders");
    TEST_CHECK(strcmp(buf, ",\"aux\":[]") == 0, "no aux enabled: empty array, a relay that is ON is not listed");

    o = 0;
    /* aux 1 enabled+off, aux 2 enabled+on unclaimed, aux 3 enabled+on claimed, aux 4 disabled+on */
    TEST_CHECK(dashboard_json_append_aux(buf, sizeof(buf), &o, 0x07u, 0x04u, 0x0Eu), "mixed renders");
    TEST_CHECK(strcmp(buf, ",\"aux\":[{\"relay\":1,\"on\":false,\"source\":\"off\"},"
                           "{\"relay\":2,\"on\":true,\"source\":\"manual\"},"
                           "{\"relay\":3,\"on\":true,\"source\":\"rule\"}]") == 0,
              "mixed: exact per-aux relay/on/source, disabled relay 4 omitted");
    TEST_CHECK(o == strlen(buf), "returned offset matches the rendered length");

    o = 0;
    TEST_CHECK(dashboard_json_append_aux(buf, sizeof(buf), &o, 0x01u, 0x01u, 0x00u), "claimed-off renders");
    TEST_CHECK(strstr(buf, "{\"relay\":1,\"on\":false,\"source\":\"rule\"}") != NULL,
              "claimed but OFF is still source rule (the evaluator owns it)");

    /* too small: refuses, restores the terminator at the entry offset */
    char tiny[24];
    strcpy(tiny, "{x");
    o = 2;
    TEST_CHECK(!dashboard_json_append_aux(tiny, sizeof(tiny), &o, 0x0Fu, 0x00u, 0x0Fu),
              "a block that does not fit reports failure");
    TEST_CHECK(o == 2 && strcmp(tiny, "{x") == 0, "failure leaves the prior document intact");
}

static void test_etag_fnv1a_known_vectors_and_format(void)
{
    /* FNV-1a 32-bit published vectors */
    TEST_CHECK(dashboard_etag_fnv1a32("", 0) == 0x811c9dc5u, "fnv1a of empty is the offset basis");
    TEST_CHECK(dashboard_etag_fnv1a32("a", 1) == 0xe40c292cu, "fnv1a(\"a\")");
    TEST_CHECK(dashboard_etag_fnv1a32("foobar", 6) == 0xbf9cf968u, "fnv1a(\"foobar\")");
    char e[DASHBOARD_ETAG_BUF_SIZE];
    dashboard_etag_format(0xe40c292cu, e);
    TEST_CHECK(strcmp(e, "\"e40c292c\"") == 0, "quoted lowercase 8-digit hex");
    dashboard_etag_format(0x0000000fu, e);
    TEST_CHECK(strcmp(e, "\"0000000f\"") == 0, "zero padded");
    TEST_CHECK(dashboard_etag_fnv1a32("{\"t\":1}", 7) != dashboard_etag_fnv1a32("{\"t\":2}", 7),
               "one changed byte changes the hash");
}

static void test_etag_if_none_match_decision(void)
{
    const char *et = "\"e40c292c\"";
    TEST_CHECK(!dashboard_etag_matches(NULL, et), "no header -> full 200");
    TEST_CHECK(!dashboard_etag_matches("", et), "empty header -> full 200");
    TEST_CHECK(dashboard_etag_matches("\"e40c292c\"", et), "exact match -> 304");
    TEST_CHECK(!dashboard_etag_matches("\"e40c292d\"", et), "different etag -> 200");
    TEST_CHECK(!dashboard_etag_matches("\"e40c292\"", et), "prefix is not a match");
    TEST_CHECK(!dashboard_etag_matches("\"e40c292c0\"", et), "longer is not a match");
    TEST_CHECK(dashboard_etag_matches("W/\"e40c292c\"", et), "weak prefix ignored");
    TEST_CHECK(dashboard_etag_matches("\"aaaaaaaa\", \"e40c292c\"", et), "list member match");
    TEST_CHECK(dashboard_etag_matches("\"aaaaaaaa\",W/\"e40c292c\" ", et), "list, weak, trailing space");
    TEST_CHECK(!dashboard_etag_matches("\"aaaaaaaa\", \"bbbbbbbb\"", et), "list without it -> 200");
    TEST_CHECK(dashboard_etag_matches("*", et), "star matches");
    TEST_CHECK(!dashboard_etag_matches("\"e40c292c\"", NULL), "no current etag -> 200");
}

/* ---- WP7b: the witness object and the trim_drop appender ---- */
static const char *fake_cone_label(int idx)
{
    static const char *const names[] = {"5", "6", "05HALF"};
    return (idx >= 0 && idx < 3) ? names[idx] : NULL;
}

static size_t render_witness(char *json, size_t cap, const profile_exec_status_t *st)
{
    size_t o = (size_t)snprintf(json, cap, "{");
    o = append_witness_json(json, cap, o, st, fake_cone_label);
    o = json_append_clamped(json, cap, o, "\"end\":0}");
    return o;
}

static void test_witness_json_absent_while_idle(void)
{
    TEST_SECTION("append_witness_json -- omitted until a firing has run since boot (IDLE)");
    static profile_exec_status_t st;
    memset(&st, 0, sizeof st);
    st.state = PROFILE_EXEC_IDLE;
    char json[256];
    size_t o = 1;
    json[0] = '{';
    json[1] = '\0';
    size_t o2 = append_witness_json(json, sizeof json, o, &st, fake_cone_label);
    TEST_CHECK(o2 == o && strcmp(json, "{") == 0, "IDLE: nothing is appended");
}

static void test_witness_json_fields_units_and_nulls(void)
{
    TEST_SECTION("append_witness_json -- field names, degC units, null for NaN, add_max, masks");
    static profile_exec_status_t st;
    memset(&st, 0, sizeof st);
    st.state = PROFILE_EXEC_RUNNING;
    st.witness_seg = 4;
    st.witness_hot_start = true;
    st.witness_pre_done = true;
    st.witness_placed_mask = 0x03;
    st.witness_observed_mask = 0x02;
    st.witness_anchored_mask = 0x01;
    st.witness_scheduled_dwell_min = 10;
    st.witness_added_min = 30;
    st.witness_headroom_min = 90;
    st.witness_net_min = -5;
    st.witness_seq = 7;
    st.witness_look_eta_min = -1; /* WP11: the executor's "unknown" */
    st.witness_pinned_zone = 1;
    st.witness_cones_frozen = true;
    st.witness_cone_set[0] = 0;
    st.witness_cone_set[1] = 1;
    st.witness_cone_set[2] = 2;
    st.witness_cone_gen = 3;
    st.zones[0].active = true;
    st.zones[0].duty_mean_valid = true;
    st.zones[0].duty_mean_300s = 0.5f;
    st.zones[0].own_setpoint_c = 1203.25f;
    st.zones[0].trim_applied_c = 6.0f;
    st.zones[1].active = true;
    st.zones[1].duty_mean_valid = false;      /* no 300 s mean yet -> null */
    st.zones[1].own_setpoint_c = NAN;         /* NaN -> null, never a bare nan */
    st.zones[1].trim_applied_c = INFINITY;
    char json[2048];
    render_witness(json, sizeof json, &st);
    TEST_CHECK(json_looks_complete(json), "complete, balanced JSON");
    TEST_CHECK(strstr(json, "\"witness\":{\"setup\":true,\"hot_start\":true,\"pre_done\":true") != NULL, "run flags");
    TEST_CHECK(strstr(json, "\"scheduled_dwell_min\":10,\"added_min\":30,\"headroom_min\":90,\"net_min\":-5,\"seq\":7,\"cone_gen\":3") != NULL, "minutes, seq and cone_gen");
    TEST_CHECK(strstr(json, "\"placed_mask\":3,\"observed_mask\":2,\"anchored_mask\":1") != NULL, "masks");
    TEST_CHECK(strstr(json, "\"seg\":4,") != NULL && strstr(json, "\"pinned_zone\":1,") != NULL, "seg and pinned_zone");
    TEST_CHECK(strstr(json, "\"look_due\":null,\"look_eta_min\":null,") != NULL, "WP11: no look due: look_due and look_eta_min are null");
    st.witness_look_due = 1;
    st.witness_look_eta_min = 0;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"look_due\":\"ramp\",\"look_eta_min\":0,") != NULL, "WP11: a due ramp look is reported with eta 0");
    st.witness_look_due = 2;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"look_due\":\"late\",") != NULL && json_looks_complete(json), "WP11: a due late look is reported");
    st.witness_look_due = 0;
    st.witness_look_eta_min = 12;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"look_due\":null,\"look_eta_min\":12,") != NULL, "WP11: the minutes to the next look");
    st.witness_look_eta_min = -1;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"look_note\":null,") != NULL, "WP11: no note: look_note is null");
    st.witness_look_note = 1;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"look_note\":\"step_no_hold\",") != NULL && json_looks_complete(json), "WP11: a step peak with no hold and stretch off says so");
    st.witness_look_note = 0;
    st.hold_clock = 0;
    st.hot_stop_zone = -1;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "hot_stop") == NULL, "CL-03 bound: no stop recorded: no hot_stop keys");
    st.hot_stop_zone = 1; st.hot_stop_c = 123.46f;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"hold_clock\":0,\"hot_stop_zone\":1,\"hot_stop_c\":123.5,") != NULL, "CL-03 bound: hot_stop_zone / hot_stop_c are in the document (one decimal)");
    st.hot_stop_zone = -1;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"hold_clock\":0,") != NULL, "hold clock status 0 is in the document");
    st.hold_clock = 1;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"hold_clock\":1,") != NULL, "hold clock status 1 (timer held, stretched)");
    st.hold_clock = 2;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"hold_clock\":2,") != NULL && json_looks_complete(json), "hold clock status 2 (timer running, zone late, not stretched)");
    st.hold_clock = 0;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"cone_set\":[\"5\",\"6\",\"05HALF\"]") != NULL, "cone_set carries the labels in guide, firing, guard order");
    TEST_CHECK(strstr(json, "{\"zone\":0,\"placed\":true,\"observed\":false,\"anchored\":true,\"duty_mean_300s\":0.500,\"own_setpoint_c\":1203.25,\"trim_applied_c\":6.00}") != NULL,
               "zone 0: duty mean, own_setpoint_c and trim_applied_c in degC");
    TEST_CHECK(strstr(json, "{\"zone\":1,\"placed\":true,\"observed\":true,\"anchored\":false,\"duty_mean_300s\":null,\"own_setpoint_c\":null,\"trim_applied_c\":null}") != NULL,
               "zone 1: an invalid mean and NaN/inf values are null");
    TEST_CHECK(strstr(json, "nan") == NULL && strstr(json, "inf") == NULL, "never a bare nan or inf");
    TEST_CHECK(strstr(json, "add_30") == NULL, "no add_30");
    /* the none cases */
    st.witness_seg = 0xFF;
    st.witness_placed_mask = 0;
    st.witness_pinned_zone = -1;
    st.witness_cones_frozen = false;
    render_witness(json, sizeof json, &st);
    TEST_CHECK(strstr(json, "\"setup\":false") != NULL && strstr(json, "\"seg\":null,\"pinned_zone\":null,\"cone_set\":null,") != NULL,
               "before setup: seg, pinned_zone and cone_set are null");
    TEST_CHECK(json_looks_complete(json), "still complete");
}

static void test_witness_json_limited_by_add_max(void)
{
    TEST_SECTION("witness limited_by string is add_max (JSON name, the limit is 45 min now)");
    TEST_CHECK(strcmp(witness_limited_by_name(WITNESS_LIM_ADD_MAX), "add_max") == 0, "add_max");
    for (int i = (int)WITNESS_LIM_NONE; i <= (int)WITNESS_LIM_ADD_MAX; i++)
        TEST_CHECK(strcmp(witness_limited_by_name((witness_limited_by_t)i), "add_30") != 0, "no reason is called add_30");
}

/* WP10b: the stub of the route's witness hook (profiles_live_witness_http.c wit_witness_extra) at its worst case: the learned-start / predicted-cones cache
 * entry fills run 48 + WIT_CACHE_JSON 448 + cone_set_pre 80 = 576 B. One complete `"stub":"xxx...",` member of exactly 576 bytes. */
static size_t stub_witness_hook_576(char *json, size_t cap, size_t o, const profile_exec_status_t *st)
{
    (void)st;
    char buf[577];
    const size_t head = strlen("\"stub\":\""), tail = strlen("\",");
    memset(buf, 'x', sizeof(buf));
    memcpy(buf, "\"stub\":\"", head);
    memcpy(buf + 576 - tail, "\",", tail);
    buf[576] = '\0';
    if (o + 576 >= cap) return o;
    memcpy(json + o, buf, 577);
    return o + 576;
}

static void test_witness_json_worst_case_fits_budget(void)
{
    TEST_SECTION("append_witness_json -- three zones, every field at its longest, fits the +768 B budget and the buffer");
    static profile_exec_status_t st;
    fill_worst_case_status(&st);
    st.state = PROFILE_EXEC_RUNNING;
    st.witness_seg = 11;
    st.witness_hot_start = true;
    st.witness_pre_done = true;
    st.witness_placed_mask = 0x07;
    st.witness_observed_mask = 0x07;
    st.witness_anchored_mask = 0x07;
    st.witness_scheduled_dwell_min = -1234;
    st.witness_added_min = -1234;
    st.witness_headroom_min = -1234;
    st.witness_net_min = -12345;
    st.witness_seq = 65535;
    st.witness_cone_gen = 65535;
    st.witness_pinned_zone = 2;
    st.witness_cones_frozen = true;
    st.witness_look_due = 3;        /* WP11: "followup" is the longest name */
    st.witness_look_eta_min = 32000; /* the widest eta */
    st.witness_look_note = 1;        /* "step_no_hold" */
    for (int i = 0; i < 3; i++) st.witness_cone_set[i] = 2; /* longest label: 05HALF */
    for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        st.zones[z].active = true;
        st.zones[z].duty_mean_valid = true;
        st.zones[z].duty_mean_300s = 0.999f;
        st.zones[z].own_setpoint_c = -1234.56f;
        st.zones[z].trim_applied_c = -25.0f;
    }
    static char json[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
    size_t base = (size_t)snprintf(json, sizeof json, "{");
    size_t o = append_witness_json(json, sizeof json, base, &st, fake_cone_label); /* hook NULL: the object alone */
    const size_t wlen0 = o - base + 48; /* + the trim_drop object ("trim_drop":{"mask":255,"why":255,"zone":255},) appended after it */
    printf("  witness worst case: %zu bytes of the 960 B budget (hook NULL)\n", wlen0);
    TEST_CHECK(wlen0 + 64 <= 960, "the witness object (+ trim_drop) fits the 960 B added to the profile_exec buffer with margin");
    /* WP10b: with the route's hook (stubbed at its 576 B worst case) the object plus hook fits 896 + the hook budget */
    dashboard_json_set_witness_extra(stub_witness_hook_576);
    base = (size_t)snprintf(json, sizeof json, "{");
    o = append_witness_json(json, sizeof json, base, &st, fake_cone_label);
    dashboard_json_set_witness_extra(NULL);
    const size_t wlen = o - base + 48;
    printf("  witness worst case with the 576 B hook: %zu bytes of %d\n", wlen, 896 + DASHBOARD_JSON_WITNESS_HOOK_BUDGET);
    TEST_CHECK(strstr(json, "\"stub\":\"xxx") != NULL && wlen - wlen0 == 576, "the stub hook's 576 B are in the rendered object");
    TEST_CHECK(wlen + 64 <= 960 + DASHBOARD_JSON_WITNESS_HOOK_BUDGET, "the witness object + trim_drop + the 576 B hook fit the buffer budget with 64 B margin");
    TEST_CHECK(strstr(json, "\"look_due\":\"followup\",\"look_eta_min\":32000,\"look_note\":\"step_no_hold\",") != NULL, "the WP11 look fields are in the worst case");
    /* a full document: witness + the zones array + the closing brace stays complete inside the real buffer */
    o = append_zone_status_json(json, sizeof json, o, &st, false);
    if (o + 1 < sizeof json) json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json), "witness + zones render complete JSON in DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE");
    /* clamped, never past cap */
    char small[64];
    size_t s = append_witness_json(small, sizeof small, 0, &st, fake_cone_label);
    TEST_CHECK(s <= sizeof small - 1 && strlen(small) == s, "an undersized buffer is clamped and NUL-terminated");
    dashboard_json_set_witness_extra(NULL);
}


/* M2 (dashclarity review): the WHOLE GET /api/profile_exec document at worst-case widths, rendered by the same
 * dashboard_json_format_exec_status() the handler calls, for RUNNING with a last_run record and for FAULTED with maximum-length
 * escaped reasons, at every zone. A zone or the aux array silently dropped by a too-small buffer fails here. */
static size_t whole_doc_render(char *json, size_t cap, bool faulted, size_t *out_zone_count, bool *out_has_aux)
{
    static profile_exec_status_t st;
    fill_worst_case_status(&st);
    st.state = faulted ? PROFILE_EXEC_FAULTED : PROFILE_EXEC_RUNNING;
    st.profile_id = 255; st.zone_mask = 255; st.segment_index = 255; st.segment_count = 255;
    st.target_c = -1234.56f; st.segment_elapsed_s = 0xFFFFFFFFu; st.dwell_remaining_s = 0xFFFFFFFFu;
    st.ramp_lock_held = false; st.ramp_lock_lagging_mask = 255;
    st.ramp_stretch_segment_s = -1234.56f; st.ramp_stretch_total_s = -1234.56f; st.ramp_dwell_credit_applied_s = -1234.56f;
    st.fault_guard = 255; st.zone_blocked_mask = 255;
    memset(st.profile_name, '"', sizeof(st.profile_name) - 1); st.profile_name[sizeof(st.profile_name) - 1] = '\0';
    if (faulted) { memset(st.fault_reason, '"', sizeof(st.fault_reason) - 1); st.fault_reason[sizeof(st.fault_reason) - 1] = '\0'; }
    else { memset(st.pause_reason, '"', sizeof(st.pause_reason) - 1); st.pause_reason[sizeof(st.pause_reason) - 1] = '\0'; }
    st.witness_seg = 11; st.witness_hot_start = true; st.witness_pre_done = true;
    st.witness_placed_mask = 0x07; st.witness_observed_mask = 0x07; st.witness_anchored_mask = 0x07;
    st.witness_scheduled_dwell_min = -1234; st.witness_added_min = -1234; st.witness_headroom_min = -1234; st.witness_net_min = -12345;
    st.witness_seq = 65535; st.witness_cone_gen = 4294967295u; st.witness_pinned_zone = 2; st.witness_cones_frozen = true;
    st.witness_look_due = 3; st.witness_look_eta_min = 32000; st.witness_look_note = 1; st.hold_clock = 2; st.hot_stop_zone = 2; st.hot_stop_c = 9999.9f;
    for (int i = 0; i < 3; i++) st.witness_cone_set[i] = 2;
    st.ct_norm_drift_mask = 0x07;
    for (uint8_t tz = 0; tz < MAX31856_CHANNEL_COUNT; tz++) { st.tc_drop_n[tz] = 65535u; st.tc_drop_s[tz] = 65535u; } /* tcdrop: the widest values */
    st.tc_fall_mask = 255u; st.tc_held_mask = 255u; /* tcdrop LOW 6: the tags are part of the real worst case */
    for (uint8_t tz = 0; tz < MAX31856_CHANNEL_COUNT; tz++) st.tc_step_c[tz] = -999; /* tcstep: the widest values are part of the real worst case */
    st.ct_none_mask = 0x87; /* G12: present in the worst-case document */ st.ct_silent_mask = 7; st.at_warmup_hold = 1; /* NOTICES: the two new conditional keys too */
    for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        st.zones[z].duty_mean_valid = true; st.zones[z].duty_mean_300s = 0.999f;
        st.zones[z].own_setpoint_c = -1234.56f; st.zones[z].trim_applied_c = -25.0f;
        st.ct_norm_drift_a[z] = -1234.5f;
        if (faulted) st.zones[z].faulted = true;
    }
    profile_exec_weak_release_t wr;
    memset(&wr, 0, sizeof wr);
    wr.zone = -1; wr.mask = 255; wr.reason = 3; wr.held_s = 99999999.0f; wr.e = -1.234f; wr.s = -1.234f; wr.boot_fs = 1; wr.boot_reason = 7; wr.boot_mask = 255; /* FSNOTICE-REBOOT: part of the worst case */
    run_state_record_t rec;
    memset(&rec, 0, sizeof rec);
    rec.profile_id = 255; rec.zone_mask = 255; rec.segment_index = 255; rec.segment_count = 255; rec.fault_guard = 255;
    rec.dwelling = 1; rec.weak_mask = 255; rec.weak_reason = 255; rec.target_c = -1234.56f;
    rec.segment_elapsed_s = 0xFFFFFFFFu; rec.uptime_s = 0xFFFFFFFFu;
    memset(rec.profile_name, '"', sizeof(rec.profile_name) - 1);
    memset(rec.fault_reason, '"', sizeof(rec.fault_reason) - 1);
    dashboard_json_set_witness_extra(stub_witness_hook_576);
    char plan_ahead[DASHBOARD_JSON_PLAN_AHEAD_MAX]; /* PLAN-LEFT: the worst case, 25 points at full width */
    size_t pa = 0;
    plan_ahead[pa++] = '[';
    for (int pi = 0; pi < 25; pi++) pa += (size_t)snprintf(plan_ahead + pa, sizeof plan_ahead - pa, "%s[4294967295,-1234.5]", pi ? "," : "");
    plan_ahead[pa++] = ']'; plan_ahead[pa] = '\0';
    char runs[RUNK_JSON_MAX]; /* COOLING M1: the worst case, 32 pairs of 10-digit seconds, and the autotune test temperature at full width */
    {
        runk_list_t rl;
        runk_clear(&rl);
        rl.n = RUNK_MAX;
        for (unsigned ri = 0; ri < RUNK_MAX; ri++) { rl.e[ri].kind = (uint8_t)(ri % 4u); rl.e[ri].s = 4294967295u; }
        TEST_CHECK(runk_json(&rl, runs, sizeof runs) > 0, "the worst-case run list fits RUNK_JSON_MAX");
    }
    size_t n = dashboard_json_format_exec_status(json, cap, &st, faulted ? "faulted" : "running", "-9223372036854775808", 0xFFFFFFFFu,
                                                 "-9223372036854775808", true, plan_ahead, &wr, &rec, true, "interrupted", 255, 255, 255, fake_cone_label, true, 4294967295u, 4294967290u,
                                                 runs, -1234.5f);
    TEST_CHECK(strstr(json, "\"runs\":[0,4294967295,1,4294967295,") != NULL && strstr(json, "\"at_test_c\":-1234.5,") != NULL, "COOLING M1/M3: runs and at_test_c are in the fixed part, at full width");
    TEST_CHECK(strstr(json, "\"boot_fs\":{\"reason\":\"heatwork_end\",\"mask\":255}") != NULL, "FSNOTICE-REBOOT: the stored finished-short reason and mask are in the weak_release object");
    wr.boot_reason = 200;
    dashboard_json_format_exec_status(json, cap, &st, faulted ? "faulted" : "running", "-9223372036854775808", 0xFFFFFFFFu,
                                      "-9223372036854775808", true, plan_ahead, &wr, &rec, true, "interrupted", 255, 255, 255, fake_cone_label, true, 4294967295u, 4294967290u,
                                      runs, -1234.5f);
    TEST_CHECK(strstr(json, "\"boot_fs\":{\"reason\":\"other\",\"mask\":255}") != NULL, "FSNOTICE-REBOOT: a stored reason this build does not know is named other");
    static const char *const lb_name[2] = {"overfire_end", "slow_end"};
    for (unsigned lb = 0; lb < 2u; lb++) {
        wr.boot_reason = (uint8_t)(8u + lb);
        char want[64], wj[900];
        snprintf(want, sizeof(want), "\"boot_fs\":{\"reason\":\"%s\",", lb_name[lb]);
        size_t wo = dashboard_exec_append_weak_release_json(wj, sizeof(wj), 0, &wr);
        wj[wo] = '\0';
        TEST_CHECK(strstr(wj, want) != NULL, "FSNOTICE-REBOOT: the two LEADBACK end reasons keep their names after a reboot");
    }
    wr.boot_reason = 7;
    dashboard_json_format_exec_status(json, cap, &st, faulted ? "faulted" : "running", "-9223372036854775808", 0xFFFFFFFFu,
                                      "-9223372036854775808", true, plan_ahead, &wr, &rec, true, "interrupted", 255, 255, 255, fake_cone_label, true, 4294967295u, 4294967290u,
                                      runs, -1234.5f);
    dashboard_json_set_witness_extra(NULL);
    TEST_CHECK(strstr(json, "\"zone_blocked_mask\":") != NULL && strstr(json, ",\"at_hold_max_left_s\":4294967295,\"at_relay_need_s\":4294967290,") != NULL, "ATDWELL-A: the public exec document carries the hold's latest end and testing time (the worst case, 10 digits each, still fits the measured budget)");
    size_t zc = 0;
    const char *zs = NULL;
    for (const char *p = json; (p = strstr(p, "\"zones\":[")) != NULL; p += 9) zs = p; /* the LAST one: witness carries its own zones array */
    for (const char *p = zs; p && (p = strstr(p, "{\"zone\":")) != NULL; p += 9) zc++;
    *out_zone_count = zc;
    *out_has_aux = strstr(json, "\"aux\":[") != NULL;
    return n;
}

static void test_plan_ahead_render(void)
{
    TEST_SECTION("dashboard_json_render_plan_ahead: points from now, null when unknown or not running");
    static profile_exec_status_t st;
    profile_plan_point_t pts[25];
    char out[DASHBOARD_JSON_PLAN_AHEAD_MAX];
    memset(&st, 0, sizeof(st));
    st.state = PROFILE_EXEC_RUNNING;
    st.segment_count = 2;
    st.segments[0].target_c = 400.0f; st.segments[0].ramp_c_per_hr = 600.0f; st.segments[0].dwell_min = 60;
    st.segments[1].target_c = 700.0f; st.segments[1].ramp_c_per_hr = 300.0f; st.segments[1].dwell_min = 60; /* hold extended */
    st.segment_index = 1; st.dwelling = false; st.target_c = 420.0f;
    size_t n = dashboard_json_render_plan_ahead(&st, pts, 25, out, sizeof out);
    TEST_CHECK(strcmp(out, "[[0,420.0],[3360,700.0],[6960,700.0]]") == 0 && n == strlen(out), "extended last hold: the points come from the live table, relative to now");
    st.segment_index = 0; st.dwelling = true; st.target_c = 400.0f; st.dwell_remaining_s = 120;
    dashboard_json_render_plan_ahead(&st, pts, 25, out, sizeof out);
    TEST_CHECK(strcmp(out, "[[0,400.0],[120,400.0],[3720,700.0],[7320,700.0]]") == 0, "mid-hold: dwell remainder, then the later segments");
    st.segments[1].ramp_c_per_hr = 0.0f;
    n = dashboard_json_render_plan_ahead(&st, pts, 25, out, sizeof out);
    TEST_CHECK(strcmp(out, "null") == 0 && n == 4, "a zero-rate segment still ahead: null");
    st.segments[1].ramp_c_per_hr = 300.0f;
    st.state = PROFILE_EXEC_DONE;
    dashboard_json_render_plan_ahead(&st, pts, 25, out, sizeof out);
    TEST_CHECK(strcmp(out, "null") == 0, "done: no future plan");
    st.state = PROFILE_EXEC_FAULTED;
    dashboard_json_render_plan_ahead(&st, pts, 25, out, sizeof out);
    TEST_CHECK(strcmp(out, "null") == 0, "faulted: no future plan");
    st.state = PROFILE_EXEC_PAUSED;
    dashboard_json_render_plan_ahead(&st, pts, 25, out, sizeof out);
    TEST_CHECK(strncmp(out, "[[0,400.0]", 10) == 0, "paused: the plan is still given");
    char tiny[12];
    dashboard_json_render_plan_ahead(&st, pts, 25, tiny, sizeof tiny);
    TEST_CHECK(strcmp(tiny, "null") == 0, "a buffer too small gives null, never a truncated plan");
}

static void test_exec_whole_document_worst_case_fits_buffer(void)
{
    TEST_SECTION("GET /api/profile_exec whole document -- RUNNING with last_run, and FAULTED with maximum escaped reasons, all zones + aux present, fits the buffer with margin");
    static char json[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
    static char big[32768]; /* measure the true worst case without the production cap getting in the way */
    for (int faulted = 0; faulted < 2; faulted++) {
        size_t zc = 0; bool aux = false;
        const size_t true_len = whole_doc_render(big, sizeof big, faulted != 0, &zc, &aux);
        printf("  /api/profile_exec TRUE worst case (%s, unclamped): %zu bytes\n", faulted ? "FAULTED" : "RUNNING", true_len);
        TEST_CHECK(true_len + 256 <= (size_t)DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "the unclamped worst-case document plus 256 B of margin fits DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE");
        size_t n = whole_doc_render(json, sizeof json, faulted != 0, &zc, &aux);
        printf("  /api/profile_exec worst case (%s): %zu bytes of DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE=%d\n", faulted ? "FAULTED" : "RUNNING",
               n, (int)DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE);
        TEST_CHECK(json_looks_complete(json), "the whole document is complete, balanced JSON");
        TEST_CHECK(zc == MAX31856_CHANNEL_COUNT, "every active zone is present in zones[] (none silently dropped)");
        TEST_CHECK(aux, "the aux array is present");
        TEST_CHECK(strstr(json, "\"last_run\":{\"present\":true") != NULL, "last_run is present");
        TEST_CHECK(strstr(json, "\"ct_drift\":7,") != NULL, "ct_drift is present");
        { /* the web Stop bar reads autotune_active at the top level (public, no login), before total_planned_s */
            const char *pa = strstr(json, "\"autotune_active\":true,");
            const char *pt = strstr(json, "\"total_planned_s\"");
            TEST_CHECK(pa && pt && pa < pt && strstr(pa + 1, "\"autotune_active\"") == NULL, "autotune_active is a top-level key, once");
            static profile_exec_status_t idle; static char one[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
            memset(&idle, 0, sizeof idle);
            (void)dashboard_json_format_exec_status(one, sizeof one, &idle, "idle", "null", 0, "null", false, NULL, &(profile_exec_weak_release_t){0}, NULL, false, NULL, 0, 0, 0, fake_cone_label, false, 0u, 0u, NULL, NAN);
            TEST_CHECK(strstr(one, "\"autotune_active\":false,") != NULL && json_looks_complete(one), "no autotune: autotune_active is false and the document is complete");
            TEST_CHECK(strstr(one, "finish_short") == NULL, "no missed target: the key is absent");
            idle.finish_short = true; idle.target_shortfall_c = 12.34f;
            (void)dashboard_json_format_exec_status(one, sizeof one, &idle, "done", "null", 0, "null", false, NULL, &(profile_exec_weak_release_t){0}, NULL, false, NULL, 0, 0, 0, fake_cone_label, false, 0u, 0u, NULL, NAN);
            TEST_CHECK(strstr(one, "\"finish_short\":true,\"target_shortfall_c\":12.3,") != NULL && json_looks_complete(one), "a missed target is in the status document");
            TEST_CHECK(strstr(one, "finish_short_zones") == NULL, "all zones missed or not known: no zone key");
            idle.finish_short = pe_fs_pack(true, false, 0x05u);
            (void)dashboard_json_format_exec_status(one, sizeof one, &idle, "done", "null", 0, "null", false, NULL, &(profile_exec_weak_release_t){0}, NULL, false, NULL, 0, 0, 0, fake_cone_label, false, 0u, 0u, NULL, NAN);
            TEST_CHECK(strstr(one, "\"finish_short\":true,\"target_shortfall_c\":12.3,\"finish_short_zones\":5,") != NULL && json_looks_complete(one), "only some zones missed: they are named by mask");
            idle.finish_short = pe_fs_pack(true, true, 0x01u);
            (void)dashboard_json_format_exec_status(one, sizeof one, &idle, "done", "null", 0, "null", false, NULL, &(profile_exec_weak_release_t){0}, NULL, false, NULL, 0, 0, 0, fake_cone_label, false, 0u, 0u, NULL, NAN);
            TEST_CHECK(strstr(one, "finish_short") == NULL && json_looks_complete(one), "the run flag is set but the planned heat work was reached: nothing is told");
        }
        { /* the page reads st.witness.hold_clock: the key must sit INSIDE the witness object of the whole document, once, before its zones[] */
            const char *pw = strstr(json, "\"witness\":{");
            const char *ph = strstr(json, "\"hold_clock\":2,");
            const char *pz = pw ? strstr(pw, "\"zones\":[") : NULL;
            TEST_CHECK(pw && ph && pz && pw < ph && ph < pz && strstr(ph + 1, "\"hold_clock\"") == NULL, "hold_clock is inside the witness object (witness.hold_clock), exactly once");
        }
        TEST_CHECK(strstr(json, "\"tc_drops\":[65535,65535,65535],\"tc_drop_s\":[65535,65535,65535],\"zones\"") != NULL || strstr(json, "\"tc_drops\":[65535,65535,65535],\"tc_drop_s\":[65535,65535,65535],") != NULL, "tcdrop: the dropout arrays are present (widest values) before the zones");
        TEST_CHECK(strstr(json, "\"tc_fall\":15,") != NULL && strstr(json, "\"tc_held\":255,\"tc_noise\":7,") != NULL, "tcdrop LOW 6 + TCNOISE: the worst-case document carries tc_fall (the dropout bits only), tc_held and tc_noise (the margin is the real one)");
        TEST_CHECK(strstr(json, "\"tc_step\":[-999,-999,-999],") != NULL, "tcstep: the worst-case document carries the step sizes (the margin below is the real one)");
        TEST_CHECK(n + 256 <= (size_t)DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE, "worst case fits with at least 256 B of margin");
    }
    /* the check can fail: the same document into a buffer 40 B short of its own length loses part of the aux array */
    static char small[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
    size_t zc = 0; bool aux = false;
    size_t full = whole_doc_render(json, sizeof json, true, &zc, &aux);
    int aux_full = 0, aux_cut = 0;
    for (const char *p = json; (p = strstr(p, "\"actuated_on\"")) != NULL; p += 5) aux_full++;
    (void)whole_doc_render(small, full - 40, true, &zc, &aux);
    for (const char *p = small; (p = strstr(p, "\"actuated_on\"")) != NULL; p += 5) aux_cut++;
    TEST_CHECK(aux_full == AUX_OUTPUTS_COUNT && aux_cut < aux_full, "a buffer too small for the worst case loses document content (this test would go red)");
}

static void test_exec_tail_order_and_full_document(void)
{
    TEST_SECTION("append_exec_witness_zones_json -- witness, trim_drop, comma, zones, in that order, real appenders, worst case in the real buffer");
    static profile_exec_status_t st;
    fill_worst_case_status(&st);
    st.state = PROFILE_EXEC_RUNNING;
    st.witness_seg = 11;
    st.witness_placed_mask = 0x07;
    st.witness_observed_mask = 0x07;
    st.witness_anchored_mask = 0x07;
    st.witness_scheduled_dwell_min = -1234;
    st.witness_added_min = -1234;
    st.witness_headroom_min = -1234;
    st.witness_net_min = -12345;
    st.witness_seq = 65535;
    st.witness_cone_gen = 4294967295u;
    st.witness_pinned_zone = 2;
    st.witness_cones_frozen = true;
    st.witness_look_due = 3;
    st.witness_look_eta_min = 32000;
    st.witness_look_note = 1;
    st.hold_clock = 2;
    st.hot_stop_zone = 2; st.hot_stop_c = 9999.9f; /* CL-03 bound: the widest value */
    st.ct_norm_drift_mask = 255; /* ctnormdrift: the widest value */
    st.ct_none_mask = 255; /* G12: the widest value ("ct_none":255, is the longest form) */
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) st.ct_norm_drift_a[i] = 999.94f;
    for (int i = 0; i < 3; i++) st.witness_cone_set[i] = 2;
    for (int z = 0; z < MAX31856_CHANNEL_COUNT; z++) {
        st.zones[z].active = true;
        st.zones[z].duty_mean_valid = true;
        st.zones[z].duty_mean_300s = 0.999f;
        st.zones[z].own_setpoint_c = -1234.56f;
        st.zones[z].trim_applied_c = -25.0f;
    }
    static char json[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
    dashboard_json_set_witness_extra(stub_witness_hook_576); /* WP10b: the route's hook at its worst case */
    size_t o = (size_t)snprintf(json, sizeof json, "{");
    const size_t base = o;
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 255, 255, 255);
    dashboard_json_set_witness_extra(NULL);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json), "complete JSON");
    const char *w = strstr(json, "\"witness\":{");
    const char *t = strstr(json, "\"trim_drop\":{\"mask\":255,\"why\":255,\"zone\":255},");
    const char *z = t ? strstr(t, "\"zones\":[") : NULL; /* the witness object has its own zones array: look after trim_drop */
    TEST_CHECK(w && t && z && w < t && t < z, "order: witness, trim_drop (with its comma), zones");
    TEST_CHECK(strstr(json, "\"cone_gen\":4294967295") != NULL, "the 32-bit cone generation is not truncated");
    {
        const char *cd = strstr(t, "\"ct_drift\":255,\"ct_drift_a\":[");
        TEST_CHECK(cd != NULL && cd == t + strlen("\"trim_drop\":{\"mask\":255,\"why\":255,\"zone\":255},"), "ctnormdrift: ct_drift sits between trim_drop and zones, worst case 255");
    }
    const size_t tail = o - base;
    printf("  exec tail worst case (witness + trim_drop + zones): %zu bytes; buffer %d\n", tail, (int)DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE);
    {
        static char zj[DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE];
        size_t zo = (size_t)snprintf(zj, sizeof zj, "{");
        const size_t zbase = zo;
        zo = append_zone_status_json(zj, sizeof zj, zo, &st, false);
        const size_t added = tail - (zo - zbase);
        printf("  witness + trim_drop added over the zones array: %zu bytes (fixed part grew 768 -> 896)\n", added);
        TEST_CHECK(added + 64 <= 960 + DASHBOARD_JSON_WITNESS_HOOK_BUDGET, "witness + trim_drop + the 576 B hook fit the 896 B + hook budget added to the fixed part with 64 B margin");
    }
    dashboard_json_set_witness_extra(NULL);
    /* IDLE: no witness object, the trim_drop and zones still follow */
    st.state = PROFILE_EXEC_IDLE;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"witness\"") == NULL && strstr(json, "\"trim_drop\":{\"mask\":0") == json + 1,
               "IDLE: no witness, trim_drop first");
    TEST_CHECK(strstr(json, "\"ct_drift\":255,") != NULL, "ctnormdrift: the key is always present (the mask comes from the snapshot)");
    TEST_CHECK(strstr(json, "\"ct_none\":255,\"zones\":[") != NULL, "G12: ct_none is emitted when non-zero, right after ct_drift_a and before the zones");
    st.ct_none_mask = 0;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "ct_none") == NULL, "G12: ct_none is absent when zero");
    st.ct_silent_mask = 255;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"ct_silent\":255,\"zones\":[") != NULL, "SENSOR-SILENT: ct_silent is emitted when non-zero, right before the zones");
    st.ct_silent_mask = 0;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "ct_silent") == NULL, "SENSOR-SILENT: ct_silent is absent when zero");
    st.ct_norm_drift_mask = 0;
    for (int i = 0; i < MAX31856_CHANNEL_COUNT; i++) st.ct_norm_drift_a[i] = 0.0f;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"ct_drift\":0,\"ct_drift_a\":[0.0,0.0,0.0],\"zones\":[") != NULL, "ctnormdrift: no notice reads 0");
    st.ct_norm_drift_mask = 5;
    st.ct_norm_drift_a[0] = 13.04f; st.ct_norm_drift_a[2] = 5.0f; st.ct_norm_drift_a[1] = NAN;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"ct_drift\":5,\"ct_drift_a\":[13.0,0.0,5.0],\"zones\":[") != NULL, "ctnormdrift: the means print with one decimal, NaN prints 0.0");
    st.tc_drop_n[0] = 2; st.tc_drop_n[1] = 0; st.tc_drop_n[2] = 1; st.tc_drop_s[0] = 7; st.tc_drop_s[1] = 0; st.tc_drop_s[2] = 4;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"ct_drift_a\":[13.0,0.0,5.0],\"tc_drops\":[2,0,1],\"tc_drop_s\":[7,0,4],\"zones\":[") != NULL, "tcdrop: the arrays follow ct_drift_a, before the zones");
    TEST_CHECK(strstr(json, "tc_step") == NULL, "tcstep: absent when no zone has a persisting step");
    st.tc_step_c[1] = -60;
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"tc_drop_s\":[7,0,4],\"tc_step\":[0,-60,0],\"zones\":[") != NULL, "tcstep: the signed sizes follow the dropout arrays, before the zones");
    TEST_CHECK(strstr(json, "tc_noise") == NULL, "TCNOISE: absent when no zone's reading follows its own heater");
    st.tc_fall_mask = (uint8_t)(PE_TC_NOISE_BIT0 << 1); /* zone 2 only, no dropout bit */
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"tc_noise\":2,") != NULL && strstr(json, "tc_fall") == NULL, "TCNOISE: tc_noise carries the zone bits (bit n = zone n+1) and the dropout key tc_fall does not see the noise bits");
    st.tc_fall_mask = (uint8_t)(PE_TC_NOISE_MASK | 0x01u);
    o = (size_t)snprintf(json, sizeof json, "{");
    o = append_exec_witness_zones_json(json, sizeof json, o, &st, fake_cone_label, 0, 0, 0);
    json[o++] = '}';
    json[o] = '\0';
    TEST_CHECK(json_looks_complete(json) && strstr(json, "\"tc_fall\":1,") != NULL && strstr(json, "\"tc_noise\":7,") != NULL, "TCNOISE: all three zones latched next to a dropout episode of zone 1: both keys exact");
}

static void test_trim_drop_json(void)
{
    TEST_SECTION("append_trim_drop_json -- mask, why and zone, no trailing comma");
    char json[96];
    size_t o = json_append_clamped(json, sizeof json, 0, "{\"ok\":true,");
    o = append_trim_drop_json(json, sizeof json, o, 5, 2, 0);
    json_append_clamped(json, sizeof json, o, "}");
    TEST_CHECK(strcmp(json, "{\"ok\":true,\"trim_drop\":{\"mask\":5,\"why\":2,\"zone\":0}}") == 0, "the start-answer shape");
    o = append_trim_drop_json(json, sizeof json, 0, 0, 0, 0);
    TEST_CHECK(strcmp(json, "\"trim_drop\":{\"mask\":0,\"why\":0,\"zone\":0}") == 0, "none dropped");
}

static void run_test_dashboard_json(void)
{
    test_witness_json_absent_while_idle();
    test_witness_json_fields_units_and_nulls();
    test_witness_json_limited_by_add_max();
    test_witness_json_worst_case_fits_budget();
    test_trim_drop_json();
    test_exec_tail_order_and_full_document();
    test_plan_ahead_render();
    test_exec_whole_document_worst_case_fits_buffer();
    test_json_escape_doubles_every_quote_and_backslash();
    test_json_escape_control_bytes();
    test_control_status_json_is_complete_and_well_formed_at_3_zones();
    test_exec_status_json_is_complete_and_well_formed_at_3_zones();
    test_exec_status_json_carries_aux_array();
    test_status_aux_block_content_and_source();
    test_truncation_is_logged_and_still_produces_valid_json();
    test_json_append_clamped_never_walks_past_cap();
    test_heap_allocated_worst_case_render_matches_stack_sizing();
    test_firing_history_json_is_complete_and_well_formed_at_full_depth();
    test_autotune_status_json_reports_sub_phase_distinctly();
    test_autotune_status_json_reports_relay_model_fields();
    test_autotune_status_json_worst_case_fits_buffer();
    test_status_json_worst_case_render_fits_documented_buffer();
    test_status_json_mutation_shrink_buffer_goes_red();
    test_status_json_mutation_field_creep_goes_red();
    test_diag_json_worst_case_render_fits_documented_buffer();
    test_diag_json_content_is_complete_and_correctly_valued();
    test_diag_json_mutation_field_creep_goes_red();
    test_etag_fnv1a_known_vectors_and_format();
    test_etag_if_none_match_decision();
}

int main(void)
{
    run_test_dashboard_json();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    if (g_test_failures > 0) {
        printf("%d FAILURE(S)\n", g_test_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
