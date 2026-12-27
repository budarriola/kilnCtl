/* Autotune family -- moved out of dashboard_http.c 2026-09-04 (ROADMAP.md
 * M15, the 1500-line rule): GET /api/autotune, /api/autotune/matrix,
 * /api/autotune/trace.csv; POST /api/autotune/{start,abort,accept}. See
 * dashboard_http_internal.h for the shared s_dash/DASH_TAG seam. */

#include "persist_scratch.h" // persist_scratch_alloc(): PSRAM-first scratch (IRAMGATE)
#include "dashboard_http_internal.h"
#include "autotune_az_result_ok.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

#include "esp_heap_caps.h" /* heap_caps_malloc() -- autotune_matrix_get_handler()/autotune_status_get_handler() below */
#include "esp_log.h"

#include "autotune_engine.h"
#include "cone_table.h" /* WEBAT: the start form's cone drop-down lists the firmware's own table */
#include "danger_mode.h"
#include "dashboard_json.h"
#include "http_form.h"
#include "profile_executor.h"
#include "readiness_gate.h"
#include "relay_authority.h" /* relay_authority_heat_run_active(): E6 409 on a start while a run is active */
#include "unit_pref.h"
#include "system_mode_gate.h"
#include "system_mode_gate_http.h"
#include "zones_config_accessors.h"

/* autotune_state_name()/autotune_rule_name()/autotune_refusal_name() and the
 * response body itself moved to dashboard_json.c's
 * dashboard_format_autotune_status_json() (2026-08-31 dashboard-split pass)
 * -- pure formatting with no httpd/hardware dependency, so it can be host-
 * tested the same way append_zone_status_json() already is. Buffer size is
 * DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE (2048) with the same snprintf-into-a-buffer shape as before; only
 * where the formatting code is DEFINED changed, and (2026-09-23) where the
 * buffer itself lives -- see the handler's own comment below. */

/* ---- E6: the all-zones (M1) additions (docs/AUTOTUNE_ALL_ZONES.md "E6 as built") ------------------------------------
 * The JSON stays Celsius throughout (one unit per document, like every other route); `temp_unit` says the user's selected
 * unit and the front end converts. NaN prints as null. The trace.csv download is the exception: a user-facing file, so it is
 * in the selected unit with the unit in the column names. */
static const struct { uint32_t mask; const char *name; } k_az_flag_names[] = {
    {AUTOTUNE_AZ_FLAG_CP_STOP, "cp_stop"},           {AUTOTUNE_AZ_FLAG_CP_UNCONVERGED, "cp_unconverged"},
    {AUTOTUNE_AZ_FLAG_CP_NO_CURVE, "cp_no_curve"},   {AUTOTUNE_AZ_FLAG_CLIMB_DONE, "climb_done"},
    {AUTOTUNE_AZ_FLAG_CP_HEADROOM, "cp_headroom"},   {AUTOTUNE_AZ_FLAG_CP_ESTIMATE, "cp_estimate"},
    {AUTOTUNE_AZ_FLAG_HR_FIRED, "hr_fired"},         {AUTOTUNE_AZ_FLAG_TEST_STOP, "test_stop"},
    {AUTOTUNE_AZ_FLAG_DWELL_DONE, "dwell_done"},     {AUTOTUNE_AZ_FLAG_NOT_SOAKED, "not_soaked"},
    {AUTOTUNE_AZ_FLAG_MISMATCH, "mismatch"},         {AUTOTUNE_AZ_FLAG_DWELL_NONE, "dwell_none"},
    {AUTOTUNE_AZ_FLAG_AUX_RESTART, "aux_restart"},   {AUTOTUNE_AZ_FLAG_HOLD_REFUSED, "hold_refused"},
    {AUTOTUNE_AZ_FLAG_REACH_STOP, "reach_stop"}, {AUTOTUNE_AZ_FLAG_TRACE_FULL, "trace_full"},
    {AUTOTUNE_AZ_FLAG_RELAY_SKIPPED, "relay_skipped"}, {AUTOTUNE_AZ_FLAG_RELAY_BLOCKED, "relay_blocked"},
    {AUTOTUNE_AZ_FLAG_RELAY_DONE, "relay_done"},       {AUTOTUNE_AZ_FLAG_RELAY_SHORT, "relay_short"},
    {AUTOTUNE_AZ_FLAG_RELAY_LIMIT, "relay_limit"},
    {AUTOTUNE_AZ_FLAG_RELAY_WINDOW, "relay_window"},
    {AUTOTUNE_AZ_FLAG_RELAY_TIME, "relay_time"},
    {AUTOTUNE_AZ_FLAG_PINNED_LOW, "pinned_low"},
    {AUTOTUNE_AZ_FLAG_T_TEST_BUDGET, "t_test_budget"},
    {AUTOTUNE_AZ_FLAG_T_TEST_PLANNED, "t_test_planned"},
    {AUTOTUNE_AZ_FLAG_TC_DISCARD, "tc_discard"},
    {AUTOTUNE_AZ_FLAG_DWELL_LAST_HOUR, "dwell_last_hour"},
    {AUTOTUNE_AZ_FLAG_LOW_LEVEL, "low_level"},
};
/* E3p: the per-zone result block. Names of AUTOTUNE_AZ_RF_* and the result kinds. */
static const struct { uint32_t mask; const char *name; } k_az_res_flag_names[] = {
    {AUTOTUNE_AZ_RF_SECANT_K, "secant_k"},       {AUTOTUNE_AZ_RF_TANGENT_L, "tangent_l"},     {AUTOTUNE_AZ_RF_L_DEFAULT, "l_default"},
    {AUTOTUNE_AZ_RF_NO_KPRIME, "no_kprime"},     {AUTOTUNE_AZ_RF_NO_RELAY_FIT, "no_relay_fit"}, {AUTOTUNE_AZ_RF_BOUNDS, "gains_out_of_bounds"},
    {AUTOTUNE_AZ_RF_NO_DWELL, "no_dwell"},       {AUTOTUNE_AZ_RF_REF_REACH, "refused_reach_stop"}, {AUTOTUNE_AZ_RF_REF_TEST, "refused_test_stop"},
    {AUTOTUNE_AZ_RF_REF_DWELLNONE, "refused_dwell_none"}, {AUTOTUNE_AZ_RF_REF_HOLD, "refused_hold_refused"}, {AUTOTUNE_AZ_RF_REF_UNSOAKED, "refused_not_soaked"},
    {AUTOTUNE_AZ_RF_RELAY_LIMIT, "relay_limit"},    {AUTOTUNE_AZ_RF_OP_STOP, "operator_stop"},    {AUTOTUNE_AZ_RF_CONSERVATIVE, "conservative"},    {AUTOTUNE_AZ_RF_NO_L, "no_l"},    {AUTOTUNE_AZ_RF_REF_LOOP_WEAK, "refused_loop_weak"},    {AUTOTUNE_AZ_RF_LOW_CONF, "low_confidence"}, {AUTOTUNE_AZ_RF_RELAY_WINDOW, "relay_window"}, {AUTOTUNE_AZ_RF_TWO_POINT, "two_point"},    {AUTOTUNE_AZ_RF_REF_ABORTED, "refused_aborted"},  {AUTOTUNE_AZ_RF_TC_DISTURBED, "tc_disturbed"}, {AUTOTUNE_AZ_RF_TC_DROPOUT, "tc_dropout"}, {AUTOTUNE_AZ_RF_L_BORROWED, "l_borrowed"}, {AUTOTUNE_AZ_RF_KP_CLAMPED, "kp_clamped"}, {AUTOTUNE_AZ_RF_RELAY_FALLBACK, "relay_fallback"}, {AUTOTUNE_AZ_RF_UNCONVERGED, "unconverged"},
};
static const char *const k_az_res_kind_names[] = {"none", "full", "skipped", "quick", "refused"};
static const char *const k_az_phase_names[] = {"none", "bringup", "checkpoint", "dwell", "relay"};
static const char *const k_az_seg_phase_names[] = {"ramp", "checkpoint", "climb", "settle", "dwell", "relay", "", ""};

#define AZ_KIND_NONE (-1)

/* One number (or null for NaN/inf) at d; returns the length. kind: AZ_KIND_NONE or a unit_pref_kind_t. */
static int az_num(char *d, size_t cap, float v, int kind, const char *fmt)
{
    (void)kind; /* JSON is always Celsius */
    int w = isfinite(v) ? snprintf(d, cap, fmt, (double)v) : snprintf(d, cap, "null");
    if (w < 0) return 0;
    return ((size_t)w >= cap) ? (int)(cap ? cap - 1 : 0) : w; /* never past the buffer: snprintf reports the WOULD-have length */
}

/* Appends `,"key":[v..]` with one entry per zone in `mask`, in zone order, read from v[z] (the engine stores these by zone NUMBER). Returns the
 * new offset, or cap when it does not fit. */
static size_t az_arr(char *json, size_t cap, size_t o, const char *key, const float *v, uint8_t mask, int kind, const char *fmt)
{
    int w = snprintf(json + o, cap - o, ",\"%s\":[", key);
    if (w < 0 || (size_t)w >= cap - o) return cap;
    o += (size_t)w;
    bool first = true;
    for (unsigned z = 0; z < 3u; z++) {
        if (!(mask & (1u << z))) continue;
        if (!first) json[o++] = ',';
        first = false;
        if (o + 24 >= cap) return cap;
        o += (size_t)az_num(json + o, cap - o, v[z], kind, fmt);
    }
    if (o + 2 >= cap) return cap;
    json[o++] = ']';
    json[o] = '\0';
    return o;
}

static const struct { const char *key; size_t off; const char *fmt; } k_az_res_fields[] = {
    {"k", offsetof(az_result_t, k), "%.3f"},           {"kprime", offsetof(az_result_t, kprime), "%.6f"}, {"tau_s", offsetof(az_result_t, tau_s), "%.0f"},
    {"l_s", offsetof(az_result_t, l_s), "%.1f"},       {"l_use_s", offsetof(az_result_t, l_use_s), "%.1f"}, {"l_meas_s", offsetof(az_result_t, l_meas_s), "%.1f"}, {"tangent_l_s", offsetof(az_result_t, tan_l_s), "%.1f"}, {"tangent_ratio", offsetof(az_result_t, tan_ratio), "%.2f"}, {"shadow_kp", offsetof(az_result_t, shadow_kp), "%.5g"}, {"shadow_ti_s", offsetof(az_result_t, shadow_ti_s), "%.1f"}, {"alpha", offsetof(az_result_t, alpha), "%.6g"},   {"beta", offsetof(az_result_t, beta), "%.6g"},
    {"w", offsetof(az_result_t, w), "%.4f"},           {"ku", offsetof(az_result_t, ku), "%.6g"},         {"tu_s", offsetof(az_result_t, tu_s), "%.1f"},
    {"kp", offsetof(az_result_t, kp), "%.6g"},         {"ti_s", offsetof(az_result_t, ti_s), "%.1f"},     {"pid_range_c", offsetof(az_result_t, pid_range_c), "%.1f"},
    {"ff_k", offsetof(az_result_t, ff_k), "%.3f"},     {"ff_tau_s", offsetof(az_result_t, ff_tau_s), "%.0f"}, {"ff_l_s", offsetof(az_result_t, ff_l_s), "%.1f"},
};

/* Appends `,"az_result":[{...},...]` for the tuned zones (zone-indexed, K and k' stay C per duty and C/s per duty: deltas, the UI converts). Returns the new
 * offset, or cap when it does not fit. noinline: the 100 B result copy lives in this frame only. */
static __attribute__((noinline)) size_t az_result_append(char *json, size_t cap, size_t o, uint8_t tuned_mask)
{
    int w = snprintf(json + o, cap - o, ",\"az_result\":[");
    if (w < 0 || (size_t)w >= cap - o) return cap;
    o += (size_t)w;
    bool first = true;
    for (uint8_t z = 0; z < 3u; z++) {
        az_result_t r;
        if (!(tuned_mask & (1u << z)) || !autotune_engine_get_az_result(z, &r)) continue;
        w = snprintf(json + o, cap - o, "%s{\"zone\":%u,\"kind\":\"%s\",\"flags\":%lu,\"flag_names\":[", first ? "" : ",", (unsigned)z,
                     r.kind < 5u ? k_az_res_kind_names[r.kind] : "none", (unsigned long)r.flags);
        if (w < 0 || (size_t)w >= cap - o) return cap;
        o += (size_t)w;
        first = false;
        bool f1 = true;
        for (size_t i = 0; i < sizeof(k_az_res_flag_names) / sizeof(k_az_res_flag_names[0]); i++) {
            if (!(r.flags & k_az_res_flag_names[i].mask)) continue;
            w = snprintf(json + o, cap - o, "%s\"%s\"", f1 ? "" : ",", k_az_res_flag_names[i].name);
            if (w < 0 || (size_t)w >= cap - o) return cap;
            o += (size_t)w;
            f1 = false;
        }
        if (o + 2 >= cap) return cap;
        json[o++] = ']';
        for (size_t i = 0; i < sizeof(k_az_res_fields) / sizeof(k_az_res_fields[0]); i++) { /* keys, formats and offsets are static: only r lives in this frame */
            w = snprintf(json + o, cap - o, ",\"%s\":", k_az_res_fields[i].key);
            if (w < 0 || (size_t)w >= cap - o || o + (size_t)w + 24 >= cap) return cap;
            o += (size_t)w;
            float v;
            memcpy(&v, (const char *)&r + k_az_res_fields[i].off, sizeof v);
            o += (size_t)az_num(json + o, cap - o, v, AZ_KIND_NONE, k_az_res_fields[i].fmt);
        }
        if (o + 2 >= cap) return cap;
        json[o++] = '}';
        json[o] = '\0';
    }
    if (o + 2 >= cap) return cap;
    json[o++] = ']';
    json[o] = '\0';
    return o;
}

/* MIDCURVE-3: the offer must never promise what Accept refuses. Same predicate as Accept's pass 1 (autotune_az_result_ok.h): a zone whose result is acceptable but outside a store
 * bound (garbage-sized: a result merely above the saved bounds is stored scaled) gives a plain-words reason here, shown instead of the save button ("" = no refusal). noinline: the
 * result copy lives only in this frame. */
static __attribute__((noinline)) void az_store_refusal_text(uint8_t tuned_mask, char *out, size_t cap)
{
    out[0] = '\0';
    for (uint8_t z = 0; z < 3u; z++) {
        az_result_t r;
        const char *what = NULL;
        float val = 0.0f;
        if (!(tuned_mask & (1u << z)) || !autotune_engine_get_az_result(z, &r)) continue;
        if (!autotune_az_result_acceptable_inl(&r) || autotune_az_bounds_inl(&r, &what, &val)) continue;
        const char *plain = !strcmp(what, "K") ? "the measured heater gain" : !strcmp(what, "tau") ? "the measured heat-up time" : !strcmp(what, "L") ? "the measured delay" : "a controller gain";
        snprintf(out, cap, "zone %u: %s is far outside what this board can store, so it cannot be saved", (unsigned)z + 1u, plain);
        return;
    }
}

/* Replaces the closing '}' of the status document (json[n-1]) with the all-zones block and a new '}'. Returns the new length,
 * or n unchanged (document stays valid) when the block does not fit. noinline: its frame is released before the send. */
static __attribute__((noinline)) int az_status_append(char *json, size_t cap, int n, const autotune_engine_status_t *st)
{
    if (n < 2 || (size_t)n + 8 >= cap || json[n - 1] != '}') return n;
    size_t o = (size_t)n - 1;
    const uint8_t tuned_mask = st->az_tuned_mask; /* E6b: the run's own set, not the live zones config */
    const unsigned phase = (unsigned)st->az_phase;
    char refusal[112];
    az_store_refusal_text(tuned_mask, refusal, sizeof(refusal));
    int w = snprintf(json + o, cap - o,
                     ",\"scope\":\"all\",\"az_phase\":%u,\"az_phase_name\":\"%s\",\"az_flags\":%lu,\"temp_unit\":\"%s\","
                     "\"trace_period_s\":%u,\"az_dwell_s\":%lu,\"az_dwell_max_left_s\":%lu,\"az_relay_need_s\":%lu,%s\"az_restored\":%s,\"az_saved_at_s\":%lu,\"az_store_refusal\":\"%s\",\"az_save_on_request\":%s,\"az_flag_names\":[",
                     phase, phase < 5u ? k_az_phase_names[phase] : "unknown", (unsigned long)st->az_flags,
                     unit_pref_suffix(unit_pref_get()), (unsigned)st->trace_period_s, (unsigned long)st->az_dwell_s, (unsigned long)st->az_dwell_max_left_s, (unsigned long)st->az_relay_need_s,
                     st->az_warmup_hold ? "\"az_warmup_hold\":true," : "", /* ATCANDLE-L5: the warm-up hold may end early; only when set */
                     st->az_restored ? "true" : "false", (unsigned long)st->az_saved_at_s,
                     refusal, (autotune_az_flags_save_on_request(st->az_flags) && refusal[0] == '\0') ? "true" : "false");
    if (w < 0 || (size_t)w >= cap - o) goto undo;
    o += (size_t)w;
    bool first = true;
    for (size_t i = 0; i < sizeof(k_az_flag_names) / sizeof(k_az_flag_names[0]); i++) {
        if (!(st->az_flags & k_az_flag_names[i].mask)) continue;
        w = snprintf(json + o, cap - o, "%s\"%s\"", first ? "" : ",", k_az_flag_names[i].name);
        if (w < 0 || (size_t)w >= cap - o) goto undo;
        o += (size_t)w;
        first = false;
    }
    w = snprintf(json + o, cap - o, "],\"est_remaining_s\":");
    if (w < 0 || (size_t)w >= cap - o) goto undo;
    o += (size_t)w;
    if (o + 24 >= cap) goto undo;
    o += (size_t)az_num(json + o, cap - o, st->est_remaining_s, AZ_KIND_NONE, "%.0f");
    w = snprintf(json + o, cap - o, ",\"t_test_c\":");
    if (w < 0 || (size_t)w >= cap - o) goto undo;
    o += (size_t)w;
    if (o + 24 >= cap) goto undo;
    o += (size_t)az_num(json + o, cap - o, st->az_t_test_c, (int)UNIT_PREF_KIND_ABSOLUTE, "%.1f");
    w = snprintf(json + o, cap - o, ",\"t_test_stated_c\":"); /* atpage: what the owner asked for (or the default used); t_test_c is where the test was taken */
    if (w < 0 || (size_t)w >= cap - o) goto undo;
    o += (size_t)w;
    if (o + 24 >= cap) goto undo;
    o += (size_t)az_num(json + o, cap - o, st->az_t_stated_c, (int)UNIT_PREF_KIND_ABSOLUTE, "%.1f");
    w = snprintf(json + o, cap - o, ",\"t_test_defaulted\":%s,\"long_warmup\":%s", st->az_t_defaulted ? "true" : "false", st->az_long_warmup ? "true" : "false"); /* atpage: the stated value was the default (blank field); ATCANDLE1: the fixed 60 min warm-up hold was chosen */
    if (w < 0 || (size_t)w >= cap - o) goto undo;
    o += (size_t)w;
    w = snprintf(json + o, cap - o, ",\"az_tuned_zones\":[");
    if (w < 0 || (size_t)w >= cap - o) goto undo;
    o += (size_t)w;
    first = true;
    for (unsigned z = 0; z < 3u && o + 8 < cap; z++) {
        if (!(tuned_mask & (1u << z))) continue;
        o += (size_t)snprintf(json + o, cap - o, "%s%u", first ? "" : ",", z);
        first = false;
    }
    if (o + 2 >= cap) goto undo;
    json[o++] = ']';
    json[o] = '\0';
    o = az_arr(json, cap, o, "az_k_i", st->az_k_i, tuned_mask, (int)UNIT_PREF_KIND_RATE, "%.3f");
    if (o < cap) o = az_arr(json, cap, o, "az_w_i", st->az_w_i, tuned_mask, AZ_KIND_NONE, "%.4f");
    if (o < cap) o = az_arr(json, cap, o, "az_kprime_dwell", st->az_kprime_dwell, tuned_mask, (int)UNIT_PREF_KIND_RATE, "%.6f");
    if (o < cap) o = az_arr(json, cap, o, "az_l_meas_s", st->az_l_meas_s, tuned_mask, AZ_KIND_NONE, "%.1f");
    if (o < cap) o = az_result_append(json, cap, o, tuned_mask);
    if (o + 2 >= cap) goto undo;
    json[o++] = '}';
    json[o] = '\0';
    return (int)o;
undo:
    json[n - 1] = '}'; /* keep the legacy document intact */
    json[n] = '\0';
    return n;
}

/* WEBAT: appends `,"cones":[["022",586.1],...]` (label, degrees C, ascending: the firmware's own cone_table.c, so the start form's cone drop-down
 * never carries a second table). Same keep-the-document-valid rule as az_hint_append; called before it so the hint stays last. noinline. */
static __attribute__((noinline)) int az_cones_append(char *json, size_t cap, int n)
{
    if (n < 2 || (size_t)n + 8 >= cap || json[n - 1] != '}') return n;
    size_t o = (size_t)n - 1;
    int w = snprintf(json + o, cap - o, ",\"cones\":[");
    if (w < 0 || (size_t)w >= cap - o) { json[n - 1] = '}'; json[n] = '\0'; return n; }
    o += (size_t)w;
    for (int i = 0; i < cone_table_count(); i++) {
        const cone_table_entry_t *e = cone_table_get(i);
        if (e == NULL) continue;
        w = snprintf(json + o, cap - o, "%s[\"%s\",%.1f]", i ? "," : "", e->cone_label, (double)e->temp_c);
        if (w < 0 || (size_t)w >= cap - o || o + (size_t)w + 4 >= cap) { json[n - 1] = '}'; json[n] = '\0'; return n; }
        o += (size_t)w;
    }
    json[o++] = ']';
    json[o++] = '}';
    json[o] = '\0';
    return (int)o;
}

/* atpage: appends `,"t_test_default_c":D,"t_test_max_c":L` (degrees C, like t_test_c: the page converts) for the start form: the value a blank field
 * uses on this kiln and the highest stated value the start accepts. Both null when no zone can be tuned. Same keep-the-document-valid rule as
 * az_status_append. noinline: its small frame is released before the send. */
static __attribute__((noinline)) int az_hint_append(char *json, size_t cap, int n)
{
    if (n < 2 || (size_t)n + 8 >= cap || json[n - 1] != '}') return n;
    float def_c = NAN, lim_c = NAN;
    if (!autotune_az_t_test_bounds(&def_c, &lim_c)) def_c = lim_c = NAN;
    size_t o = (size_t)n - 1;
    int w = snprintf(json + o, cap - o, ",\"t_test_default_c\":");
    if (w < 0 || (size_t)w >= cap - o || o + (size_t)w + 24 >= cap) { json[n - 1] = '}'; json[n] = '\0'; return n; }
    o += (size_t)w;
    o += (size_t)az_num(json + o, cap - o, def_c, (int)UNIT_PREF_KIND_ABSOLUTE, "%.1f");
    w = snprintf(json + o, cap - o, ",\"t_test_max_c\":");
    if (w < 0 || (size_t)w >= cap - o || o + (size_t)w + 24 >= cap) { json[n - 1] = '}'; json[n] = '\0'; return n; }
    o += (size_t)w;
    o += (size_t)az_num(json + o, cap - o, lim_c, (int)UNIT_PREF_KIND_ABSOLUTE, "%.1f");
    if (o + 2 >= cap) { json[n - 1] = '}'; json[n] = '\0'; return n; }
    json[o++] = '}';
    json[o] = '\0';
    return (int)o;
}

/* True when the engine's current/last run is an all-zones run. noinline: the ~600 B status copy lives in this frame only, never
 * in the accept/trace handlers' own. */
static __attribute__((noinline)) bool autotune_az_scope(unsigned *period_s, uint8_t *mask, bool *running, uint32_t *gen)
{
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);
    if (st.scope != AUTOTUNE_SCOPE_ALL) return false;
    *period_s = st.trace_period_s;
    if (gen) *gen = st.az_run_gen; /* read with the mask, in the same status copy */
    *mask = st.az_tuned_mask; /* E6b: the run's stored set, the one Accept writes */
    *running = (st.state == AUTOTUNE_ENGINE_ALLZONES);
    return true;
}

esp_err_t autotune_status_get_handler(httpd_req_t *req)
{
    /* st (sizeof ~550 B after C2's relay-model fields, +~80 B) stays on the stack -- only the DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE json[] moves
     * to HEAP: this runs on the same httpd_worker task as every handler in
     * this file (a past live measurement left ~64 bytes of 8192, so
     * re-run the stack budget check after any growth here; see autotune_matrix_get_handler() above) and that many bytes of locals would add to the
     * same high-water mark those handlers do. Freed on every return path. */
    autotune_engine_status_t st;
    autotune_engine_get_status(&st);

    /* 1300 -> 1400 (opus review, 2026-09-23), then 2048 (C2 relay-model fields, worst case 1740 B): the external_write_reserved/
     * _zone fields added to this JSON shrank an already-thin margin. Heap,
     * not stack, so sizing up costs nothing on the 8 KB httpd_worker stack
     * this handler's own comment above is about. */
    enum { JSON_CAP = DASHBOARD_AUTOTUNE_STATUS_BUF_SIZE };
    char *json = heap_caps_malloc(JSON_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/autotune: malloc(%d) failed for the response buffer", JSON_CAP);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    int n = dashboard_format_autotune_status_json(json, JSON_CAP, &st);
    if (st.scope == AUTOTUNE_SCOPE_ALL && n > 0 && n < JSON_CAP) {
        n = az_status_append(json, JSON_CAP, n, &st);
    }
    if (n > 0 && n < JSON_CAP) n = az_cones_append(json, JSON_CAP, n);
    if (n > 0 && n < JSON_CAP) n = az_hint_append(json, JSON_CAP, n);
    /* snprintf-style formatters report the length they WOULD have written,
     * not the truncated length actually stored -- a caller that ever grows
     * this JSON enough to overflow JSON_CAP must not hand httpd_resp_send()
     * an n past what is actually in the buffer (a heap over-read). Clamp to
     * the buffer's own content, never to more than was allocated. */
    if (n < 0) {
        n = 0;
    } else if (n >= JSON_CAP) {
        n = JSON_CAP - 1;
    }

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json, (size_t)n);
    free(json);
    return ret;
}

/* TODO.md 6A.5(b): cross-zone coupling matrix built up across completed
 * autotune runs (one row per zone that's been tested). Cheap enough
 * (MAX31856_CHANNEL_COUNT^2 cells) to send as one JSON object, no pagination
 * needed unlike the trace/history endpoints. */
esp_err_t autotune_matrix_get_handler(httpd_req_t *req)
{
    autotune_coupling_matrix_t m;
    autotune_engine_get_coupling_matrix(&m);

    /* Second term is the cells array, third is the RGA block appended below
     * (n^2 Lambda values plus the zone map, or a refusal reason). HEAP, not
     * stack: this runs on the same httpd_worker task as every handler above
     * (measured at 64 bytes free of 8192 live) -- ~1.2KB of locals here adds
     * to the same high-water mark those handlers do. Freed on every return
     * path. */
    const size_t json_cap = 64 + MAX31856_CHANNEL_COUNT * MAX31856_CHANNEL_COUNT * 96
                           + 128 + MAX31856_CHANNEL_COUNT * MAX31856_CHANNEL_COUNT * 16;
    char *json = heap_caps_malloc(json_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (json == NULL) {
        ESP_LOGE(DASH_TAG, "GET /api/autotune_matrix: malloc(%u) failed for the response buffer",
                 (unsigned)json_cap);
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req,
                                  "{\"ok\":false,\"error\":\"out of memory building the response\"}");
    }
    /* Report the zones this board actually HAS, not the number of MAX31856
     * channels the hardware could carry. These differ whenever an operator
     * has declared fewer thermocouples than are wired (thermo_count=1 on a
     * 3-channel board is the bench's normal state), and every zones_config_*
     * getter already refuses an index >= thermo_count -- so the extra rows
     * and columns were cells that could never become valid, rendered as a
     * 3x3 grid of "not measured yet" on a kiln with one zone. */
    const uint8_t zone_count = zones_config_get_thermo_count();
    size_t o = 0;

    /* Self-clamping append via dashboard_json.c's shared json_append_clamped()
     * -- snprintf returns the WOULD-BE length even when truncated, so an
     * unguarded `o += snprintf(json+o, json_cap-o, ...)` lets `o` walk past
     * `json_cap`; the next call's `json_cap - o` then wraps a size_t and
     * writes out of bounds. This was a stack smash before this handler's
     * buffer moved to the heap (coordinator review, 2026-08-31); it is a
     * HEAP smash now, corrupting some other allocation instead of tripping a
     * stack canary -- worse, not better, if it were ever reachable.
     * Unreachable at MAX31856_CHANNEL_COUNT == 3 (this json_cap comfortably
     * covers the ~400B the RGA block can produce), but json_append_clamped()
     * clamps `o` back to `json_cap - 1` after EVERY call, not just once
     * after the cells loop, so nothing downstream can ever see
     * `o > json_cap - 1` again regardless of channel count -- and the same
     * function is host-tested directly (test_dashboard_json.c) against a
     * long chain of appends into a deliberately undersized buffer, which
     * this handler itself cannot be (dashboard_json.h's own note on why
     * dashboard_http.c doesn't compile on the host). */
#define RGA_APPEND(...) (o = json_append_clamped(json, json_cap, o, __VA_ARGS__))

    RGA_APPEND("{\"zone_count\":%u,\"cells\":[", (unsigned)zone_count);
    bool first = true;
    for (uint8_t i = 0; i < zone_count; i++) {
        for (uint8_t j = 0; j < zone_count; j++) {
            const autotune_coupling_cell_t *c = &m.cell[i][j];
            if (!first) RGA_APPEND(",");
            first = false;
            if (c->valid) {
                RGA_APPEND("{\"i\":%u,\"j\":%u,\"valid\":true,\"k\":%.3f,\"tau_s\":%.1f,\"dead_time_s\":%.1f}", i, j,
                    (double)c->model.k_gain_c_per_duty, (double)c->model.tau_s, (double)c->model.dead_time_s);
            } else {
                RGA_APPEND("{\"i\":%u,\"j\":%u,\"valid\":false}", i, j);
            }
            if (o >= json_cap - 1) break;
        }
    }

    RGA_APPEND("]");

    /* TODO.md 6A.5(c): the RGA rides along on the same response as the
     * matrix it is derived from, rather than getting its own endpoint --
     * one fetch, and the page can never render a Lambda computed from a
     * different snapshot of K than the table above it is showing.
     *
     * When it can't be computed the response says so *and why* (empty
     * matrix, hole in it, singular K), because "no RGA" has several
     * distinct causes and only one of them ("nothing tuned yet") is
     * expected: the others are telling the operator something about their
     * kiln. `zones` maps Lambda's rows back to real zone numbers -- the
     * sub-block used is not necessarily zones 0..n-1. */
    autotune_rga_t rga;
    autotune_engine_compute_rga(&m, &rga);
    if (rga.valid) {
        RGA_APPEND(",\"rga\":{\"available\":true,\"n\":%d,\"det\":%.4g,\"zones\":[",
                   rga.n, (double)rga.determinant);
        for (int a = 0; a < rga.n; a++) {
            RGA_APPEND("%s%u", a ? "," : "", (unsigned)rga.zone_index[a]);
        }
        RGA_APPEND("],\"lambda\":[");
        for (int a = 0; a < rga.n; a++) {
            RGA_APPEND("%s[", a ? "," : "");
            for (int b = 0; b < rga.n; b++) {
                RGA_APPEND("%s%.4f", b ? "," : "", (double)rga.lambda[a][b]);
            }
            RGA_APPEND("]");
        }
        RGA_APPEND("]}");
    } else {
        /* An RGA describes how n>=2 control loops interact. On a board with
         * fewer than two declared zones there is nothing to interact, so
         * autotune_engine_compute_rga()'s generic "no 2 zones yet have every
         * cross-gain between them measured" reads as "keep tuning and it
         * will appear" -- it never will. Say which of the two it is. */
        char rga_reason[sizeof(rga.invalid_reason) * 2 + 1];
        if (zone_count < 2) {
            json_escape("this kiln has fewer than 2 zones -- an RGA needs at least 2 interacting zones",
                        rga_reason, sizeof(rga_reason));
        } else {
            json_escape(rga.invalid_reason, rga_reason, sizeof(rga_reason));
        }
        RGA_APPEND(",\"rga\":{\"available\":false,\"code\":%d,\"reason\":\"%s\"}",
                   (int)rga.status, rga_reason);
    }

    RGA_APPEND("}");
#undef RGA_APPEND

    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_send(req, json, o < json_cap ? o : json_cap - 1);
    free(json);
    return ret;
}

/* JSON refusal bodies of autotune_start_post_handler() live in noinline
 * helpers so their snprintf buffers are not part of the handler's own frame
 * on the shared 8 KB httpd stack (check_httpd_task_stack_budget). They run only
 * on refusal paths, never under autotune_engine_run*(). */
static __attribute__((noinline)) esp_err_t autotune_send_gate_refusal(httpd_req_t *req, const char *item_key,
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

static __attribute__((noinline)) esp_err_t autotune_send_run_failure_400(httpd_req_t *req, const char *err_msg)
{
    /* Longest readiness_gate refusal text is 167 chars (+NUL); sized so none is cut. */
    char json[320];
    char err_escaped[256];
    json_escape(err_msg, err_escaped, sizeof(err_escaped));
    int n = snprintf(json, sizeof(json), "{\"ok\":false,\"error\":\"%s\"}", err_escaped);
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, n < 0 ? 0 : (size_t)n);
}

/* A refusal that names a readiness item (the suspect-thermocouple latch, from the single-zone and the all-zones start alike) is a 409 with
 * readiness_item, like the firing route; every other refusal is a 400. */
static __attribute__((noinline)) esp_err_t autotune_send_run_failure(httpd_req_t *req, const char *err_msg)
{
    const char *gate_item = profile_executor_start_refusal_item();
    if (gate_item != NULL) return autotune_send_gate_refusal(req, gate_item, err_msg);
    return autotune_send_run_failure_400(req, err_msg);
}

/* Mode + readiness prologue of autotune_start_post_handler(), noinline so its
 * recovery_err[]/facts/mode_snap frame is released before the handler descends
 * into autotune_engine_run*() (check_httpd_task_stack_budget: the handler path
 * was 4704 B vs the 4608 B ceiling). Returns true when it sent a refusal;
 * *ret then holds the send result. */
static __attribute__((noinline)) bool autotune_start_gate_refused(httpd_req_t *req, esp_err_t *ret)
{
    /* system_mode_gate (slice 2): same explicit recovery-mode enforcement as
     * profile_exec_start_post_handler() (dashboard_exec_http.c) -- see that
     * handler's comment for the full rationale, including why this must stay
     * JSON, not plain text (zones_page.html's autotune start path also calls
     * r.json() on the response). Checked first, before the body is even
     * read; shares the facts collected below with the readiness call rather
     * than collecting them twice. */
    char recovery_err[192];
    /* E6 mode gate (owner: blanket refuse while running, 409): a firing or an autotune run (single-zone or all-zones) owns
     * the relays, so a start answers 409 with the same JSON envelope as the refusals below and never reaches the engine.
     * Checked first, before the body is read. */
    {
        bool profile_running = false, autotune_running = false;
        relay_authority_heat_run_active(&profile_running, &autotune_running);
        if (profile_running || autotune_running) {
            ESP_LOGW(DASH_TAG, "autotune/start refused: %s already running", profile_running ? "a profile" : "an autotune");
            *ret = autotune_send_gate_refusal(req, "run_active",
                                              profile_running ? "a profile is running: stop it before starting an autotune"
                                                              : "an autotune is already running");
            return true;
        }
    }
    readiness_gate_facts_t facts;
    readiness_gate_collect(&facts);

    sys_mode_snapshot_t mode_snap;
    memset(&mode_snap, 0, sizeof(mode_snap));
    mode_snap.recovery_mode = facts.recovery_mode;
    mode_snap.danger_mode_active = danger_mode_blocks_start(); /* LCD review R1/R3 */
    if (system_mode_gate_check(SYS_ACTION_START_AUTOTUNE, &mode_snap, recovery_err, sizeof(recovery_err))) {
        ESP_LOGW(DASH_TAG, "autotune/start refused by the system mode gate (recovery mode or danger mode)");
        *ret = autotune_send_gate_refusal(req, READINESS_GATE_KEY_RECOVERY_MODE, recovery_err);
        return true;
    }

    /* THE READINESS INTERLOCK (readiness_gate.h), extended to autotune the
     * same day as the firing gate (owner decision 2026-09-09): autotune_begin_
     * run_locked() enforces this for every autotune start path -- this call is
     * a LEGIBILITY duplicate for the HTTP one only, same convention and same
     * reasoning as profile_exec_start_post_handler()'s identical block
     * (dashboard_exec_http.c): it answers 409 Conflict with the blocking item
     * named in full, before the body is even read, instead of the generic 400
     * autotune_begin_run_locked()'s own refusal produces further down.
     * Deliberately reuses recovery_err[] as the OUTPUT buffer for
     * readiness_gate_evaluate()'s message, rather than adding a second
     * ~200-byte local for that purpose, on the shared 8 KB httpd task stack
     * (check_httpd_task_stack_budget; CLAUDE.md's httpd-stack-blob note), and
     * reuses the facts collected above rather than re-collecting them. This
     * does NOT mean no further local is added: the json[] buffer a few lines
     * below (sizeof(recovery_err) + 96 = 288 B) IS a genuine second stack
     * local, needed to wrap recovery_err's text in the JSON envelope this
     * endpoint's caller expects -- check_httpd_task_stack_budget.py measures
     * autotune_start_post_handler's reachable depth well under this file's
     * ceiling (4480 B of 4608 B as of 2026-12-15)
     * with this buffer included, so it is not the blob this repo's class of
     * bug looks for; it just is not what the sentence above is about.
     *
     * If this call were ever deleted, the autotune start would still be
     * refused -- just with a less specific status/message. If autotune_begin_
     * run_locked()'s check were deleted, this one would NOT cover the
     * benchproto start path. Do not "de-duplicate" by removing the one in
     * autotune_begin_run_locked(). */
    readiness_gate_block_t gate_which = readiness_gate_evaluate(&facts, recovery_err, sizeof(recovery_err));
    if (gate_which != READINESS_GATE_OK) {
        const char *item_key = readiness_gate_item_key(gate_which);
        ESP_LOGW(DASH_TAG, "autotune/start refused by the readiness interlock (item %s)",
                 item_key ? item_key : "?");
        /* JSON, same envelope as the recovery refusal above -- same
         * reasoning as profile_exec_start_post_handler()'s identical block:
         * the page parses this response as JSON. No json_escape() needed for
         * the same reason as there: readiness_gate_evaluate()'s messages are
         * compile-time constants proven free of '"'/'\\'
         * (test_readiness_gate.c's test_messages_are_json_safe()). */
        *ret = autotune_send_gate_refusal(req, item_key, recovery_err);
        return true;
    }
    return false;
}

/* The legacy single-zone/relay start body, split out of the handler (E6) so the handler's own frame stays small on the shared
 * httpd stack: the all-zones start reaches the executor start path, which is deep (check_httpd_task_stack_budget). `body` is the
 * NUL-terminated form body, owned (and freed) by the caller. */
static __attribute__((noinline)) esp_err_t autotune_start_single(httpd_req_t *req, const char *body)
{
    char scope_val[8];
    int scope_len = http_form_find_field(body, "scope", scope_val, sizeof(scope_val));
    if (scope_len == -2 || (scope_len > 0 && strcmp(scope_val, "zone") != 0)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "scope must be \"zone\" or \"all\"");
        return ESP_OK;
    }

    char zone_val[8], duty_val[16], method_val[12], sp_val[16], d_val[16], h_val[16], rule_val[20];
    int zone_len = http_form_find_field(body, "zone", zone_val, sizeof(zone_val));
    int duty_len = http_form_find_field(body, "step_duty", duty_val, sizeof(duty_val));
    int method_len = http_form_find_field(body, "method", method_val, sizeof(method_val));
    long zone = -1;
    float step_duty = 0.5f;
    if (zone_len <= 0 || !http_form_parse_long(zone_val, zone_len, 0, 255, &zone)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "zone missing or invalid");
        return ESP_OK;
    }
    if (duty_len == -2 || duty_len == 0 || (duty_len > 0 && !http_form_parse_float(duty_val, duty_len, &step_duty))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "step_duty invalid");
        return ESP_OK;
    }
    if (method_len == -2) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "method invalid");
        return ESP_OK;
    }

    /* method is optional and defaults to the step test -- TODO.md 6A.4's
     * recommendation is step-test-first, and the relay method oscillates the
     * chamber on purpose. A caller that omits the field, or an older client
     * that has never heard of it, must get the gentler test. Only the exact
     * string "relay" opts in; anything else is refused rather than quietly
     * falling back, so a typo cannot silently change which test runs. */
    /* Parameter rejections take the same {"ok":false,"error":...} route the
     * engine's own refusals do, rather than httpd_resp_send_err()'s HTML: the
     * page parses this response as JSON and shows `error` verbatim, so an
     * error sent the other way would reach the operator as a silent failure. */
    char err_msg[READINESS_GATE_MSG_CAP] = "";
    bool params_ok = true;
    bool started = false;
    bool want_relay = false;
    if (method_len > 0 && strcmp(method_val, "step") != 0) {
        if (strcmp(method_val, "relay") == 0) {
            want_relay = true;
        } else {
            params_ok = false;
            snprintf(err_msg, sizeof(err_msg), "method must be \"step\" or \"relay\"");
        }
    }

    if (params_ok && want_relay) {
        int sp_len = http_form_find_field(body, "setpoint_c", sp_val, sizeof(sp_val));
        int d_len = http_form_find_field(body, "relay_d", d_val, sizeof(d_val));
        int h_len = http_form_find_field(body, "relay_h", h_val, sizeof(h_val));
        int rule_len = http_form_find_field(body, "rule", rule_val, sizeof(rule_val));
        /* 0 for d/h means "engine default" -- see autotune_engine.h. */
        float setpoint_c = 0.0f, relay_d = 0.0f, relay_h = 0.0f;
        if (sp_len == -2 || sp_len == 0 || (sp_len > 0 && !http_form_parse_float(sp_val, sp_len, &setpoint_c)) ||
            d_len == -2 || d_len == 0 || (d_len > 0 && !http_form_parse_float(d_val, d_len, &relay_d)) ||
            h_len == -2 || h_len == 0 || (h_len > 0 && !http_form_parse_float(h_val, h_len, &relay_h)) ||
            rule_len == -2) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "setpoint_c/relay_d/relay_h/rule invalid");
            return ESP_OK;
        }
        /* Tyreus-Luyben is the default rule, not Ziegler-Nichols: ZN targets
         * quarter-amplitude decay, i.e. it is designed to leave the loop
         * oscillating (pid_autotune.h). TL is roughly half the gain with a far
         * longer integral time, which is the only one of the two worth having
         * as a default on something that fires ware. */
        autotune_rule_t rule = AUTOTUNE_RULE_TYREUS_LUYBEN;
        if (rule_len > 0 && strcmp(rule_val, "zn") == 0) {
            rule = AUTOTUNE_RULE_ZIEGLER_NICHOLS;
        } else if (rule_len > 0 && strcmp(rule_val, "tl") != 0) {
            params_ok = false;
            snprintf(err_msg, sizeof(err_msg), "rule must be \"tl\" or \"zn\"");
        }
        if (sp_len <= 0) {
            /* No default is possible here and inventing one would be the wrong
             * kind of convenience: the operator is choosing the temperature the
             * kiln will be held oscillating at. */
            params_ok = false;
            snprintf(err_msg, sizeof(err_msg), "relay method requires setpoint_c");
        }
        if (params_ok) {
            started = autotune_engine_run_relay((uint8_t)zone, setpoint_c, relay_d, relay_h, rule, err_msg,
                                                sizeof(err_msg));
        }
    } else if (params_ok) {
        /* rule is optional on the step path too, and SIMC is the default --
         * an omitted field, or an older client (PC tools, MCP autotune_start,
         * test harnesses) that has never heard of this parameter, must get
         * exactly today's behavior. Only "simc" and "cohen-coon" are valid
         * here: ZN and Tyreus-Luyben are relay-only and are refused at this
         * door rather than let through to autotune_engine_run(), which would
         * refuse them anyway but only after the caller thinks the request was
         * accepted -- see PID_EXPANSION_PLAN.md Phase 1 and §2a for why
         * Cohen-Coon must stay opt-in, never the default, on a kiln. */
        int step_rule_len = http_form_find_field(body, "rule", rule_val, sizeof(rule_val));
        if (step_rule_len == -2) {
            params_ok = false;
            snprintf(err_msg, sizeof(err_msg), "rule invalid");
        }
        autotune_rule_t step_rule = AUTOTUNE_RULE_SIMC;
        if (step_rule_len > 0 && strcmp(rule_val, "cohen-coon") == 0) {
            step_rule = AUTOTUNE_RULE_COHEN_COON;
        } else if (step_rule_len > 0 && strcmp(rule_val, "simc") != 0) {
            params_ok = false;
            snprintf(err_msg, sizeof(err_msg), "rule must be \"simc\" or \"cohen-coon\" on the step-test path "
                                                "(zn/tl are relay-only)");
        }
        if (params_ok) {
            started = autotune_engine_run((uint8_t)zone, step_duty, step_rule, err_msg, sizeof(err_msg));
        }
    }

    if (!started) {
        return autotune_send_run_failure(req, err_msg);
    }
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* The all-zones start's scratch block: request body, the engine's text slot (a started run: model warning + run-time warning + first-heat note, see
 * AUTOTUNE_AZ_START_TEXT_MAX; a refusal is cut to READINESS_GATE_MSG_CAP - 1 before it is sent), the reply. */
#define AZ_BODY_CAP 193u
#define AZ_WARN_CAP AUTOTUNE_AZ_START_TEXT_MAX /* model warning + run-time sentence + first-heat note: the worst joined text is pinned in test_autotune_engine_prestart.c (ATEST) */
#define AZ_REPLY_CAP (36u + AZ_WARN_CAP + 3u)
_Static_assert(AZ_REPLY_CAP >= sizeof("{\"ok\":true,\"scope\":\"all\",\"warning\":\"") - 1u + AZ_WARN_CAP + 3u, "the reply area holds the prefix, a full warning and the closing quote, brace and NUL");

/* POST /api/autotune/start. E6: the form body and the all-zones error text share ONE scratch block (PSRAM-first), so this frame holds
 * no body buffer: scope=all (t_test_c in degrees C, optional, 0 = default) calls autotune_engine_run_all straight from here, every
 * other start goes to autotune_start_single(). The engine states every refusal (user's unit, zone named) as a 400. */
esp_err_t autotune_start_post_handler(httpd_req_t *req)
{
    esp_err_t gate_ret = ESP_OK;
    if (autotune_start_gate_refused(req, &gate_ret)) {
        return gate_ret;
    }
    profile_executor_start_refusal_clear();

    /* Raised from 64 when the relay method arrived: its form carries
     * method/setpoint_c/relay_d/relay_h/rule on top of zone. */
    if (req->content_len <= 0 || req->content_len > 192) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body missing or too large");
        return ESP_OK;
    }
    /* one heap block (PSRAM first, no stack): the request body, the engine's text slot (AZ_WARN_CAP), then the reply area for the joined start warning */
    char *body = persist_scratch_alloc(AZ_BODY_CAP + AZ_WARN_CAP + AZ_REPLY_CAP);
    if (body == NULL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    char *err_msg = body + AZ_BODY_CAP;
    char *reply = err_msg + AZ_WARN_CAP;
    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int ret = httpd_req_recv(req, body + received, req->content_len - received);
        if (ret <= 0) {
            free(body);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
            return ESP_OK;
        }
        received += (size_t)ret;
    }
    body[received] = '\0';

    char scope_val[8];
    esp_err_t out;
    if (http_form_find_field(body, "scope", scope_val, sizeof(scope_val)) > 0 && strcmp(scope_val, "all") == 0) {
        /* the value is parsed in the scratch block's error-text area (not on this task stack: the start path is within a few bytes of its ceiling);
         * 24 bytes: the page sends one decimal ("537.8"), a long typed value still fits. The area is cleared before the engine uses it. */
        char *tt_val = err_msg;
        _Static_assert(AZ_WARN_CAP >= 24, "t_test_c scratch");
        int tt_len = http_form_find_field(body, "t_test_c", tt_val, 24);
        float t_test_c = 0.0f;
        if (tt_len == -2 || (tt_len > 0 && !http_form_parse_float(tt_val, tt_len, &t_test_c))) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "t_test_c invalid");
            out = ESP_OK;
        } else if ((err_msg[0] = '\0'), !autotune_engine_run_all_opt(t_test_c, http_form_find_field(body, "long_warmup", scope_val, sizeof(scope_val)) == 1 && scope_val[0] == '1', err_msg, AZ_WARN_CAP)) {
            err_msg[READINESS_GATE_MSG_CAP - 1u] = '\0'; /* a refusal is cut to the size the 400/409 reply buffers were built for (valid JSON, never a cut escape) */
            out = autotune_send_run_failure(req, err_msg);
        } else {
            if (err_msg[0] == '\0') {
                out = httpd_resp_sendstr(req, "{\"ok\":true,\"scope\":\"all\"}");
            } else { /* AT-FIT (a): the engine left its warning text (plain ASCII, no quotes) in the scratch slot. The reply is joined in the reply area
                      * with memcpy only: the chunked send measured 432 B over the httpd stack ceiling on this path (5008 B against 4608 B) */
                static const char k_pre[] = "{\"ok\":true,\"scope\":\"all\",\"warning\":\"";
                size_t wn = strnlen(err_msg, AZ_WARN_CAP);
                if (wn > AZ_WARN_CAP - 1u) wn = AZ_WARN_CAP - 1u;
                memcpy(reply, k_pre, sizeof(k_pre) - 1u);
                memcpy(reply + sizeof(k_pre) - 1u, err_msg, wn);
                memcpy(reply + sizeof(k_pre) - 1u + wn, "\"}", 3u);
                httpd_resp_set_type(req, "application/json");
                out = httpd_resp_sendstr(req, reply);
            }
        }
    } else {
        out = autotune_start_single(req, body);
    }
    free(body);
    return out;
}

esp_err_t autotune_abort_post_handler(httpd_req_t *req)
{
    /* A finished all-zones result (12+ hours of work) is erased ONLY by an explicit body "dismiss=1" (the operator's "Discard result"). A plain abort
     * with no run active changes nothing, so a click just after the run ended cannot erase it. The body is at most 15 bytes (16 B on this stack). */
    bool dismiss = false, nr = false; /* nr=1: the page saw a message with no result; refused (409) if the board now holds one */
    if (req->content_len > 0) {
        char b[16];
        if (req->content_len >= (long long)sizeof(b)) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
            return ESP_OK;
        }
        size_t got = 0;
        while (got < (size_t)req->content_len) {
            int ret = httpd_req_recv(req, b + got, (size_t)req->content_len - got);
            if (ret <= 0) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body read failed");
                return ESP_OK;
            }
            got += (size_t)ret;
        }
        b[got] = '\0';
        char v[4];
        dismiss = http_form_find_field(b, "dismiss", v, sizeof(v)) == 1 && v[0] == '1';
        nr = http_form_find_field(b, "nr", v, sizeof(v)) == 1 && v[0] == '1';
    }
    if (dismiss) {
        if (autotune_engine_is_active()) { /* never aborts the run: a run in flight is stopped by a plain abort */
            httpd_resp_set_status(req, "409 Conflict");
            return httpd_resp_sendstr(req, "a run is active: stop it first, nothing was discarded");
        }
        const az_dismiss_op_t d = autotune_engine_az_dismiss_op(nr); /* atcard H1/L5: the guards run under the engine lock */
        if (d == AZ_DISMISS_HAS_RESULT) {
            httpd_resp_set_status(req, "409 Conflict");
            return httpd_resp_sendstr(req, "the board now holds an autotune result: nothing was cleared");
        }
        if (d == AZ_DISMISS_NOT_READY) {
            httpd_resp_set_status(req, "503 Service Unavailable");
            return httpd_resp_sendstr(req, "The board is still starting. Try again in a moment.");
        }
        return httpd_resp_sendstr(req, "ok");
    }
    if (!autotune_engine_is_active()) return httpd_resp_sendstr(req, "ok: no run active");
    autotune_engine_abort_operator("aborted from web UI");
    return httpd_resp_sendstr(req, "ok");
}

/* E5: POST /api/autotune/accept for an all-zones result. noinline: the result struct lives in this frame only. The mode gate and busy refusals
 * answer 409 like every zone write; a set that is not fully acceptable (a REFUSED zone, withheld gains) is 400 and nothing is written. */
static __attribute__((noinline)) esp_err_t autotune_az_accept_respond(httpd_req_t *req)
{
    autotune_az_accept_result_t r;
    if (autotune_engine_accept_allzones(&r)) {
        char ok[160];
        snprintf(ok, sizeof(ok), "{\"ok\":true,\"zones_written\":%u%s%s}", (unsigned)r.zones_written,
                 r.readback_warning ? ",\"warning\":\"saved (readback warning)\"" : "", r.info.residual_coupling ? ",\"coupling_note\":true" : "");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, ok);
    }
    if (r.refused_by_mode_gate) return system_mode_gate_http_send_refusal(req, r.mode_reason);
    char msg[208]; /* 13 blocking names (pinned_low joined): 159 B before the last one plus its 48 B reserve = 207; the 232 B err below holds a full 208 B msg and its 24 B wrapper */
    const char *status = "400 Bad Request";
    snprintf(msg, sizeof(msg), "no completed all-zones result to accept");
    switch (r.status) {
    case AZ_ACC_NOT_ACCEPTABLE:
        if (r.info.zone == 0xFFu && r.blocked_flags != 0u) { /* E3v: a flagged run: 409, nothing written, the flags named */
            /* E6b: the names go straight into msg (208 B holds all 13 blocking names, ~160 B, plus the fixed text; no second buffer on this frame) */
            size_t n = (size_t)snprintf(msg, sizeof(msg), "flagged (");
            bool first = true;
            for (size_t i = 0; i < sizeof(k_az_flag_names) / sizeof(k_az_flag_names[0]); i++) {
                if ((r.blocked_flags & k_az_flag_names[i].mask) == 0u || n + 48u >= sizeof(msg)) continue;
                n += (size_t)snprintf(msg + n, sizeof(msg) - n, "%s%s", first ? "" : ", ", k_az_flag_names[i].name);
                first = false;
            }
            snprintf(msg + n, sizeof(msg) - n, "): not accepted, nothing written");
            status = "409 Conflict";
            break;
        }
        snprintf(msg, sizeof(msg), "zone %u has no acceptable result (refused or gains withheld); nothing was written", (unsigned)r.info.zone + 1u);
        break;
    case AZ_ACC_OUT_OF_BOUNDS:
        snprintf(msg, sizeof(msg), "zone %u: %s = %g is outside what the zones store accepts; nothing was written", (unsigned)r.info.zone + 1u, r.info.what,
                 (double)r.info.value);
        break;
    case AZ_ACC_ZONES_CHANGED:
        snprintf(msg, sizeof(msg), "zones changed since the run: a tuned zone was rewired, or its thermocouple type, offset, gains or model changed; run the autotune again; nothing was written");
        status = "409 Conflict";
        break;
    case AZ_ACC_NOMEM: snprintf(msg, sizeof(msg), "out of memory; nothing was written"); status = "500 Internal Server Error"; break;
    case AZ_ACC_SAVE_FAILED: snprintf(msg, sizeof(msg), "saving the configuration failed; nothing was written"); status = "500 Internal Server Error"; break;
    case AZ_ACC_REJECTED: snprintf(msg, sizeof(msg), "the zones store rejected a value; nothing was written"); status = "500 Internal Server Error"; break;
    default: break;
    }
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    char err[232];
    snprintf(err, sizeof(err), "{\"ok\":false,\"error\":\"%s\"}", msg);
    return httpd_resp_sendstr(req, err);
}

esp_err_t autotune_accept_post_handler(httpd_req_t *req)
{
    /* ack_unsettled is optional and defaults false -- an omitted body, or an
     * older client that has never heard of this field, gets exactly the
     * refuse-a-low-confidence-fit behavior autotune_engine_accept()'s own
     * comment documents; only an explicit "1" opts in to persisting a fit
     * that never genuinely settled. Same http_form_find_field() body-parse
     * pattern autotune_start_post_handler() above already uses, not a new
     * one. A body is optional here (the common case, accepting a genuinely
     * settled fit, needs none), so a missing/empty body is not an error. */
    /* adopt_ceiling (TODO.md 6A.4) is the same opt-in shape as ack_unsettled
     * just below: an omitted body, or an older client that has never heard
     * of this field, gets exactly today's behavior (gains/model only,
     * max_ramp_c_per_hr untouched) -- only an explicit "1"/"true" opts in
     * to also adopting the run's predicted ramp ceiling. See autotune_
     * engine_accept()'s own comment (autotune_engine.h) for what
     * "adopt" does and does not overwrite. */
    bool ack_unsettled = false;
    bool adopt_ceiling = false;
    /* Owner 2026-12-13: a relay run that started warm saves its model only on an explicit "1"/"true". */
    bool save_warm_model = false;
    if (req->content_len >= 96) {
        /* HR-04: an oversized body is a broken request; it must not change state with defaults. */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "request body too large");
        return ESP_OK;
    }
    if (req->content_len > 0) {
        char body[96];
        size_t received = 0;
        while (received < (size_t)req->content_len) {
            int ret = httpd_req_recv(req, body + received, req->content_len - received);
            if (ret <= 0) {
                /* HR-04: a failed read answers 400 and never reaches autotune_engine_accept(). */
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "request body read failed");
                return ESP_OK;
            }
            received += (size_t)ret;
        }
        {
            body[received] = '\0';
            /* Sized [8], not [4]: http_form_url_decode() (http_form.h)
             * requires o+1 < out_cap for every decoded byte it writes, so a
             * 4-byte cap can NEVER hold "true" (4 chars + NUL = 5 bytes,
             * and the o+1 < out_cap guard actually needs 6). A [4] buffer
             * silently truncated "true" to "tru" (or refused to decode it
             * at all, depending on where url_decode's write loop gave up),
             * so a client sending the literal string "true" (rather than
             * "1") could never opt in to either flag -- found in review. */
            char ack_val[8];
            int ack_len = http_form_find_field(body, "ack_unsettled", ack_val, sizeof(ack_val));
            ack_unsettled = (ack_len > 0) && (strcmp(ack_val, "1") == 0 || strcmp(ack_val, "true") == 0);
            char ceiling_val[8];
            int ceiling_len = http_form_find_field(body, "adopt_ceiling", ceiling_val, sizeof(ceiling_val));
            adopt_ceiling = (ceiling_len > 0) && (strcmp(ceiling_val, "1") == 0 || strcmp(ceiling_val, "true") == 0);
            char warm_val[8];
            int warm_len = http_form_find_field(body, "save_warm_model", warm_val, sizeof(warm_val));
            save_warm_model = (warm_len > 0) && (strcmp(warm_val, "1") == 0 || strcmp(warm_val, "true") == 0);
        }
    }

    {
        /* E5: an all-zones result is accepted atomically for the whole tuned set; it never falls into the single-zone accept. */
        unsigned acc_period = 0;
        uint8_t acc_mask = 0;
        bool acc_running = false;
        if (autotune_az_scope(&acc_period, &acc_mask, &acc_running, NULL)) {
            if (acc_running) { /* E6b: never fall into the single-zone accept with its misleading 400 */
                httpd_resp_set_status(req, "409 Conflict");
                httpd_resp_set_type(req, "application/json");
                return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"all-zones run in progress\"}");
            }
            return autotune_az_accept_respond(req);
        }
    }
    autotune_accept_opts_t accept_opts = {.ack_unsettled = ack_unsettled, .adopt_ceiling = adopt_ceiling,
                                         .save_warm_model = save_warm_model};
    autotune_accept_result_t accept_result = {0};
    if (!autotune_engine_accept(&accept_opts, &accept_result)) {
        if (accept_result.refused_by_mode_gate) {
            return system_mode_gate_http_send_refusal(req, accept_result.mode_reason);
        }
        /* The specific reason (never settled / extrapolation didn't
         * converge / tau inconsistent with the corrected gain) is in the
         * ESP_LOGW autotune_engine_accept() itself already emitted -- see
         * that function's own comment. This HTTP error stays generic
         * because the page's own /api/autotune poll already shows the
         * operator all three flags distinctly (model_settled/
         * model_extrapolation_converged/model_tau_consistent) BEFORE they
         * click Accept, which is the more useful place for that detail. */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "no completed autotune result to accept, or it is not fully trustworthy "
                            "yet (see the page for which condition) and needs ack_unsettled=1 to "
                            "accept anyway");
        return ESP_OK;
    }
    /* Review fix: report the ceiling-adoption outcome to the caller instead
     * of only the ESP_LOGx lines inside autotune_engine_accept() --
     * "adopted" vs "silently skipped" vs "rejected as out of range" were
     * previously indistinguishable from this response alone. */
    const char *outcome_name = "SKIPPED_NOT_REQUESTED";
    switch (accept_result.adoption) {
    case AUTOTUNE_CEILING_ADOPTED: outcome_name = "ADOPTED"; break;
    case AUTOTUNE_CEILING_SKIPPED_NOT_REQUESTED: outcome_name = "SKIPPED_NOT_REQUESTED"; break;
    case AUTOTUNE_CEILING_SKIPPED_RELAY_METHOD: outcome_name = "SKIPPED_RELAY_METHOD"; break;
    case AUTOTUNE_CEILING_SKIPPED_MODEL_NOT_PERSISTED: outcome_name = "SKIPPED_MODEL_NOT_PERSISTED"; break;
    case AUTOTUNE_CEILING_SKIPPED_ZERO: outcome_name = "SKIPPED_ZERO"; break;
    case AUTOTUNE_CEILING_SKIPPED_WOULD_TIGHTEN: outcome_name = "SKIPPED_WOULD_TIGHTEN"; break;
    case AUTOTUNE_CEILING_REJECTED_OUT_OF_RANGE: outcome_name = "REJECTED_OUT_OF_RANGE"; break;
    case AUTOTUNE_CEILING_SKIPPED_READ_FAILED: outcome_name = "SKIPPED_READ_FAILED"; break;
    case AUTOTUNE_CEILING_FAILED_TO_PERSIST: outcome_name = "FAILED_TO_PERSIST"; break;
    case AUTOTUNE_CEILING_REFUSED_NOT_WRITTEN: outcome_name = "REFUSED_NOT_WRITTEN"; break;
    }
    /* Sized to the longest actual response rather than a round number (this
     * task stack has been within 64 B of overflow before -- see
     * check_stack_margin_baseline.ps1). Longest pieces: the format's fixed
     * text is 81 bytes EXCLUDING the NUL terminator; the longest outcome
     * name is "SKIPPED_MODEL_NOT_PERSISTED" (27 bytes); both ceiling values
     * are validated to [0, ZONE_MAX_RAMP_C_PER_HR_MAX] = [0, 1000.0] before
     * ever reaching here (zones_config_set_max_ramp()'s own range check,
     * and the READ_FAILED/out-of-range paths above never populate a
     * nonzero value), so "%.1f" of either is at most 6 bytes ("1000.0").
     * Worst case both ceilings print at 6 bytes: 81 + 27 + 6 + 6 + 1 (NUL)
     * = 121; rounded up to a clean 128. */
    char json[128];
    int n = snprintf(json, sizeof(json),
                      "{\"ok\":true,\"ceiling_adoption\":\"%s\",\"ceiling_old_c_per_hr\":%.1f,"
                      "\"ceiling_new_c_per_hr\":%.1f}",
                      outcome_name, (double)accept_result.old_ceiling_c_per_hr,
                      (double)accept_result.new_ceiling_c_per_hr);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, n < 0 ? 0 : (size_t)n);
}

/* Streamed the same way history_csv_get_handler() is, for the same reason
 * (see that function's comment) -- a single ~69KB one-shot buffer was tried
 * first here too and is exactly the pattern that turned out to risk
 * ESP_ERR_NO_MEM against this board's actual runtime-free heap. */
#define AUTOTUNE_CSV_BATCH 128u

/* E6: the all-zones trace.csv. One stored sample per status.trace_period_s (40 s for an all-zones run, never assumed 10 s). Columns:
 * elapsed_s, temp_z<z>_<unit> per tuned zone (selected unit, blank = no reading), duty_z<z> per tuned zone (0..1, delivered mean); z is the 0-BASED zone
 * index (a machine column name, unchanged since E6; every operator-visible text counts zones from 1, so column temp_z0 is "zone 1"). The zones are the RUN's own set,
 * phase (ramp ... dwell, relay), segment (executor segment index, 7 = 7 or more), events (change / hold_now, '|' separated). Streamed from two small
 * buffers (a 96-row batch and one 160 B line), nothing large on the httpd stack. */
#define AUTOTUNE_AZ_CSV_BATCH 96u
static __attribute__((noinline)) esp_err_t autotune_az_trace_csv_send(httpd_req_t *req, unsigned period_s, uint8_t mask, uint32_t gen)
{
    autotune_az_trace_row_t *rows = persist_scratch_alloc(sizeof(autotune_az_trace_row_t) * AUTOTUNE_AZ_CSV_BATCH);
    char *line = persist_scratch_alloc(160);
    if (!rows || !line) {
        free(rows);
        free(line);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }
    if (period_s == 0u) period_s = 40u;
    const unit_pref_t up = unit_pref_get();
    const char *usuf = unit_pref_suffix(up);
    httpd_resp_set_type(req, "text/csv");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"autotune_trace.csv\"");

    size_t o = (size_t)snprintf(line, 160, "elapsed_s");
    for (unsigned z = 0; z < 3u; z++) {
        if (mask & (1u << z)) o += (size_t)snprintf(line + o, 160 - o, ",temp_z%u_%s", z, usuf);
    }
    for (unsigned z = 0; z < 3u; z++) {
        if (mask & (1u << z)) o += (size_t)snprintf(line + o, 160 - o, ",duty_z%u", z);
    }
    o += (size_t)snprintf(line + o, 160 - o, ",phase,segment,events\n");
    esp_err_t err = httpd_resp_send_chunk(req, line, o);

    size_t start = 0;
    while (err == ESP_OK) {
        size_t got = autotune_engine_get_az_trace(rows, start, AUTOTUNE_AZ_CSV_BATCH);
        if (autotune_engine_az_run_gen() != gen) { /* E6b: a new run replaced the trace under this download: stop with a visible error row, never a silent truncation */
            static const char k_restart_row[] = "error,run restarted during download: this file is incomplete\n";
            err = httpd_resp_send_chunk(req, k_restart_row, sizeof(k_restart_row) - 1u);
            break;
        }
        if (got == 0) break;
        for (size_t i = 0; i < got && err == ESP_OK; i++) {
            const autotune_az_trace_row_t *r = &rows[i];
            o = (size_t)snprintf(line, 160, "%lu", (unsigned long)(start + i) * period_s);
            for (unsigned z = 0; z < 3u; z++) {
                if (!(mask & (1u << z))) continue;
                if (r->reading_dc[z] == AUTOTUNE_TRACE_TEMP_INVALID) {
                    line[o++] = ',';
                } else {
                    const float c = (float)r->reading_dc[z] * 0.1f;
                    o += (size_t)snprintf(line + o, 160 - o, ",%.1f", (double)unit_pref_convert(c, up, UNIT_PREF_KIND_ABSOLUTE));
                }
            }
            for (unsigned z = 0; z < 3u; z++) {
                if (!(mask & (1u << z))) continue;
                if (r->q & AUTOTUNE_AZ_TRACE_Q_EVENT_ONLY) { /* a marker with no sample behind it: the duty is unknown, not heater-off */
                    line[o++] = ',';
                } else {
                    o += (size_t)snprintf(line + o, 160 - o, ",%.3f", (double)r->duty[z] / 255.0);
                }
            }
            const unsigned ph = AUTOTUNE_AZ_TRACE_SEG_PHASE(r->seg);
            const bool chg = (r->seg & AUTOTUNE_AZ_TRACE_SEG_CHANGE) != 0u;
            const bool hold = (r->seg & AUTOTUNE_AZ_TRACE_SEG_HOLD_NOW) != 0u;
            o += (size_t)snprintf(line + o, 160 - o, ",%s,%u,%s%s%s\n", k_az_seg_phase_names[ph],
                                  (unsigned)AUTOTUNE_AZ_TRACE_SEG_INDEX(r->seg), chg ? "change" : "", (chg && hold) ? "|" : "",
                                  hold ? "hold_now" : "");
            err = httpd_resp_send_chunk(req, line, o);
        }
        start += got;
        if (got < AUTOTUNE_AZ_CSV_BATCH) break;
    }
    free(rows);
    free(line);
    if (err == ESP_OK) {
        httpd_resp_send_chunk(req, NULL, 0);
    }
    return ESP_OK;
}

esp_err_t autotune_trace_csv_get_handler(httpd_req_t *req)
{
    {
        unsigned period_s = 0;
        uint8_t mask = 0;
        bool running = false;
        uint32_t gen = 0;
        if (autotune_az_scope(&period_s, &mask, &running, &gen)) {
            return autotune_az_trace_csv_send(req, period_s, mask, gen);
        }
    }
    autotune_sample_t *batch = persist_scratch_alloc(sizeof(autotune_sample_t) * AUTOTUNE_CSV_BATCH);
    char *line = persist_scratch_alloc(64);
    if (!batch || !line) {
        free(batch);
        free(line);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return ESP_OK;
    }

    httpd_resp_set_type(req, "text/csv");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"autotune_trace.csv\"");

    int n = snprintf(line, 64, "elapsed_s,measurement_c\n");
    esp_err_t err = httpd_resp_send_chunk(req, line, n > 0 ? (size_t)n : 0);

    size_t start = 0;
    while (err == ESP_OK) {
        size_t got = autotune_engine_get_trace(batch, start, AUTOTUNE_CSV_BATCH);
        if (got == 0) break;
        for (size_t i = 0; i < got && err == ESP_OK; i++) {
            n = snprintf(line, 64, "%.1f,%.2f\n", (double)batch[i].t_s, (double)batch[i].measurement_c);
            err = httpd_resp_send_chunk(req, line, n > 0 ? (size_t)n : 0);
        }
        start += got;
        if (got < AUTOTUNE_CSV_BATCH) break;
    }
    free(batch);
    free(line);
    if (err == ESP_OK) {
        httpd_resp_send_chunk(req, NULL, 0);
    }
    return ESP_OK;
}

