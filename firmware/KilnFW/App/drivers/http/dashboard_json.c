// See dashboard_json.h for why these two functions live in their own
// dependency-light file. NOT a verbatim move out of dashboard_http.c: three
// fields (ff_hold_used_matrix, ff_hold_infeasible, ff_membership_change_count)
// were added to both format strings and their argument lists in the same
// commit that relocated these functions, and append_zone_status_json()'s
// truncation path has since been changed to log and still close the array
// (see its doc comment in dashboard_json.h) instead of bailing silently.
#include "../common/json_escape_ctl.h"
#include "dashboard_json.h"
#include "profile_plan_remaining.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include <math.h>

static const char *TAG = "dashboard_json";

/* profile_executor_feedforward.c captures bd_ff_hold/bd_ff_climb/
 * bd_coupling_correction (and the other bd_* breakdown fields) BEFORE the
 * control path's own isfinite(u_ff) bail, so inf/NaN can reach here. %.4f on
 * a non-finite double emits bare `inf`/`nan`, which is not valid JSON and
 * breaks the whole /api/control response for the caller. Sanitize at this
 * emit site rather than the control path -- these fields are diagnostics,
 * not control inputs. */
static inline double bd_finite_or_zero(double v)
{
    return isfinite(v) ? v : 0.0;
}

uint8_t dashboard_aux_source(bool claimed, bool on)
{
    if (claimed) return DASHBOARD_AUX_SOURCE_RULE;
    return on ? DASHBOARD_AUX_SOURCE_MANUAL : DASHBOARD_AUX_SOURCE_OFF;
}

const char *dashboard_aux_source_str(uint8_t source)
{
    switch (source) {
    case DASHBOARD_AUX_SOURCE_RULE:   return "rule";
    case DASHBOARD_AUX_SOURCE_MANUAL: return "manual";
    default:                          return "off";
    }
}

bool dashboard_json_append_aux(char *json, size_t cap, size_t *o, uint8_t enabled_mask, uint8_t claim_mask,
                               uint8_t on_mask)
{
    size_t start = *o;
    size_t w = start;
    bool first = true;
    int n = snprintf(json + w, cap - w, ",\"aux\":[");
    if (n < 0 || (size_t)n >= cap - w) goto overflow;
    w += (size_t)n;
    for (uint8_t i = 0; i < AUX_OUTPUTS_COUNT; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        if (!(enabled_mask & bit)) continue;
        bool on = (on_mask & bit) != 0;
        n = snprintf(json + w, cap - w, "%s{\"relay\":%u,\"on\":%s,\"source\":\"%s\"}", first ? "" : ",",
                     (unsigned)i + 1u, on ? "true" : "false",
                     dashboard_aux_source_str(dashboard_aux_source((claim_mask & bit) != 0, on)));
        if (n < 0 || (size_t)n >= cap - w) goto overflow;
        w += (size_t)n;
        first = false;
    }
    n = snprintf(json + w, cap - w, "]");
    if (n < 0 || (size_t)n >= cap - w) goto overflow;
    *o = w + (size_t)n;
    return true;

overflow:
    json[start] = '\0';
    return false;
}

size_t json_append_clamped(char *json, size_t cap, size_t o, const char *fmt, ...)
{
    if (o > cap - 1) {
        /* Already at/over the limit (shouldn't happen if every prior call
         * went through this same function, but a caller mixing this with a
         * raw snprintf could hand in an already-overrun `o` -- clamp before
         * doing any arithmetic on it so `cap - o` below can never wrap). */
        return cap - 1;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(json + o, cap - o, fmt, ap);
    va_end(ap);
    if (n > 0) {
        o += (size_t)n;
    }
    return o > cap - 1 ? cap - 1 : o;
}

void json_escape(const char *src, char *out, size_t out_cap)
{
    kiln_json_escape_ctl(src, out, out_cap);
}

size_t append_trim_drop_json(char *json, size_t cap, size_t o, uint8_t mask, uint8_t why, uint8_t zone)
{
    return json_append_clamped(json, cap, o, "\"trim_drop\":{\"mask\":%u,\"why\":%u,\"zone\":%u}", (unsigned)mask, (unsigned)why,
                               (unsigned)zone);
}

/* ---- WP7b: the run-level witness object (dashboard_json.h documents the shape) ---- */
static void wj_num(char *dst, size_t cap, double v, const char *fmt)
{
    if (isfinite(v)) snprintf(dst, cap, fmt, v);
    else snprintf(dst, cap, "null");
}

static dashboard_witness_extra_fn s_witness_extra; /* .bss */

void dashboard_json_set_witness_extra(dashboard_witness_extra_fn fn) { s_witness_extra = fn; }

size_t append_witness_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st,
                           const char *(*cone_label)(int cone_index))
{
    if (st->state == PROFILE_EXEC_IDLE) return o;
    const bool has_seg = st->witness_seg != 0xFF;
    const bool setup = has_seg || st->witness_placed_mask != 0;
    o = json_append_clamped(json, cap, o,
                            "\"witness\":{\"setup\":%s,\"hot_start\":%s,\"pre_done\":%s,\"scheduled_dwell_min\":%d,"
                            "\"added_min\":%d,\"headroom_min\":%d,\"net_min\":%d,\"seq\":%u,\"cone_gen\":%lu,"
                            "\"placed_mask\":%u,\"observed_mask\":%u,\"anchored_mask\":%u,",
                            setup ? "true" : "false", st->witness_hot_start ? "true" : "false",
                            st->witness_pre_done ? "true" : "false", (int)st->witness_scheduled_dwell_min,
                            (int)st->witness_added_min, (int)st->witness_headroom_min, (int)st->witness_net_min,
                            (unsigned)st->witness_seq, (unsigned long)st->witness_cone_gen, (unsigned)st->witness_placed_mask,
                            (unsigned)st->witness_observed_mask, (unsigned)st->witness_anchored_mask);
    if (has_seg) o = json_append_clamped(json, cap, o, "\"seg\":%u,", (unsigned)st->witness_seg);
    else o = json_append_clamped(json, cap, o, "\"seg\":null,");
    if (st->witness_pinned_zone >= 0) o = json_append_clamped(json, cap, o, "\"pinned_zone\":%d,", (int)st->witness_pinned_zone);
    else o = json_append_clamped(json, cap, o, "\"pinned_zone\":null,");
    if (st->witness_cones_frozen) {
        o = json_append_clamped(json, cap, o, "\"cone_set\":[");
        for (int i = 0; i < 3; i++) {
            const char *lb = cone_label ? cone_label((int)st->witness_cone_set[i]) : NULL;
            char esc[24];
            if (lb) json_escape(lb, esc, sizeof(esc));
            else snprintf(esc, sizeof(esc), "%d", (int)st->witness_cone_set[i]);
            o = json_append_clamped(json, cap, o, "%s\"%s\"", i ? "," : "", esc);
        }
        o = json_append_clamped(json, cap, o, "],");
    } else {
        o = json_append_clamped(json, cap, o, "\"cone_set\":null,");
    }
    /* WP11: the ramp / late look is due now ("ramp" | "late" | "followup" | null) and the minutes until the next one (null: unknown or none pending). Live every
     * status, never part of the 20 s cache of s_witness_extra, so the prompt is never served stale. */
    o = json_append_clamped(json, cap, o, "\"look_due\":%s,", st->witness_look_due == 1 ? "\"ramp\"" : st->witness_look_due == 2 ? "\"late\"" : st->witness_look_due == 3 ? "\"followup\"" : "null");
    if (st->witness_look_eta_min >= 0) o = json_append_clamped(json, cap, o, "\"look_eta_min\":%d,", (int)st->witness_look_eta_min);
    else o = json_append_clamped(json, cap, o, "\"look_eta_min\":null,");
    /* "step_no_hold": a step peak with no hold and stretch off advances at once, so no look prompt can come (the page says so) */
    o = json_append_clamped(json, cap, o, "\"look_note\":%s,", st->witness_look_note == 1 ? "\"step_no_hold\"" : "null");
    o = json_append_clamped(json, cap, o, "\"hold_clock\":%u,", (unsigned)st->hold_clock);
    if (st->hot_stop_zone >= 0) o = json_append_clamped(json, cap, o, "\"hot_stop_zone\":%d,\"hot_stop_c\":%.1f,", (int)st->hot_stop_zone, (double)st->hot_stop_c);
    if (s_witness_extra != NULL && o < cap) o = s_witness_extra(json, cap, o, st);
    o = json_append_clamped(json, cap, o, "\"zones\":[");
    bool first = true;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const profile_exec_zone_status_t *z = &st->zones[zi];
        const bool placed = (st->witness_placed_mask >> zi) & 1u;
        if (!z->active && !placed) continue;
        char dm[16], os[16], ta[16];
        wj_num(dm, sizeof(dm), z->duty_mean_valid ? (double)z->duty_mean_300s : (double)NAN, "%.3f");
        wj_num(os, sizeof(os), z->active ? (double)z->own_setpoint_c : (double)NAN, "%.2f");
        wj_num(ta, sizeof(ta), z->active ? (double)z->trim_applied_c : (double)NAN, "%.2f");
        o = json_append_clamped(json, cap, o,
                                "%s{\"zone\":%u,\"placed\":%s,\"observed\":%s,\"anchored\":%s,\"duty_mean_300s\":%s,"
                                "\"own_setpoint_c\":%s,\"trim_applied_c\":%s}",
                                first ? "" : ",", (unsigned)zi, placed ? "true" : "false",
                                ((st->witness_observed_mask >> zi) & 1u) ? "true" : "false",
                                ((st->witness_anchored_mask >> zi) & 1u) ? "true" : "false", dm, os, ta);
        first = false;
    }
    o = json_append_clamped(json, cap, o, "]},");
    return o;
}

/* Shared by both handlers below: one JSON object per active zone. Appends
 * to *o, using the APPEND-into-json-buffer pattern every other handler in
 * dashboard_http.c already uses (the caller owns the buffer/APPEND macro
 * since C has no closures to hand this a local one). control_fields selects
 * between /api/profile_exec's exec-lifecycle shape and /api/control's
 * tuning-focused shape (TODO.md 6A.9 asks for both, as separate endpoints
 * with different focuses, not one bloated one). */
size_t append_zone_status_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st,
                               bool control_fields)
{
    int n;
    bool first = true;
    n = snprintf(json + o, cap - o, "\"zones\":[");
    if (n < 0 || (size_t)n >= cap - o) goto truncated;
    o += (size_t)n;
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const profile_exec_zone_status_t *z = &st->zones[zi];
        if (!z->active) continue;
        char reason_escaped[sizeof(z->fault_reason) * 2 + 1];
        reason_escaped[0] = '\0';
        if (z->faulted) {
            json_escape(z->fault_reason, reason_escaped, sizeof(reason_escaped));
        }
        if (control_fields) {
            /* ROADMAP.md M15 B4: the rest of the duty pipeline, alongside
             * the pre-existing pid_p/pid_i/pid_d/pid_ff (TODO.md 6A.9). See
             * zone_duty_breakdown_t's doc comment (profile_executor.h) for
             * what each field means. bd_pre_clamp_total is DERIVED here
             * (pid_p+pid_i+pid_d+pid_ff, pid.c's own `unclamped` local after
             * the integral floor and before the final [0,1] clamp) rather
             * than a separately-stored field -- see that struct's doc
             * comment for why. */
            const zone_duty_breakdown_t *bd = &z->duty_breakdown;
            double pre_clamp_total = (double)z->pid_p + (double)z->pid_i + (double)z->pid_d + (double)z->pid_ff;
            n = snprintf(json + o, cap - o,
                        "%s{\"zone\":%u,\"control_mode\":%u,\"actual_c\":%.2f,\"actual_valid\":%s,"
                        "\"tc_lag_corr_c\":%.2f,\"duty\":%.3f,\"relay_on\":%s,\"pid_p\":%.4f,\"pid_i\":%.4f,\"pid_d\":%.4f,"
                        "\"pid_ff\":%.4f,\"cooling_limited\":%s,\"faulted\":%s,\"fault_guard\":%u,"
                        "\"heat_blocked\":%s,\"heat_blocked_sources\":%lu,"
                        "\"relay_starved_s\":%.1f,\"relay_denied_reason\":%u,\"ff_hold_used_matrix\":%s,"
                        "\"ff_hold_infeasible\":%s,\"ff_membership_change_count\":%lu,"
                        "\"bd_ff_hold\":%.4f,\"bd_ff_climb\":%.4f,\"bd_coupling_correction\":%.4f,"
                        "\"bd_ff_rate_pretaper\":%.5f,\"bd_ff_rate_posttaper\":%.5f,"
                        "\"bd_kp_effective\":%.5f,\"bd_ki_effective\":%.5f,\"bd_kd_effective\":%.5f,"
                        "\"bd_pre_clamp_total\":%.4f,\"bd_post_clamp_total\":%.4f,"
                        "\"bd_load_cap_boost\":%.4f,\"bd_final_commanded\":%.4f}",
                        first ? "" : ",", zi, z->control_mode, (double)(z->actual_valid ? z->actual_c : 0.0f),
                        z->actual_valid ? "true" : "false",
                        z->actual_valid ? (double)z->tc_lag_corr_cc / 100.0 : 0.0,
                        (double)z->duty,
                        z->relay_commanded_on ? "true" : "false", (double)z->pid_p, (double)z->pid_i,
                        (double)z->pid_d, (double)z->pid_ff, z->cooling_limited ? "true" : "false",
                        z->faulted ? "true" : "false", z->fault_guard,
                        z->heat_blocked ? "true" : "false", (unsigned long)z->heat_blocked_sources,
                        (double)z->relay_starved_s, (unsigned)z->relay_denied_reason,
                        z->ff_hold_used_matrix ? "true" : "false", z->ff_hold_infeasible ? "true" : "false",
                        (unsigned long)z->ff_membership_change_count,
                        bd_finite_or_zero((double)bd->ff_hold), bd_finite_or_zero((double)bd->ff_climb),
                        bd_finite_or_zero((double)bd->coupling_correction),
                        bd_finite_or_zero((double)bd->ff_rate_pretaper_c_per_s),
                        bd_finite_or_zero((double)bd->ff_rate_posttaper_c_per_s),
                        bd_finite_or_zero((double)bd->kp_effective), bd_finite_or_zero((double)bd->ki_effective),
                        bd_finite_or_zero((double)bd->kd_effective),
                        bd_finite_or_zero(pre_clamp_total), bd_finite_or_zero((double)bd->post_clamp_total),
                        bd_finite_or_zero((double)bd->load_cap_boost),
                        bd_finite_or_zero((double)bd->final_commanded));
        } else {
            /* firing_stats (PID_EXPANSION_PLAN.md Phase 7a dashboard wiring):
             * profile_exec_zone_status_t::firing_stats, live and still
             * accumulating while RUNNING/PAUSED, frozen at DONE/FAULTED --
             * see that field's own doc comment (profile_executor.h) for the
             * exclusion/sign/units rules. Nested rather than flattened so the
             * shape is self-describing and doesn't collide with any existing
             * top-level zone key. Only on the /api/profile_exec shape
             * (control_fields==false) per the sizing note in
             * dashboard_json.h -- /api/control stays tuning-focused. */
            const profile_exec_firing_stats_t *fs = &z->firing_stats;
            /* Heat-work object (heatwork_estimator.h): omitted entirely until
             * a firing has run since boot. cone/target_cone/pct/eq_c are null when
             * not known. next_cone/next_pct: the cone after the one reached and the progress towards it (null on the last cone). Worst case ~132 B. */
            char hw_json[192];
            hw_json[0] = '\0';
            if (z->heatwork.valid) {
                const heatwork_report_t *hw = &z->heatwork;
                char cone_s[16], tgt_s[16], pct_s[12], eq_s[16], nxt_s[16], npct_s[12];
                if (hw->cone) snprintf(cone_s, sizeof(cone_s), "\"%.7s\"", hw->cone); else strcpy(cone_s, "null");
                if (hw->has_target && hw->target_cone) {
                    snprintf(tgt_s, sizeof(tgt_s), "\"%.7s\"", hw->target_cone);
                    snprintf(pct_s, sizeof(pct_s), "%.1f", (double)hw->pct);
                } else {
                    strcpy(tgt_s, "null");
                    strcpy(pct_s, "null");
                }
                if (hw->eq_valid) snprintf(eq_s, sizeof(eq_s), "%.1f", (double)hw->eq_c); else strcpy(eq_s, "null");
                if (hw->next_cone) {
                    snprintf(nxt_s, sizeof(nxt_s), "\"%.7s\"", hw->next_cone);
                    snprintf(npct_s, sizeof(npct_s), "%.1f", (double)hw->next_pct);
                } else {
                    strcpy(nxt_s, "null");
                    strcpy(npct_s, "null");
                }
                snprintf(hw_json, sizeof(hw_json),
                         ",\"heatwork\":{\"active\":%s,\"cone\":%s,\"target_cone\":%s,\"pct\":%s,\"eq_c\":%s,\"next_cone\":%s,\"next_pct\":%s}",
                         hw->active ? "true" : "false", cone_s, tgt_s, pct_s, eq_s, nxt_s, npct_s);
            }
            if (z->ridethru != 0) { /* decision 71: only while a zone rides through; ~24 B inside hw_json's 192 */
                size_t hl = strlen(hw_json);
                snprintf(hw_json + hl, sizeof(hw_json) - hl, ",\"rt\":%u,\"rtf\":%d%s", (unsigned)(z->ridethru & 3u), (int)z->ridethru_follow,
                         (z->ridethru & 8u) ? ",\"rtg4\":1" : ((z->ridethru & 4u) ? ",\"rtj7\":1" : "")); /* j7ride +9 B: inside hw_json's 192; g4follow: rtg4 takes the place of rtj7 (same size), the cause is the guard, not the connector */
            }
            n = snprintf(json + o, cap - o,
                        "%s{\"zone\":%u,\"actual_c\":%.2f,\"actual_valid\":%s,\"tc_lag_corr_cc\":%d,\"cool_slow\":%s,\"relay_on\":%s,"
                        "\"duty\":%.3f,\"control_mode\":%u,\"faulted\":%s,\"fault_reason\":\"%s\","
                        "\"fault_guard\":%u,\"heat_blocked\":%s,\"heat_blocked_sources\":%lu,"
                        "\"relay_starved_s\":%.1f,\"relay_denied_reason\":%u,"
                        "\"ff_hold_used_matrix\":%s,\"ff_hold_infeasible\":%s,"
                        "\"ff_membership_change_count\":%lu,"
                        "\"ramp_lag_sustained\":%s,\"ramp_lag_held_s\":%.2f,"
                        "\"ramp_lag_commanded_rate_c_per_hr\":%.2f,\"ramp_lag_achieved_rate_c_per_hr\":%.2f,"
                        "\"firing_stats\":{\"mean_error_c\":%.2f,\"max_overshoot_c\":%.2f,"
                        "\"max_overshoot_elapsed_s\":%lu,\"max_overshoot_segment\":%u,"
                        "\"max_undershoot_c\":%.2f,\"max_undershoot_elapsed_s\":%lu,"
                        "\"max_undershoot_segment\":%u,\"iae_raw_c_s\":%.2f,\"iae_normalized\":%.4f,"
                        "\"ramp_err_mean_c\":%.2f,\"ramp_err_max_c\":%.2f,\"dwell_err_mean_c\":%.2f,"
                        "\"dwell_err_max_c\":%.2f,\"sample_count\":%lu,\"excluded_sample_count\":%lu,"
                        "\"duration_s\":%lu}%s}",
                        first ? "" : ",", zi, (double)(z->actual_valid ? z->actual_c : 0.0f),
                        z->actual_valid ? "true" : "false", z->actual_valid ? (int)z->tc_lag_corr_cc : 0, z->cool_slow ? "true" : "false",
                        z->relay_commanded_on ? "true" : "false",
                        (double)z->duty, z->control_mode, z->faulted ? "true" : "false", reason_escaped,
                        z->fault_guard, z->heat_blocked ? "true" : "false",
                        (unsigned long)z->heat_blocked_sources,
                        (double)z->relay_starved_s, (unsigned)z->relay_denied_reason,
                        z->ff_hold_used_matrix ? "true" : "false", z->ff_hold_infeasible ? "true" : "false",
                        (unsigned long)z->ff_membership_change_count,
                        z->ramp_lag_sustained ? "true" : "false", (double)z->ramp_lag_held_s,
                        (double)z->ramp_lag_commanded_rate_c_per_hr, (double)z->ramp_lag_achieved_rate_c_per_hr,
                        (double)fs->mean_error_c, (double)fs->max_overshoot_c,
                        (unsigned long)fs->max_overshoot_elapsed_s, fs->max_overshoot_segment,
                        (double)fs->max_undershoot_c, (unsigned long)fs->max_undershoot_elapsed_s,
                        fs->max_undershoot_segment, (double)fs->iae_raw_c_s, (double)fs->iae_normalized,
                        (double)fs->ramp_err_mean_c, (double)fs->ramp_err_max_c,
                        (double)fs->dwell_err_mean_c, (double)fs->dwell_err_max_c,
                        (unsigned long)fs->sample_count, (unsigned long)fs->excluded_sample_count,
                        (unsigned long)fs->duration_s, hw_json);
        }
        if (n < 0 || (size_t)n >= cap - o) goto truncated;
        o += (size_t)n;
        first = false;
    }
    n = snprintf(json + o, cap - o, "]");
    if (n > 0 && (size_t)n < cap - o) o += (size_t)n;
    if (!control_fields) {
        /* Spare-relay WP-3: the aux outputs this run has taken over, one
         * object per claimed aux (an empty array while none). /api/profile_exec
         * only -- /api/control's budget is untouched. A truncation here just
         * drops the tail of this array; it is closed below so the document
         * stays parseable (the buffer is sized for the full set, see
         * DASHBOARD_JSON_PROFILE_EXEC_BUF_SIZE). */
        n = snprintf(json + o, cap - o, ",\"aux\":[");
        if (n < 0 || (size_t)n >= cap - o) goto truncated;
        o += (size_t)n;
        bool aux_first = true;
        for (uint8_t ai = 0; ai < AUX_OUTPUTS_COUNT; ai++) {
            if (!st->aux[ai].claimed) continue;
            n = snprintf(json + o, cap - o,
                         "%s{\"relay\":%u,\"commanded_on\":%s,\"actuated_on\":%s,\"rule_reason\":%u,"
                         "\"on_time_s\":%lu,\"switch_count\":%lu}",
                         aux_first ? "" : ",", (unsigned)ai + 1u, st->aux[ai].commanded_on ? "true" : "false",
                         st->aux[ai].actuated_on ? "true" : "false", (unsigned)st->aux[ai].rule_reason, (unsigned long)st->aux[ai].on_time_s,
                         (unsigned long)st->aux[ai].switch_count);
            if (n < 0 || (size_t)n >= cap - o) goto truncated;
            o += (size_t)n;
            aux_first = false;
        }
        n = snprintf(json + o, cap - o, "]");
        if (n > 0 && (size_t)n < cap - o) o += (size_t)n;
    }
    return o;

truncated:
    /* A truncation here used to bail silently (return o unchanged, array
     * left open) -- the caller (dashboard_http.c's two handlers) still
     * appended its own trailing '}' on top of that, producing an
     * unterminated "zones":[{...},{...} -- invalid JSON served with HTTP
     * 200 and no error anywhere on the wire or in the log. Log it by name
     * (which shape, how big the buffer was) so a future field addition that
     * outgrows the budget is loud instead of silent, and still close the
     * array so the document stays at least PARSEABLE (fewer zones than
     * expected beats a syntax error). */
    ESP_LOGE(TAG, "%s JSON truncated at %u/%u bytes -- raise DASHBOARD_JSON_%s_BUF_SIZE "
             "(dashboard_json.h)", control_fields ? "/api/control" : "/api/profile_exec",
             (unsigned)o, (unsigned)cap, control_fields ? "CONTROL" : "PROFILE_EXEC");
    n = snprintf(json + o, cap - o, "]");
    if (n > 0 && (size_t)n < cap - o) o += (size_t)n;
    return o;
}

size_t append_exec_witness_zones_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st,
                                      const char *(*cone_label)(int cone_index), uint8_t trim_mask, uint8_t trim_why, uint8_t trim_zone)
{
    o = append_witness_json(json, cap, o, st, cone_label);
    o = append_trim_drop_json(json, cap, o, trim_mask, trim_why, trim_zone);
    o = json_append_clamped(json, cap, o, ",\"ct_drift\":%u,\"ct_drift_a\":[", (unsigned)st->ct_norm_drift_mask); /* ctnormdrift: zones whose CT current differs from the stored normal, and the window mean behind each */
    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        double a = (double)st->ct_norm_drift_a[zi];
        if (!isfinite(a) || a < 0.0) a = 0.0;
        if (a > 999.9) a = 999.9;
        o = json_append_clamped(json, cap, o, "%s%.1f", zi ? "," : "", a);
    }
    o = json_append_clamped(json, cap, o, "],");
    /* tcdrop: per-zone thermocouple reading dropouts this run and the longest, seconds; present only once a zone had one (<= ~70 B). */
    {
        bool tcd_any = false;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) tcd_any = tcd_any || st->tc_drop_n[zi] != 0u;
        if (tcd_any) {
            o = json_append_clamped(json, cap, o, "\"tc_drops\":[");
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) o = json_append_clamped(json, cap, o, "%s%u", zi ? "," : "", (unsigned)st->tc_drop_n[zi]);
            o = json_append_clamped(json, cap, o, "],\"tc_drop_s\":[");
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) o = json_append_clamped(json, cap, o, "%s%u", zi ? "," : "", (unsigned)st->tc_drop_s[zi]);
            o = json_append_clamped(json, cap, o, "],");
            if ((st->tc_fall_mask & PE_TC_FALL_MASK) != 0u) o = json_append_clamped(json, cap, o, "\"tc_fall\":%u,", (unsigned)(st->tc_fall_mask & PE_TC_FALL_MASK));
        }
        if (st->tc_held_mask != 0u) o = json_append_clamped(json, cap, o, "\"tc_held\":%u,", (unsigned)st->tc_held_mask);
        /* TCNOISE: zone bits of a thermocouple reading that jumps at its own heater's switching edges this firing (advice only, kept until the next start); emitted only when non-zero (<= 14 B) */
        if ((st->tc_fall_mask & PE_TC_NOISE_MASK) != 0u) o = json_append_clamped(json, cap, o, "\"tc_noise\":%u,", (unsigned)((st->tc_fall_mask & PE_TC_NOISE_MASK) / PE_TC_NOISE_BIT0));
        {
            bool tcs_any = false;
            for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) tcs_any = tcs_any || st->tc_step_c[zi] != 0;
            if (tcs_any) { /* tcstep: signed size in C of a reading step that persisted; <= ~40 B */
                o = json_append_clamped(json, cap, o, "\"tc_step\":[");
                for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) o = json_append_clamped(json, cap, o, "%s%d", zi ? "," : "", (int)st->tc_step_c[zi]);
                o = json_append_clamped(json, cap, o, "],");
            }
        }
    }
    if (st->ct_none_mask) o = json_append_clamped(json, cap, o, "\"ct_none\":%u,", (unsigned)st->ct_none_mask); /* G12: zones whose relay is on but no current flows (bit 7: every measured zone, the contactor); emitted only when non-zero */
    if (st->weld_mask) o = json_append_clamped(json, cap, o, "\"weld\":%u,", (unsigned)(st->weld_mask & 0x07u)); /* WELD-REPORT: zone bits of a heater relay found stuck on; only when non-zero (<= 10 B) */
    if (st->at_warmup_hold) o = json_append_clamped(json, cap, o, "\"at_warmup_hold\":true,"); /* ATCANDLE-L5: the autotune's candle warm-up hold may end early; only when set (<= 20 B) */
    if (st->ct_silent_mask) o = json_append_clamped(json, cap, o, "\"ct_silent\":%u,", (unsigned)st->ct_silent_mask); /* SENSOR-SILENT: zone bits of a configured current sensor with no usable sample for 300 relay-on seconds this firing; only when non-zero (<= 16 B) */
    return append_zone_status_json(json, cap, o, st, false);
}

size_t dashboard_exec_append_weak_release_json(char *json, size_t cap, size_t o, const profile_exec_weak_release_t *wrp)
{
    static const char *const reason_name[] = {"none", "equal_miss", "backstop", "cap", "drift_end", "j7_end", "plateau_end", "heatwork_end", "overfire_end", "slow_end", "tclost_end", "glaze_end", "limit_end", "limit_cool_end"};
    const unsigned r = wrp->reason < 14u ? wrp->reason : 0u; /* j7_end (onezone1a): e = the zone's reading and s = the safety thermocouple's, both in C, at the end; plateau_end (G4CLIMB) and heatwork_end (STALLEND): e = the zone's reading (C) at the end */
    const size_t o0 = o; /* all or nothing: an object that does not fit is left out whole */
    o = json_append_clamped(json, cap, o, "\"weak_release\":{\"zone\":%d,\"mask\":%u,\"reason\":\"%s\",\"held_min\":%.1f,\"e\":%.3f,\"s\":%.3f",
                            (int)wrp->zone, (unsigned)wrp->mask, reason_name[r], (double)wrp->held_s / 60.0,
                            isfinite(wrp->e) ? (double)wrp->e : -1.0, isfinite(wrp->s) ? (double)wrp->s : -1.0);
    if (wrp->lb_deferred) o = json_append_clamped(json, cap, o, ",\"deferred\":true"); /* LEADBACK round 3: the lead back-off was released for the run because a finish-short verdict was deferred (a longer firing; kept after the end for the thermocouple hint) */
    if (wrp->lb_deferred && wrp->lb_why == 2u) o = json_append_clamped(json, cap, o, ",\"deferred_why\":\"creep\""); /* G4SAG-R1: the zone still heats, slowly, toward its peak (no back-off was involved); the page's plain reason */
    if (wrp->lb_deferred && wrp->lb_dip) o = json_append_clamped(json, cap, o, ",\"deferred_dip\":true"); /* G4SAG-WAIT: the ending is put off while the kiln recovers from a dip (a mains drop, a door); the page's plain reason */
    if (wrp->defer_slow) o = json_append_clamped(json, cap, o, ",\"deferred_about\":true"); /* G4SAG-R1 M6: the remaining time counts from the measured climb: the page says "about" */
    if (wrp->lb_wait) o = json_append_clamped(json, cap, o, ",\"deferred_wait\":true"); /* second review: the firing is still climbing or waiting: the page shows its line about the longer firing only then */
    if (wrp->hold_heat_end_s) o = json_append_clamped(json, cap, o, ",\"hold_heat_end_s\":%u", (unsigned)wrp->hold_heat_end_s); /* peakfix part H: emitted only when this run's peak hold ended on heat work */
    if (wrp->mask) { /* WZNOTE: per released zone, 0 for a zone not released */
        o = json_append_clamped(json, cap, o, ",\"short_c\":[%d,%d,%d]", (wrp->mask & 1u) ? (int)wrp->short_c[0] : 0, (wrp->mask & 2u) ? (int)wrp->short_c[1] : 0, (wrp->mask & 4u) ? (int)wrp->short_c[2] : 0);
        o = json_append_clamped(json, cap, o, ",\"held_min_z\":[%u,%u,%u]", (wrp->mask & 1u) ? (unsigned)wrp->held_min_z[0] : 0u, (wrp->mask & 2u) ? (unsigned)wrp->held_min_z[1] : 0u, (wrp->mask & 4u) ? (unsigned)wrp->held_min_z[2] : 0u);
    }
    if (wrp->boot_fs) o = json_append_clamped(json, cap, o, ",\"boot_fs\":{\"reason\":\"%s\",\"mask\":%u}", (wrp->boot_reason < 14u ? reason_name[wrp->boot_reason] : "other"), (unsigned)wrp->boot_mask); /* FSNOTICE-REBOOT: only while IDLE after a reboot, <= 50 B */
    o = json_append_clamped(json, cap, o, "},");
    return (o >= cap - 1) ? o0 : o;
}

/* WARMNOTE (public, <= 130 B worst case with 12 steps, ~45 B typical): a firing that joined its program part way says so. "c" = the kiln reading it
 * judged by (C), "e" = the entry step (0-based, as segment_index), "r" = [[io_target, minutes left], ...] of the relay/IO steps still running there
 * (profile_segment_t::io_target encoding). All or nothing; only while RUNNING or PAUSED and only for a warm start (a cold start emits nothing). */
static size_t append_warm_json(char *json, size_t cap, size_t o, const profile_exec_status_t *st)
{
    if (!st->warm_started || (st->state != PROFILE_EXEC_RUNNING && st->state != PROFILE_EXEC_PAUSED) || !isfinite(st->warm_start_c)) return o;
    const size_t o0 = o;
    o = json_append_clamped(json, cap, o, "\"warm\":{\"c\":%.1f,\"e\":%u,\"r\":[", (double)st->warm_start_c, (unsigned)st->warm_start_entry_segment);
    bool first = true;
    for (uint8_t i = 0; i < st->warm_start_replayed_count && i < PROFILE_MAX_SEGMENTS; i++) {
        const uint8_t seg = st->warm_start_replayed_segments[i];
        if (st->warm_start_left_min[i] == 0u || seg >= PROFILE_MAX_SEGMENTS) continue;
        o = json_append_clamped(json, cap, o, "%s[%u,%u]", first ? "" : ",", (unsigned)st->segments[seg].io_target, (unsigned)st->warm_start_left_min[i]);
        first = false;
    }
    o = json_append_clamped(json, cap, o, "]},");
    return (o + 1 >= cap) ? o0 : o;
}

/* TODO.md 6A.3's "no auto-resume" breadcrumb under its own "last_run" key -- deliberately NOT merged into the live status fields. "present"
 * is false whenever there is nothing to report (first boot, or acknowledged). uptime_at_write_s, not a timestamp (no RTC; see run_state.h). */
static size_t append_last_run_json(char *json, size_t cap, size_t o, const run_state_record_t *rec, bool interrupted, const char *phase)
{
    int n;
    if (rec == NULL) {
        n = snprintf(json + o, cap - o, "\"last_run\":{\"present\":false},");
        return (n < 0 || (size_t)n >= cap - o) ? o : o + (size_t)n;
    }
    char name_escaped[sizeof(rec->profile_name) * 2 + 1];
    json_escape(rec->profile_name, name_escaped, sizeof(name_escaped));
    char reason_escaped[sizeof(rec->fault_reason) * 2 + 1];
    json_escape(rec->fault_reason, reason_escaped, sizeof(reason_escaped));
    n = snprintf(json + o, cap - o,
        "\"last_run\":{\"present\":true,\"interrupted\":%s,\"phase\":\"%s\",\"profile_id\":%u,"
        "\"profile_name\":\"%s\",\"zone_mask\":%u,\"segment_index\":%u,\"segment_count\":%u,"
        "\"dwelling\":%s,\"target_c\":%.2f,\"segment_elapsed_s\":%lu,\"uptime_at_write_s\":%lu,"
        "\"fault_guard\":%u,\"fault_reason\":\"%s\",\"weak_release_mask\":%u,\"weak_release_reason\":%u},",
        interrupted ? "true" : "false", phase ? phase : "unknown", rec->profile_id, name_escaped, rec->zone_mask,
        rec->segment_index, rec->segment_count, rec->dwelling ? "true" : "false", (double)rec->target_c,
        (unsigned long)rec->segment_elapsed_s, (unsigned long)rec->uptime_s, rec->fault_guard, reason_escaped,
        (unsigned)rec->weak_mask, (unsigned)rec->weak_reason);
    return (n < 0 || (size_t)n >= cap - o) ? o : o + (size_t)n;
}

size_t dashboard_json_render_plan_ahead(const profile_exec_status_t *st, profile_plan_point_t *pts, size_t pts_cap, char *out, size_t out_cap)
{
    size_t o = 0;
    bool known = false;
    float left_s = 0.0f;
    size_t n = 0;
    if (out == NULL || out_cap < 5) {
        return 0;
    }
    if ((st->state == PROFILE_EXEC_RUNNING || st->state == PROFILE_EXEC_PAUSED) && st->segment_count > 0 && isfinite(st->target_c) &&
        pts != NULL && pts_cap > 0) {
        n = profile_plan_remaining_rate(st->segments, st->segment_count, st->segment_index, st->dwelling, st->target_c,
                                        (float)st->dwell_remaining_s, pts, pts_cap, &left_s, &known, st->resume_climb_rate_c_per_hr);
    }
    if (!known || n == 0) {
        memcpy(out, "null", 5);
        return 4;
    }
    out[o++] = '[';
    for (size_t i = 0; i < n; i++) {
        int w = snprintf(out + o, out_cap - o, "%s[%lu,%.1f]", i ? "," : "", (unsigned long)(pts[i].t + 0.5f), (double)pts[i].c);
        if (w < 0 || (size_t)w + 2 > out_cap - o) { /* does not fit: no plan beats a truncated one */
            memcpy(out, "null", 5);
            return 4;
        }
        o += (size_t)w;
    }
    out[o++] = ']';
    out[o] = '\0';
    return o;
}

size_t dashboard_json_format_exec_status(char *json, size_t cap, const profile_exec_status_t *st, const char *state_name,
                                         const char *total_planned, uint32_t elapsed_s, const char *remaining, bool remaining_is_estimate,
                                         const char *plan_ahead, const profile_exec_weak_release_t *wrp, const run_state_record_t *rec, bool rec_interrupted,
                                         const char *rec_phase, uint8_t trim_mask, uint8_t trim_why, uint8_t trim_zone,
                                         const char *(*cone_label)(int cone_index), bool autotune_active, uint32_t at_hold_max_left_s, uint32_t at_relay_need_s,
                                         const char *runs_json, float at_test_c, uint8_t limit_h)
{
    char at_test_text[16];
    if (isfinite(at_test_c)) snprintf(at_test_text, sizeof(at_test_text), "%.1f", (double)at_test_c); else snprintf(at_test_text, sizeof(at_test_text), "null");
    char name_escaped[sizeof(st->profile_name) * 2 + 1];
    json_escape(st->profile_name, name_escaped, sizeof(name_escaped));
    char reason_escaped[sizeof(st->fault_reason) * 2 + 1];
    json_escape(st->fault_reason, reason_escaped, sizeof(reason_escaped));
    char pause_escaped[sizeof(st->pause_reason) * 2 + 1];
    json_escape(st->pause_reason, pause_escaped, sizeof(pause_escaped));
    int n = snprintf(json, cap,
        "{\"state\":\"%s\",\"profile_id\":%u,\"profile_name\":\"%s\",\"zone_mask\":%u,"
        "\"segment_index\":%u,\"segment_count\":%u,\"dwelling\":%s,\"target_c\":%.2f,"
        "\"segment_elapsed_s\":%lu,\"dwell_remaining_s\":%lu,\"ramp_lock_held\":%s,"
        "\"ramp_lock_lagging_mask\":%u,\"ramp_stretch_segment_s\":%.2f,\"ramp_stretch_total_s\":%.2f,"
        "\"fault_reason\":\"%s\",\"pause_reason\":\"%s\",\"fault_guard\":%u,\"mode_state_fault_latched\":%s,"
        "\"mode_state_violation_count\":%lu,\"zone_blocked_mask\":%u,\"autotune_active\":%s,\"at_hold_max_left_s\":%lu,\"at_relay_need_s\":%lu,"
        "\"total_planned_s\":%s,\"elapsed_s\":%lu,\"remaining_s\":%s,\"remaining_is_estimate\":%s,\"plan_ahead\":%s,\"runs\":%s,\"at_test_c\":%s,\"limit_h\":%u,",
        state_name, st->profile_id, name_escaped, st->zone_mask, st->segment_index,
        st->segment_count, st->dwelling ? "true" : "false", (double)st->target_c,
        (unsigned long)st->segment_elapsed_s, (unsigned long)st->dwell_remaining_s,
        st->ramp_lock_held ? "true" : "false", st->ramp_lock_lagging_mask,
        (double)st->ramp_stretch_segment_s, (double)st->ramp_stretch_total_s,
        reason_escaped, pause_escaped, st->fault_guard,
        st->mode_state_fault_latched ? "true" : "false", (unsigned long)st->mode_state_violation_count,
        (unsigned)st->zone_blocked_mask, autotune_active ? "true" : "false", (unsigned long)at_hold_max_left_s, (unsigned long)at_relay_need_s,
        total_planned, (unsigned long)elapsed_s, remaining, remaining_is_estimate ? "true" : "false",
        plan_ahead != NULL ? plan_ahead : "null", runs_json != NULL && runs_json[0] != '\0' ? runs_json : "[]", at_test_text, (unsigned)limit_h);
    size_t o = (n < 0 || (size_t)n >= cap) ? cap - 1 : (size_t)n;
    /* last_run BEFORE the zones array on purpose: the zones array is the unbounded-ish one, so a verbose fault can never be what drops it. */
    if (o < cap - 1) o = dashboard_exec_append_weak_release_json(json, cap, o, wrp);
    /* A missed target with no release reason (the whole program ran): the LCD says "Target not reached, see web page", so the page must have it. Only when set, <= 53 B. */
    if (pe_fs_told(st->finish_short) && o < cap - 1) {
        o = json_append_clamped(json, cap, o, "\"finish_short\":true,\"target_shortfall_c\":%.1f,", isfinite(st->target_shortfall_c) ? (double)st->target_shortfall_c : 0.0);
        if (pe_fs_zones(st->finish_short) != 0u && o < cap - 1) o = json_append_clamped(json, cap, o, "\"finish_short_zones\":%u,", (unsigned)pe_fs_zones(st->finish_short)); /* only when some zones missed and others did not */
    }
    if (o < cap - 1) o = append_warm_json(json, cap, o, st); /* WARMNOTE */
    if (o < cap - 1) o = append_last_run_json(json, cap, o, rec, rec_interrupted, rec_phase);
    o = append_exec_witness_zones_json(json, cap, o, st, cone_label, trim_mask, trim_why, trim_zone);
    if (o + 1 < cap) json[o++] = '}';
    json[o < cap ? o : cap - 1] = '\0';
    return o;
}

/* ---- GET /api/autotune body ----------------------------------------------
 * Moved out of dashboard_http.c's autotune_status_get_handler() verbatim
 * (2026-08-31 dashboard-split pass) -- these three name-lookup helpers and
 * the format function below have no dependency beyond autotune_engine.h's
 * types, json_escape() (above), and libc, so they host-test the same way
 * append_zone_status_json() does. See dashboard_json.h's doc comment on
 * dashboard_format_autotune_status_json(). */
static const char *autotune_state_name(autotune_engine_state_t s)
{
    switch (s) {
    case AUTOTUNE_ENGINE_IDLE: return "idle";
    case AUTOTUNE_ENGINE_DONE: return "done";
    case AUTOTUNE_ENGINE_ABORTED: return "aborted";
    case AUTOTUNE_ENGINE_ALLZONES: return "allzones";
    default: return "unknown";
    }
}

/* The rule is reported by name rather than by enum value because it is the
 * one part of a proposal an operator has to be able to judge for themselves:
 * "ziegler-nichols" is a warning label (pid_autotune.h: it is *designed* to
 * leave the loop oscillating), and a bare integer would not be. */
static const char *autotune_rule_name(autotune_rule_t r)
{
    switch (r) {
    case AUTOTUNE_RULE_SIMC: return "simc";
    case AUTOTUNE_RULE_ZIEGLER_NICHOLS: return "ziegler-nichols";
    case AUTOTUNE_RULE_TYREUS_LUYBEN: return "tyreus-luyben";
    case AUTOTUNE_RULE_COHEN_COON: return "cohen-coon";
    default: return "unknown";
    }
}

/* Same reasoning as autotune_rule_name() above: PID_EXPANSION_PLAN.md Phase 1
 * added this enum specifically so a refusal is distinguishable from every
 * other refusal (and from success) rather than collapsing to the same silent
 * kp=ki=kd=0 -- so the page gets the code by name, not just the number. */
static const char *autotune_refusal_name(autotune_refusal_t r)
{
    switch (r) {
    case AUTOTUNE_REFUSAL_OK: return "ok";
    case AUTOTUNE_REFUSAL_INVALID_MODEL: return "invalid_model";
    case AUTOTUNE_REFUSAL_RULE_NOT_ON_THIS_PATH: return "rule_not_on_this_path";
    case AUTOTUNE_REFUSAL_DEAD_TIME_TOO_SMALL: return "dead_time_too_small";
    case AUTOTUNE_REFUSAL_NONPOSITIVE_TAU: return "nonpositive_tau";
    case AUTOTUNE_REFUSAL_NONPOSITIVE_GAIN: return "nonpositive_gain";
    default: return "unknown";
    }
}

int dashboard_format_autotune_status_json(char *json, size_t cap, const autotune_engine_status_t *st)
{
    char reason_escaped[sizeof(st->abort_reason) * 2 + 1];
    json_escape(st->abort_reason, reason_escaped, sizeof(reason_escaped));

    /* The relay fit's own rejection reason is reported verbatim alongside the
     * abort reason, for the same reason the RGA's is (see that handler): "not
     * a limit cycle" and "amplitude inside the hysteresis band" are different
     * findings about the kiln and the page must not flatten them. */
    char relay_reason_escaped[sizeof(st->relay.invalid_reason) * 2 + 1];
    json_escape(st->relay.invalid_reason, relay_reason_escaped, sizeof(relay_reason_escaped));

    /* proposed_gains is a zero-initialized struct whenever no tune has run
     * yet (state IDLE), so refusal/refusal_reason read AUTOTUNE_REFUSAL_OK /
     * "" in that case too -- exactly "empty string, not stale", since there
     * is no previous run's reason left lying around to leak. */
    char refusal_reason_escaped[sizeof(st->proposed_gains.refusal_reason) * 2 + 1];
    json_escape(st->proposed_gains.refusal_reason, refusal_reason_escaped, sizeof(refusal_reason_escaped));

    /* Diagnostic fit inputs/intermediates (2026-08-31): expose exactly what
     * the removed one-zone FOPDT fit was actually called with and what it actually
     * computed, so a captured run's K can be checked against the fit's own
     * inputs instead of re-derived by hand from the raw trace. Only
     * meaningful when model_valid; 0 otherwise, same convention as
     * k_gain_c_per_duty etc. above. step_ambient_c is reported alongside
     * baseline_c deliberately -- see autotune_engine_status_t::step_ambient_c
     * -- they are different quantities that have been conflated before. */
    int n = snprintf(json, cap,
        "{\"state\":\"%s\",\"method\":\"%s\",\"zone\":%u,\"elapsed_s\":%lu,\"sample_count\":%u,"
        "\"actual_c\":%.2f,\"actual_valid\":%s,\"duty\":%.3f,\"abort_reason\":\"%s\","
        "\"model_valid\":%s,\"model_settled\":%s,\"model_extrapolation_converged\":%s,"
        "\"model_tau_consistent\":%s,\"k_gain_c_per_duty\":%.3f,\"tau_s\":%.1f,\"dead_time_s\":%.1f,"
        "\"baseline_c\":%.2f,\"final_c\":%.2f,\"raw_rise_c\":%.2f,\"rise_inf_c\":%.2f,"
        "\"step_ambient_c\":%.2f,"
        "\"proposed_kp\":%.5f,\"proposed_ki\":%.5f,\"proposed_kd\":%.5f,\"rule\":\"%s\","
        "\"refusal\":\"%s\",\"refusal_reason\":\"%s\","
        "\"predicted_max_ramp_c_per_hr\":%.1f,"
        "\"relay_valid\":%s,\"relay_ku\":%.5f,\"relay_tu_s\":%.1f,\"relay_amplitude_c\":%.2f,"
        "\"relay_cycles_used\":%d,\"relay_reason\":\"%s\","
        "\"relay_model_ok\":%s,\"relay_model_needs_confirm\":%s,\"relay_model_max_start_c\":%.1f,\"relay_t0_c\":%.1f,"
        "\"external_write_reserved\":%s,\"external_write_reserved_zone\":%u,\"relay_model_note\":\"",
        autotune_state_name(st->state),
        st->method == AUTOTUNE_METHOD_RELAY ? "relay" : (st->method == AUTOTUNE_METHOD_ALLZONES ? "allzones" : "step"), st->zone_index,
        (unsigned long)st->elapsed_s, st->sample_count,
        (double)(st->actual_valid ? st->actual_c : 0.0f), st->actual_valid ? "true" : "false", (double)st->duty,
        reason_escaped, st->model.valid ? "true" : "false", st->model.settled ? "true" : "false",
        st->model.extrapolation_converged ? "true" : "false", st->model.tau_consistent_with_gain ? "true" : "false",
        (double)st->model.k_gain_c_per_duty,
        (double)st->model.tau_s, (double)st->model.dead_time_s,
        (double)st->model.baseline_c, (double)st->model.final_c, (double)st->model.raw_rise_c,
        (double)st->model.rise_inf_c, (double)st->step_ambient_c,
        (double)st->proposed_gains.kp,
        (double)st->proposed_gains.ki, (double)st->proposed_gains.kd,
        autotune_rule_name(st->proposed_gains.rule),
        autotune_refusal_name(st->proposed_gains.refusal), refusal_reason_escaped,
        (double)st->predicted_max_ramp_c_per_hr,
        st->relay.valid ? "true" : "false", (double)st->relay.ku, (double)st->relay.tu_s,
        (double)st->relay.amplitude_c, st->relay.cycles_used, relay_reason_escaped,
        st->relay_model_ok ? "true" : "false", st->relay_model_needs_confirm ? "true" : "false", (double)AUTOTUNE_RELAY_MODEL_MAX_START_C,
        (double)(isfinite(st->relay_t0_c) ? st->relay_t0_c : 0.0f),
        st->external_write_reserved ? "true" : "false", (unsigned)st->external_write_reserved_zone);
    /* The free-text note goes last and is escaped straight into the output (no second stack buffer); n is the
     * length the snprintf WOULD have written, so a truncated document is returned as-is (n >= cap). */
    if (n >= 0 && (size_t)n + 4 < cap) {
        json_escape(st->relay_model_note, json + n, cap - (size_t)n - 3);
        n += (int)strlen(json + n);
        json[n++] = '"';
        json[n++] = '}';
        json[n] = '\0';
    } else if (n >= 0) {
        /* The fixed part fit but left no room for the note and its closing "} -- report it as truncated so
         * the caller never sends a document that ends inside the note string. */
        return (int)cap;
    }
    return n;
}

/* ---- GET /api/firing_history body ----------------------------------------
 * PID_EXPANSION_PLAN.md Phase 7a-2/7a-3's historical (last-5-per-profile)
 * tracking-quality records, profile_executor_get_firing_history()
 * (profile_executor.h). Output is unbounded in TWO nested dimensions -- up
 * to PROFILE_EXECUTOR_FIRING_HISTORY_DEPTH records, each with up to
 * MAX31856_CHANNEL_COUNT zones -- so a future depth/channel-count increase
 * must degrade to a truncated-but-still-valid document instead of an
 * overflow, same discipline append_zone_status_json() already established
 * for the per-zone array. Unlike that function's "close whatever's open"
 * approach, this one commits a RECORD only as a whole (header + every active
 * zone + its own closing brackets) -- a record that doesn't fully fit is
 * dropped in its entirety rather than left half-written, so the offset
 * tracked here (`commit`) is always the end of the last COMPLETE record,
 * and the trailing "]}" appended at the end is guaranteed room via the
 * `reserve` bytes withheld from every snprintf cap during the loop (see
 * inline comment below). */
size_t dashboard_format_firing_history_json(char *json, size_t cap, uint8_t profile_id,
                                            const profile_firing_run_record_t *records,
                                            size_t record_count)
{
    if (cap == 0) {
        return 0;
    }
    /* Withheld from every snprintf cap while building record content, so
     * cap-o inside the loop never reports room this function has actually
     * reserved for the trailing "]}\0" -- guaranteeing that final close
     * (written against the REAL cap-o, not the reduced one) always has the
     * 3 bytes ("]}\0") it needs, however far content-building got. */
    const size_t reserve = (cap >= 3) ? 2 : 0;
    const size_t work_cap = cap - reserve;

    int n = snprintf(json, work_cap, "{\"profile_id\":%u,\"records\":[", profile_id);
    if (n < 0 || (size_t)n >= work_cap) {
        /* Header itself didn't fit (pathologically tiny cap, well below any
         * real handler's json_cap) -- nothing sensible to build. Degrade to
         * the smallest valid document that fits: "{}" if there's room for
         * it, else just NUL the buffer (an empty string, which the caller's
         * httpd_resp_send(..., 0) sends as a zero-length body -- not this
         * function's problem to invent a longer minimum). */
        if (cap >= 3) {
            json[0] = '{'; json[1] = '}'; json[2] = '\0';
            return 2;
        }
        json[0] = '\0';
        return 0;
    }
    size_t o = (size_t)n;
    size_t commit = o;
    bool wrote_any_record = false;

    for (size_t ri = 0; ri < record_count; ri++) {
        const profile_firing_run_record_t *rec = &records[ri];
        char name_escaped[sizeof(rec->profile_name) * 2 + 1];
        json_escape(rec->profile_name, name_escaped, sizeof(name_escaped));

        n = snprintf(json + o, work_cap - o,
            "%s{\"profile_name\":\"%s\",\"run_started_unix_s\":%lu,\"duration_s\":%lu,"
            "\"zone_mask\":%u,\"zones\":[",
            wrote_any_record ? "," : "", name_escaped, (unsigned long)rec->run_started_unix_s,
            (unsigned long)rec->duration_s, rec->zone_mask);
        if (n < 0 || (size_t)n >= work_cap - o) {
            break; /* this record's header alone doesn't fit -- stop, don't touch o */
        }
        size_t o_try = o + (size_t)n;
        bool zone_first = true;
        bool record_ok = true;
        for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
            const profile_firing_zone_record_t *zr = &rec->zones[zi];
            if (!zr->active) continue;
            const profile_exec_firing_stats_t *fs = &zr->stats;
            n = snprintf(json + o_try, work_cap - o_try,
                "%s{\"zone\":%u,\"kp\":%.5f,\"ki\":%.5f,\"kd\":%.5f,"
                "\"firing_stats\":{\"mean_error_c\":%.2f,\"max_overshoot_c\":%.2f,"
                "\"max_overshoot_elapsed_s\":%lu,\"max_overshoot_segment\":%u,"
                "\"max_undershoot_c\":%.2f,\"max_undershoot_elapsed_s\":%lu,"
                "\"max_undershoot_segment\":%u,\"iae_raw_c_s\":%.2f,\"iae_normalized\":%.4f,"
                "\"ramp_err_mean_c\":%.2f,\"ramp_err_max_c\":%.2f,\"dwell_err_mean_c\":%.2f,"
                "\"dwell_err_max_c\":%.2f,\"sample_count\":%lu,\"excluded_sample_count\":%lu,"
                "\"duration_s\":%lu}}",
                zone_first ? "" : ",", zi, (double)zr->kp, (double)zr->ki, (double)zr->kd,
                (double)fs->mean_error_c, (double)fs->max_overshoot_c,
                (unsigned long)fs->max_overshoot_elapsed_s, fs->max_overshoot_segment,
                (double)fs->max_undershoot_c, (unsigned long)fs->max_undershoot_elapsed_s,
                fs->max_undershoot_segment, (double)fs->iae_raw_c_s, (double)fs->iae_normalized,
                (double)fs->ramp_err_mean_c, (double)fs->ramp_err_max_c,
                (double)fs->dwell_err_mean_c, (double)fs->dwell_err_max_c,
                (unsigned long)fs->sample_count, (unsigned long)fs->excluded_sample_count,
                (unsigned long)fs->duration_s);
            if (n < 0 || (size_t)n >= work_cap - o_try) {
                record_ok = false;
                break;
            }
            o_try += (size_t)n;
            zone_first = false;
        }
        if (record_ok) {
            n = snprintf(json + o_try, work_cap - o_try, "]}"); /* close zones array + this record */
            if (n < 0 || (size_t)n >= work_cap - o_try) {
                record_ok = false;
            } else {
                o_try += (size_t)n;
            }
        }
        if (!record_ok) {
            /* This record didn't fit as a whole (header fit, but some zone
             * or the closing brackets didn't) -- discard the partial write
             * by NOT advancing o/commit past the last known-good state, and
             * stop; a later, shorter record wouldn't be newest-first any
             * more if skipped ahead to, so this stops rather than tries the
             * next one. */
            break;
        }
        o = o_try;
        commit = o;
        wrote_any_record = true;
    }

    o = commit;
    n = snprintf(json + o, cap - o, "]}");
    if (n > 0 && (size_t)n < cap - o) {
        o += (size_t)n;
    }
    return o;
}

uint32_t dashboard_etag_fnv1a32(const char *data, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)data[i];
        h *= 16777619u;
    }
    return h;
}

void dashboard_etag_format(uint32_t h, char *out)
{
    static const char hex[] = "0123456789abcdef";
    out[0] = '"';
    for (int i = 0; i < 8; i++) {
        out[1 + i] = hex[(h >> (28 - 4 * i)) & 0xFu];
    }
    out[9] = '"';
    out[10] = '\0';
}

bool dashboard_etag_matches(const char *if_none_match, const char *etag)
{
    if (if_none_match == NULL || etag == NULL || etag[0] == '\0') {
        return false;
    }
    size_t elen = strlen(etag);
    const char *p = if_none_match;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '\0') break;
        const char *start = p;
        while (*p && *p != ',') p++;
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        size_t n = (size_t)(end - start);
        if (n == 1 && start[0] == '*') return true;
        if (n >= 2 && start[0] == 'W' && start[1] == '/') { start += 2; n -= 2; }
        if (n == elen && memcmp(start, etag, n) == 0) return true;
    }
    return false;
}
