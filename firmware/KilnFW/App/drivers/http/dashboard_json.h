// dashboard_json -- pure JSON-string-building helpers shared by dashboard_http.c's
// status/control handlers. Split out of dashboard_http.c (Opus review, blocker 1
// round 3: /api/control was silently emitting invalid JSON at 3 zones, and the
// fix needed a host test that renders the real per-zone object -- but
// dashboard_http.c #includes lvgl_port.h at file scope, which pulls in the LCD/
// touch driver stack (ILI9488.h's __attribute__((format(printf,...))), a GCC
// extension MSVC's host toolchain does not understand), so the whole
// translation unit cannot compile on the host build no matter how many
// ESP-IDF stub headers are added. These two functions have no such
// dependency -- they only ever touch profile_exec_status_t and a caller-owned
// char buffer -- so moving them here makes them host-testable without
// inventing a stub wall for hardware this code never touches. NOTE: this was
// NOT a verbatim, behavior-preserving move -- three fields (ff_hold_used_matrix,
// ff_hold_infeasible, ff_membership_change_count) were added to both format
// strings and their argument lists in the same commit that did the move, and
// the truncation path has since grown an ESP_LOGE + always-closed-bracket
// behavior it didn't originally have (see append_zone_status_json()'s own
// doc comment below). Treat this file as the current, evolving source of
// truth for these two functions, not a frozen copy of dashboard_http.c's.
//
// Every call site in dashboard_http.c keeps calling json_escape()/
// append_zone_status_json() by the same names -- this split changes where the
// two functions are DEFINED, not their signatures.
#ifndef DASHBOARD_JSON_H
#define DASHBOARD_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "autotune_engine.h"
#include "profile_executor.h"
#include "profile_feasibility.h"
#include "run_state.h" /* run_state_record_t (the last_run breadcrumb) */

/* Buffer-size expressions shared with dashboard_http.c's two call sites and
 * with test_dashboard_json.c, so the test can never go stale against a
 * reverted/changed handler buffer without itself failing to compile against
 * the same macro the handler uses (item 3, firmware cleanup pass: previously
 * the test hardcoded its own copy of these two expressions, so a handler
 * regression to the old undersized buffer would leave the test green). See
 * dashboard_http.c's own call sites for the sizing math these numbers come
 * from. */
/* Per-zone allowance raised from 512 -> 1024 (PID_EXPANSION_PLAN.md Phase 7a
 * dashboard wiring): append_zone_status_json()'s control_fields==false shape
 * (/api/profile_exec only -- /api/control's shape is unaffected) now appends
 * a nested "firing_stats" object per zone (profile_exec_zone_status_t::
 * firing_stats, profile_executor.h). Worst case measured by summing every
 * field's widest %-format output: 8x "%.2f" (mean_error_c, max_overshoot_c,
 * max_undershoot_c, iae_raw_c_s, ramp_err_mean_c, ramp_err_max_c,
 * dwell_err_mean_c, dwell_err_max_c) at up to 8 bytes each ("-1234.56") =
 * 64B, 5x "%lu" (max_overshoot_elapsed_s, max_undershoot_elapsed_s,
 * sample_count, excluded_sample_count, duration_s) at up to 10 bytes each
 * ("4294967295") = 50B, 2x "%u" (max_overshoot_segment,
 * max_undershoot_segment, both uint8_t) at up to 3 bytes each ("255") = 6B,
 * 1x "%.4f" (iae_normalized) at up to 10 bytes ("-1234.5678") = 10B --
 * 130B of values. Static text (keys + punctuation, format specifiers
 * subtracted out) is 342B. 130+342 = 472B worst case.
 *
 * PID_EXPANSION_PLAN.md sec 7.1/7.4 added four more fields to this same
 * shape (ramp_lag_sustained/ramp_lag_held_s/ramp_lag_commanded_rate_c_per_hr/
 * ramp_lag_achieved_rate_c_per_hr): 1x bool (5B "false") + 3x "%.2f" at up
 * to 8B each ("-1234.56") = 24B of values, plus ~115B of keys/punctuation =
 * ~144B more, bringing the worst case to 472+144 = 616B.
 *
 * PID_EXPANSION_PLAN.md sec 7.3 added one more field, "ramp_dwell_credit_s"
 * (1x "%.2f" at up to 8B, "-1234.56"): the key+colon+comma
 * (`"ramp_dwell_credit_s":`, then a trailing comma before the next field)
 * is 24B, plus the 8B value = 32B more, bringing the worst case to
 * 616+32 = 648B.
 *
 * 2026-12-05: a per-zone ,"heatwork":{...} object (heatwork_estimator.h) adds
 * ~110B worst case to this shape (701+110 = ~811B of the 1024 allowance); its next_cone/next_pct pair adds ~25B more (~836B).
 *
 * HP-02 (2026-09-27) added "relay_starved_s" (%.1f, "-1234567.0" = 10B
 * value, 18B key+colon+comma) and "relay_denied_reason" (%u on a uint8_t,
 * "255" = 3B, 22B key+colon+comma) to BOTH shapes: 10+18+3+22 = 53B more,
 * bringing this shape's worst case to 648+53 = 701B. 1024/zone still leaves
 * >320B headroom. See test_dashboard_json.c's fill_worst_case_zone() for the
 * exact widths this measures against.
 *
 * Spare-relay WP-3 added a trailing `,"aux":[...]` array to this shape: up to
 * AUX_OUTPUTS_COUNT (4) objects of
 * `{"relay":4,"commanded_on":false,"actuated_on":false,"rule_reason":255}`
 * = 71B worst case each, plus 1B of separator = 72B x 4 = 288B, plus the
 * `,"aux":[` / `]` framing (9B) = 297B. The history of the fixed part (960 -> 1344 -> 1920 -> ...) is superseded: the real value is the
 * #define below, 4352 + DASHBOARD_JSON_WITNESS_HOOK_BUDGET + MAX31856_CHANNEL_COUNT * 1024 = 8064 B, measured by test_dashboard_json.c (witness object + trim_drop
 * 821 B of its 896 B, 1397 B with the 576 B hook; whole document 7335 B RUNNING / 7431 B FAULTED); the buffer is a PSRAM heap allocation
 * (dashboard_exec_http.c), never a task-stack buffer. */
/* WP10b: the witness object's read-only extension hook (profiles_live_witness_http.c wit_witness_extra: run identity, learned start, predicted cones,
 * cone_set_pre) adds up to 48 + 448 + 80 = 576 B that the 896 B above does not count; DASHBOARD_JSON_WITNESS_HOOK_BUDGET (640 B, 64 B margin) is added to the
 * buffer, a PSRAM heap allocation, so no .dram0.bss. test_dashboard_json.c renders the worst case with a stub hook that fills 448 B. */
#define DASHBOARD_JSON_WITNESS_HOOK_BUDGET 640
/* PLAN-LEFT: the `"plan_ahead":[[s,c],...],` member -- up to 1 + 2 * PROFILE_MAX_SEGMENTS points of at most 24 B ("[4294967295,-1234.5],") plus the key; 640 B (heap). */
#define DASHBOARD_JSON_PLAN_AHEAD_BUDGET 640
#define DASHBOARD_JSON_PLAN_AHEAD_MAX 640
/* dashclarity M2: sized from the measured WHOLE document (test_dashboard_json.c, dashboard_json_format_exec_status: header with fully escaped reasons,
 * weak_release, last_run, witness + hook, trim_drop, ct_drift, 3 zones, aux): 7431 B worst case (FAULTED; 7335 B RUNNING), so 4352 + 640 + 3 * 1024 = 8064 B (4416 + 640 + 3 * 1024 = 8128 B since 2026-12-20: hold_clock and hot_stop_zone / hot_stop_c grew the witness object past its 896 B sub-budget, now 960 B; heap, not internal RAM) ; the G12 `"ct_none":135,` key adds 14 B (7445 B worst case, inside the same sub-budgets)
 * leaves 633 B. The old 2816 fixed part (6528 B) dropped the third zone and the aux array. PSRAM heap (dashboard_exec_http.c): no internal
 * .bss and no task stack. */
#define DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE (5184 + DASHBOARD_JSON_WITNESS_HOOK_BUDGET + DASHBOARD_JSON_PLAN_AHEAD_BUDGET + MAX31856_CHANNEL_COUNT * 1024) /* WP7b: +896 B for the witness object and trim_drop; WP10b: + the hook; stop package LOW-5: +256 B, two further packages add keys */

/* Aux on_time_s/switch_count (uint32, 10B each) add 49B per object, 4 x = ~200B;
 * the fixed part was raised 1344 -> 1920 to carry them. */

/* ROADMAP.md M15 B4 (2026-09-04) raised the /api/control per-zone budget
 * from 448 to 900 -- dashboard_http.c's control_status_get_handler() doc
 * comment (its own call site) has the pre-existing 381B/zone measured
 * worst case this budget already carried; this adds the zone_duty_
 * breakdown_t fields (profile_executor.h) append_zone_status_json()
 * (dashboard_json.c) now appends alongside pid_p/pid_i/pid_d/pid_ff.
 * Twelve new keys, each "%s:%s" style key+colon+comma against a worst-case
 * negative value: bd_ff_hold/bd_ff_climb (%.4f, "-1234.5678"=10B) 24B+25B,
 * bd_coupling_correction (%.4f) 35B, bd_ff_rate_pretaper/bd_ff_rate_
 * posttaper (%.5f, "-1234.56789"=11B) 34B+35B, bd_kp_effective/bd_ki_
 * effective/bd_kd_effective (%.5f) 30B each = 90B, bd_pre_clamp_total
 * (%.4f) 32B, bd_post_clamp_total (%.4f) 33B, bd_load_cap_boost (%.4f)
 * 31B, bd_final_commanded (%.4f, no trailing comma but the closing `}`
 * this budget already accounts for covers that) 31B. Sum: 24+25+35+34+35+
 * 90+32+33+31+31 = 370B. 381+370 = 751B measured worst case. HP-02
 * (2026-09-27) added relay_starved_s/relay_denied_reason here too, the same
 * 53B computed for the profile_exec shape above: 751+53 = 804B. The
 * 2026-10-16 sheath-lag key "tc_lag_corr_c":-327.68, adds 24B: 828B;
 * 900/zone leaves ~71B headroom. See test_dashboard_json.c's fill_worst_case_zone()
 * for the exact widths this measures against -- it fills every new
 * duty_breakdown field at the same -1234.xxxx worst-case magnitude used for
 * every existing %.2f/%.4f field in that helper. */
#define DASHBOARD_JSON_CONTROL_BUF_SIZE      (256 + MAX31856_CHANNEL_COUNT * 900)

/* GET /api/status's own buffer (dashboard_http.c's status_get_handler()) --
 * NOT a per-zone allowance like the two macros above (this endpoint has no
 * zones array), it is the whole response's worst-case size, moved here for
 * the same reason DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE/DASHBOARD_JSON_
 * CONTROL_BUF_SIZE already live here rather than as a local #define in
 * dashboard_http.c: so a host test (test_dashboard_json.c's
 * test_status_json_worst_case_render_fits_documented_buffer() and friends)
 * can reference the SAME constant the handler mallocs, and a revert/shrink
 * of one is a revert/shrink of both. status_get_handler() itself cannot be
 * host-tested directly (dashboard_http.c #includes lvgl_port.h at file
 * scope -- see this file's own top comment), so that test instead renders a
 * field-by-field MIRROR of the handler's APPEND sequence using the same
 * literal format strings and the same real helper functions this handler
 * calls (json_escape(), safety_trip_words_*(), safety_fault_source_words())
 * -- see that test for the exact worst-case value chosen per field, and
 * dashboard_http.c's own status_get_handler() doc comment (right above its
 * `#define DASHBOARD_STATUS_JSON_BUF_SIZE`) for the running sizing math
 * that PREVIOUSLY arrived at 4224. Sizing bug found by the opus review this
 * constant's move addresses: that number was folklore ("~100B headroom"),
 * never defended by anything that would go red on a revert or an
 * unbudgeted field addition -- and once it WAS actually checked (this
 * macro's own test, test_dashboard_json.c's
 * test_status_json_worst_case_render_fits_documented_buffer(), which
 * renders every field, including trip_reason_cause, at its true worst
 * width rather than assuming the byte count of its enclosing buffer), 4224
 * turned out to be 99 bytes too small: the dominant term the old hand
 * arithmetic approximated as "trip_reason_cause at its FULL cause_buf[320]-1
 * capacity" is actually reachable much closer to that cap than the rest of
 * the hand sum assumed once safety_trip_words_cause_numbered()'s S3 case
 * (4 embedded floats) is fed a hostile/corrupted current-sense reading over
 * the isolated UART link (the exact "hostile/uncommissioned current
 * reading" threat this file's own trip_reason_cause sizing comment already
 * named) -- measured 4323 bytes worst case, not "under 4224". Raised to
 * 4480 (same 128-byte-step convention as the earlier 4096->4224 bump) for
 * ~157 bytes of real, test-measured headroom rather than a folklore
 * figure. */
/* RELAY_LIFE_BUDGET.md added ",\"relay_life\":[...]" (5 entries,
 * each up to `{"relay":N,"type":"contactor","cycles":4294967295,"rated":
 * 4294967295,"percent":12345.68,"tier":"error"}` -- ~95B literal/field
 * worst case per entry, ~475B for all five, plus a ~30B "relay_life_tier"
 * field) on top of the existing 4480, which this file's own comment above
 * says had only ~100B of headroom left. Grown to 5120 (+640) rather than
 * shrinking that headroom to near zero -- re-run the standalone harness
 * mentioned above before adding anything further. */
/* CT_COMMISSIONING_PLAN.md step 4 (real-amps display) added three fields
 * after ct_counts: ",\"ct_topology\":\"summed\"" (23B, "summed" is wider than
 * "per_zone" is not true -- "per_zone" is 8 chars vs "summed" 6, so the
 * real worst case is `,"ct_topology":"per_zone"` = 25B, not 23), ",\"ct_
 * fitted\":[false,false,false]" (32B, three "false" worst case), and ",\"ct_
 * summed_attrib_zone\":null" (30B, "null" wider than a single zone-index
 * digit). Worst-case sum: 25+32+30 = 87B. Grown 5120 -> 5248 (+128, same
 * step convention as the two bumps above) for real headroom rather than
 * shaving the existing margin -- see test_dashboard_json.c's
 * render_worst_case_status_json() for the measured total.
 *
 * 2026-09-22: two new unconditional fields on this same endpoint,
 * ",\"safety_s1_abs_max_disabled\":false" (35B) and
 * ",\"safety_s8_rate_guard_disabled\":false" (38B) -- S1/S8 shipping
 * disabled-by-zero, surfaced next to safety_tc_reconfig_gave_up (see
 * dashboard_status_http.c). Measured worst case grew to 5273B, over this
 * buffer's old 5248B size by 25B alone -- not enough headroom left for this
 * file's own required 50B minimum margin. Grown 5248 -> 5376 (+128, same
 * step convention as every prior bump here) rather than shaving margin to
 * the bone again.
 *
 * 2026-09-23: one more unconditional field on the same endpoint,
 * ",\"config_volatile_dirty\":false" (30B) -- SaftyFW's config_store_write_
 * volatile() RAM-only-install tracking (see dashboard_status_http.c). Grown
 * 5376 -> 5504 (+128, same step convention as every prior bump here) rather
 * than shaving margin to the bone. Measured headroom at this size, per
 * test_dashboard_json.c's fill_worst_case_zone()-driven render: 201B. */
/* 2026-10-10: 5760 -> 5888 (+128). cfg_fs_mount.c's format-pending reason
 * buffer grew 96 -> 160 B (review R2ACE L1: the gate text was truncated), so
 * cfg_fs_format_reason can be 64 B longer. PSRAM-allocated. */
/* 2026-11-29: 5888 -> 6016 (+128). Each channel no zone owns now carries ",\"unassigned\":true" (19 B,
 * only when true); the worst case (every channel unassigned) left 42 B. PSRAM-allocated. */
/* 2026-12-26: 6016 -> 6272 (+256). COOLING: the "cooling" object, COOLING_JSON_MAX (224) B worst case. PSRAM-allocated. */
#define DASHBOARD_JSON_STATUS_BUF_SIZE 6272

/* Spare-relay WP-6: /api/status's `"aux":[...]` block, one object per ENABLED
 * aux output (an empty array when none): `{"relay":N,"on":b,"source":"s"}`,
 * relay 1-based (same numbering as /api/aux_outputs and /api/profile_exec's
 * aux[]). source: "rule" while a profile run has claimed the relay (the
 * evaluator owns it, on or off), "manual" for an unclaimed relay that is ON
 * (the idle-only manual toggle), "off" for an unclaimed relay that is OFF.
 * Worst case: "manual" requires on, so the worst entry is
 * `{"relay":4,"on":true,"source":"manual"}` = 39B, x4 + 3 separators +
 * `,"aux":[` / `]` framing (9B) = 168B; dashboard_json.h's
 * DASHBOARD_JSON_STATUS_BUF_SIZE grew 5504 -> 5760 (+256) to carry it.
 * Edge cases: (a) if the run-end OFF write fails, the claim persists into
 * idle (aux_off_pending), so the relay reports "rule" while idle; that is
 * intended, the fail-safe still owns it. (b) when io_read_failed, an unknown
 * relay state is reported as "on":false,"source":"off"; the top-level
 * io_read_failed flag disambiguates it.
 * enabled_mask/claim_mask/on_mask: bit (relay-1). Pure -- no locks, no
 * hardware. Returns false (with *o and the buffer's terminator restored to
 * what they were on entry) if the block does not fit. */
#define DASHBOARD_AUX_SOURCE_OFF    0u
#define DASHBOARD_AUX_SOURCE_MANUAL 1u
#define DASHBOARD_AUX_SOURCE_RULE   2u
uint8_t dashboard_aux_source(bool claimed, bool on);
const char *dashboard_aux_source_str(uint8_t source);
bool dashboard_json_append_aux(char *json, size_t cap, size_t *o, uint8_t enabled_mask, uint8_t claim_mask,
                               uint8_t on_mask);

/* Escapes '"' and '\\' for JSON string embedding. Truncates (never writes
 * past out_cap, always NUL-terminates) rather than overflow -- src is
 * sometimes an operator- or peer-supplied string (profile names, safety-link
 * build strings) that must never be trusted to fit. */
void json_escape(const char *src, char *out, size_t out_cap);

/* Appends `"zones":[...]` (one object per ACTIVE zone) to *o within the
 * caller-owned json/cap buffer, returning the new offset. control_fields
 * selects between /api/profile_exec's exec-lifecycle shape (false) and
 * /api/control's tuning-focused shape (true) -- TODO.md 6A.9 asks for both
 * as separate endpoints with different focuses, not one bloated one.
 *
 * The CALLER is responsible for sizing json[] generously enough that
 * truncation never actually happens on a real, worst-case status (see
 * dashboard_http.c's two call sites for the sizing math, and
 * test_dashboard_json.c for the test that catches a budget going stale the
 * next time a field is added to either JSON shape) -- but if it DOES
 * truncate anyway (a future field addition nobody re-sized for), this stops
 * cleanly rather than emitting invalid JSON: it logs an ESP_LOGE naming the
 * shape (control vs. profile_exec) and the buffer size, then still appends
 * the closing ']' so the caller's own trailing '}' produces a shorter-than-
 * expected but syntactically valid document (fewer zones than expected,
 * still parseable) instead of the pre-fix behavior of returning silently
 * with the array left open, which the caller's '}' turned into unparseable
 * JSON served with HTTP 200 and no error anywhere. */
size_t append_zone_status_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st,
                               bool control_fields);

/* WP7b (docs/WITNESS_CONE.md sec 5.1, 7): the run-level `witness` object of GET /api/profile_exec, appended as `"witness":{...},`
 * (with the trailing comma, before the "zones" array) from the snapshot fields already in `st` -- no copy of any status on the
 * caller's stack. Omitted entirely (returns `o` unchanged) while st->state is IDLE (no firing has run since boot). Temperatures are
 * CELSIUS (the front end converts with temp_unit); a NaN/inf or unknown value is `null`. `limited_by` strings are the
 * witness_limited_by_name() ones ("add_max", never "add_30"). `cone_label` (may be NULL) maps a cone_table index to its label for
 * "cone_set" (labels in guide, firing, guard order); NULL or a NULL return prints the index as a number's string.
 * Fields: seg (null = none), setup, hot_start, pre_done, pinned_zone (null = all sets drive), scheduled_dwell_min, added_min,
 * headroom_min, net_min, seq, cone_gen, cone_set (null until frozen), placed_mask, observed_mask, anchored_mask, and zones[] =
 * {zone, placed, observed, anchored, duty_mean_300s, own_setpoint_c, trim_applied_c} for every active or placed zone. Worst case is
 * about 740 B plus trim_drop, WP11's look_due / look_eta_min / look_note and the cached run / learned_start / pred text (448 B cap): 1304 B worst case in all
 * (test_dashboard_json.c). The object is in GET /api/profile_exec, not /api/status; the test asserts the whole 3-zone document in
 * DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE (5719 of 5888 B). */
/* WP7b: `"trim_drop":{"mask":<zone bits>,"why":<profile_trim_verdict_t, 0 = none>,"zone":<first offending zone>}` -- no trailing comma
 * (the start answer ends the object with it; GET /api/profile_exec appends a comma). Pure: the caller reads profile_executor_get_trim_drop(). */
size_t append_trim_drop_json(char *json, size_t cap, size_t o, uint8_t mask, uint8_t why, uint8_t zone);

/* The tail of GET /api/profile_exec in its fixed order: `"witness":{...},` (omitted while IDLE), `"trim_drop":{...},`, `"ct_drift":<zone bits>,"ct_drift_a":[<mean A per zone, 1 decimal, 0 = none>],` (ctnormdrift: zones whose
 * measured on-current differs from the stored normal_current_a, and the window mean behind each; advice only; always present), then the
 * `"zones":[...]` array (the caller closes the object). Pure, so the order is host-tested with the real appenders. */
size_t append_exec_witness_zones_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st,
                                      const char *(*cone_label)(int cone_index), uint8_t trim_mask, uint8_t trim_why, uint8_t trim_zone);

size_t append_witness_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st,
                           const char *(*cone_label)(int cone_index));

/* WP-WZ: `"weak_release":{...},` (with its trailing comma). Moved here from dashboard_exec_http.c so the whole document is host-testable. */
size_t dashboard_exec_append_weak_release_json(char *json, size_t cap, size_t o, const profile_exec_weak_release_t *wrp);

/* The WHOLE GET /api/profile_exec document, `{` through `}` and the terminator, in its fixed order: run-level header, weak_release,
 * last_run (rec NULL = `"last_run":{"present":false}`), then append_exec_witness_zones_json() (witness, trim_drop, ct_drift, zones, aux).
 * total_planned/remaining are the already-rendered numbers or "null". Pure (no locks, no hardware), clamped like json_append_clamped():
 * a document that does not fit loses its tail, never writes past `cap`. Returns the length (without the terminator). The buffer is a
 * PSRAM heap allocation (dashboard_exec_http.c), so DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE costs no internal .bss and no task stack.
 * test_dashboard_json.c renders the worst case and asserts it fits with margin. */
size_t dashboard_json_format_exec_status(char *json, size_t cap, const profile_exec_status_t *st, const char *state_name,
                                         const char *total_planned, uint32_t elapsed_s, const char *remaining, bool remaining_is_estimate,
                                         const char *plan_ahead, const profile_exec_weak_release_t *wrp, const run_state_record_t *rec, bool rec_interrupted,
                                         const char *rec_phase, uint8_t trim_mask, uint8_t trim_why, uint8_t trim_zone,
                                         const char *(*cone_label)(int cone_index), bool autotune_active, uint32_t at_hold_max_left_s, uint32_t at_relay_need_s,
                                         const char *runs_json, float at_test_c);
/* COOLING M1/M3 (public, ~430 B and ~20 B worst case): runs_json = "[kind,seconds,...]" what the firing did (profile_executor_get_run_kinds_json(); NULL = "[]"),
 * at_test_c = the all-zones autotune's test temperature in C (NaN = none: null). Both follow plan_ahead in the fixed part (fixed part raised 4672 -> 5184 B). */
/* autotune_active (public, ~24 B): an all-zones autotune is active in ANY phase (bring-up, relay phase with the executor IDLE, hand-over, firing). The handler passes
 * the lock-free engine read; false never proves there is no run, only that no autotune was seen. */
/* ATDWELL-A: at_hold_max_left_s / at_relay_need_s (public, ~50 B): the all-zones hold's latest end and predicted testing time, 0 outside the hold, so the logged-out dashboard shows the same
 * sentence as the logged-in one (GET /api/autotune is admin only). A stop-package build adds the boolean autotune_active in the same writer; these two follow it. */

/* PLAN-LEFT: renders the remaining plan from the present state as `[[seconds_from_now,temp_c],...]` into out (the JSON text for
 * "plan_ahead"), or `null` when the run is not RUNNING/PAUSED or a segment still ahead has no determinable time. pts is caller scratch
 * (1 + 2 * PROFILE_MAX_SEGMENTS entries) so no array lands on the httpd stack. Same calculation as the remaining time and the LCD graph.
 * Returns the length written. */
size_t dashboard_json_render_plan_ahead(const profile_exec_status_t *st, profile_plan_point_t *pts, size_t pts_cap, char *out, size_t out_cap);

/* WP10: the witness object's read-only extension hook. The route module registers a function that appends complete `"key":value,` members
 * (the trailing comma included) at json[o..) -- today `"learned_start":{...},` -- so a status poll learns what the learned-start offer needs
 * without any request that writes. NULL (the default, and every host test but the route's) appends nothing. The function must clamp like
 * json_append_clamped() and return the new offset. */
typedef size_t (*dashboard_witness_extra_fn)(char *json, size_t cap, size_t o, const profile_exec_status_t *st);
void dashboard_json_set_witness_extra(dashboard_witness_extra_fn fn);

/* Self-clamping snprintf-append: writes at most one formatted chunk into
 * json[o..cap), and ALWAYS returns an offset <= cap - 1, never more --
 * unlike a bare `o += snprintf(json+o, cap-o, ...)`, which returns
 * snprintf's WOULD-BE length even when truncated, so a caller that keeps
 * chaining appends off that unclamped `o` can walk it past `cap`; the next
 * call's `cap - o` then wraps a size_t and writes out of bounds (dashboard_
 * http.c's autotune_matrix_get_handler hit exactly this after its RGA
 * block's json[] moved off the stack onto the heap during the 2026-08-31
 * httpd_worker stack-overflow fix -- a stack smash before, a heap smash
 * after, neither ever actually reachable at today's MAX31856_CHANNEL_COUNT,
 * but this closes the class regardless of how large a future n/cap gets).
 * Every call clamps immediately, so a long chain of appends into a
 * deliberately undersized buffer can never leave `o` unbounded partway
 * through -- see test_dashboard_json.c's own stress test against this
 * exact property. cap must be >= 1. */
size_t json_append_clamped(char *json, size_t cap, size_t o, const char *fmt, ...);

/* GET /api/autotune's whole response body, moved out of dashboard_http.c's
 * autotune_status_get_handler() (2026-08-31 dashboard-split pass) -- pure
 * formatting of an autotune_engine_status_t snapshot the caller already
 * fetched via autotune_engine_get_status(), no httpd/hardware touched here.
 * Same escaping (json_escape()) and same single-snprintf-into-caller-owned-
 * buffer shape as the original handler body -- NOT a behavior change, just a
 * different translation unit. Returns whatever snprintf returned (negative
 * on an encoding error, or the would-be length -- the caller decides how to
 * clamp that for httpd_resp_send(), same as the original code did). `json`
 * must be at least `cap` bytes; this never writes past `cap`. */
/* Heap buffer the /api/autotune handler allocates (PSRAM); test_dashboard_json.c renders the worst case against it. */
#define DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE 6144 /* WEBAT: 5120 -> 6144 for the 38-entry cone table (about 650 B) the start form lists (worst case with the table 4840 B, which left 280 B of 5120; PSRAM buffer); E6: +about 700 B for the all-zones block appended by dashboard_autotune_http.c; E3p: +about 1.5 kB for the three zone results */
int dashboard_format_autotune_status_json(char *json, size_t cap, const autotune_engine_status_t *st);

/* GET /api/firing_history?profile_id=N's whole response body: up to
 * PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH persisted run records for one
 * profile, newest-first (profile_executor_get_firing_history()), each with
 * its per-zone firing_stats + PID gains in force at completion
 * (profile_firing_zone_record_t). Pure formatting, same shape/host-testing
 * rationale as dashboard_format_autotune_status_json() above -- the caller
 * already fetched `records`/`record_count` via
 * profile_executor_get_firing_history(), no httpd/hardware touched here.
 * Appends into the caller-owned json[cap] buffer with the same self-clamping
 * discipline as append_zone_status_json() (never writes past cap, always
 * NUL-terminates, closes every array/object it opened even if a later
 * record/zone doesn't fit). Returns the final offset (== strlen(json)). */
size_t dashboard_format_firing_history_json(char *json, size_t cap, uint8_t profile_id,
                                            const profile_firing_run_record_t *records,
                                            size_t record_count);

/* ETag / If-None-Match support for GET /api/status (TODO.md "Still polled"
 * item). The ETag is a 32-bit FNV-1a hash of the fully rendered body, so it
 * changes whenever ANY field changes (temperatures change every tick; a
 * generation counter could not be proven to cover every field). It saves
 * bandwidth and browser-side JSON work, not render cost. Pure functions, no
 * httpd types, so the 304 decision is host-tested. */
#define DASHBOARD_ETAG_BUF_SIZE 12 /* "\"xxxxxxxx\"" + NUL = 11 */
uint32_t dashboard_etag_fnv1a32(const char *data, size_t len);
/* Writes the quoted strong ETag for hash `h` into out[DASHBOARD_ETAG_BUF_SIZE]. */
void dashboard_etag_format(uint32_t h, char *out);
/* True when an If-None-Match request header value (NULL = header absent)
 * matches `etag`: "*" matches, a comma-separated list is searched, and a
 * weak "W/" prefix is ignored (weak comparison, RFC 9110 13.1.2). */
bool dashboard_etag_matches(const char *if_none_match, const char *etag);

#endif // DASHBOARD_JSON_H
