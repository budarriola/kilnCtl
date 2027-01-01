#include "telemetry_format.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Replaces any byte that would break this format's whitespace-delimited
 * key=value parsing (space/tab, '=', '"') with '_', in place, so a free-text
 * field (only abort_reason today) can be embedded without quoting rules a
 * simple split(" ") parser would otherwise need to understand. Truncates at
 * cap-1 and always NUL-terminates; a unit marker byte (unit_text.h) is
 * dropped, telemetry is plain Celsius. Same convention as json_escape()
 * (dashboard_json.c) for the equivalent problem in JSON. */
static void telemetry_sanitize_token(const char *in, char *out, size_t cap)
{
    if (cap == 0) {
        return;
    }
    size_t o = 0;
    for (size_t i = 0; in != NULL && in[i] != '\0' && o < cap - 1; i++) {
        char c = in[i];
        if (c == '\x01' || c == '\x02') {
            continue;
        }
        if (c == ' ' || c == '\t' || c == '=' || c == '"' || c == '\n' || c == '\r') {
            c = '_';
        }
        out[o++] = c;
    }
    out[o] = '\0';
}

/* Worst case at MAX31856_CHANNEL_COUNT==5 all-active zones: header (~70B at
 * 4-digit elapsed_s/target_c) + 5 zones (5 * ~62B = 310B) = ~380B, bigger
 * than UART_LOG_TEXT_MAX (uart_log_bridge.c, currently 252B). In practice a
 * run targets at most the zones in profile_t.zone_mask, and this codebase's
 * boards run 1-3, so this is flagged here rather than solved: a rare 5-
 * zone-active firing's telemetry line truncates SAFELY (snprintf into a
 * fixed buffer just stops appending, never overflows) rather than losing
 * zones outright or corrupting memory. A future change that needs every
 * zone unconditionally at max channel count should split this into one
 * line per zone instead of trying to widen the single-line budget, which a
 * single queue entry cannot exceed regardless of scratch buffer size. */
int telemetry_format_firing(const profile_exec_status_t *st, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    if (st == NULL) {
        out[0] = '\0';
        return 0;
    }

    size_t o;
    int n = snprintf(out, cap, "KTEL%u FIRE t=%lu st=%u pid=%u seg=%u dwell=%u tgt=%.2f",
                      TELEMETRY_LOG_SCHEMA_VERSION, (unsigned long)st->total_elapsed_s, st->state,
                      st->profile_id, st->segment_index, st->dwelling ? 1u : 0u, (double)st->target_c);
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    o = ((size_t)n < cap) ? (size_t)n : cap - 1;
    int total = n;

    for (uint8_t zi = 0; zi < MAX31856_CHANNEL_COUNT; zi++) {
        const profile_exec_zone_status_t *z = &st->zones[zi];
        if (!z->active) {
            continue;
        }
        float actual = z->actual_valid ? z->actual_c : 0.0f;
        float err = z->actual_valid ? (actual - st->target_c) : 0.0f;
        n = snprintf(cap > o ? out + o : NULL, cap > o ? cap - o : 0,
                     " z%u_c=%.2f z%u_v=%u z%u_e=%.2f z%u_d=%.3f z%u_fm=%u z%u_fi=%u",
                     zi, (double)actual, zi, z->actual_valid ? 1u : 0u, zi, (double)err, zi,
                     (double)z->duty, zi, z->ff_hold_used_matrix ? 1u : 0u, zi,
                     z->ff_hold_infeasible ? 1u : 0u);
        if (n < 0) {
            break;
        }
        total += n;
        o = (cap > o && (size_t)n < cap - o) ? o + (size_t)n : cap - (cap > 0 ? 1 : 0);
    }

    return total;
}

int telemetry_format_autotune(const autotune_engine_status_t *st, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    if (st == NULL) {
        out[0] = '\0';
        return 0;
    }

    size_t o;
    int n = snprintf(out, cap, "KTEL%u TUNE t=%lu st=%u meth=%u zone=%u n=%u c=%.2f v=%u duty=%.3f",
                      TELEMETRY_LOG_SCHEMA_VERSION, (unsigned long)st->elapsed_s, st->state, st->method,
                      st->zone_index, (unsigned)st->sample_count, (double)st->actual_c,
                      st->actual_valid ? 1u : 0u, (double)st->duty);
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    o = ((size_t)n < cap) ? (size_t)n : cap - 1;
    int total = n;

    if (st->state == AUTOTUNE_ENGINE_DONE) {
        if (st->method == AUTOTUNE_METHOD_STEP && st->model.valid) {
            n = snprintf(cap > o ? out + o : NULL, cap > o ? cap - o : 0,
                         " k=%.4f tau=%.1f l=%.1f base=%.2f final=%.2f rise=%.2f riseinf=%.2f amb=%.2f "
                         "settled=%u tauok=%u conv=%u kp=%.4f ki=%.4f kd=%.4f rule=%u ref=%u",
                         (double)st->model.k_gain_c_per_duty, (double)st->model.tau_s,
                         (double)st->model.dead_time_s, (double)st->model.baseline_c,
                         (double)st->model.final_c, (double)st->model.raw_rise_c,
                         (double)st->model.rise_inf_c, (double)st->step_ambient_c,
                         st->model.settled ? 1u : 0u, st->model.tau_consistent_with_gain ? 1u : 0u,
                         st->model.extrapolation_converged ? 1u : 0u, (double)st->proposed_gains.kp,
                         (double)st->proposed_gains.ki, (double)st->proposed_gains.kd,
                         st->proposed_gains.rule, st->proposed_gains.refusal);
        } else if (st->method == AUTOTUNE_METHOD_RELAY && st->relay.valid) {
            n = snprintf(cap > o ? out + o : NULL, cap > o ? cap - o : 0,
                         " ku=%.4f tu=%.1f amp=%.2f cyc=%d kp=%.4f ki=%.4f kd=%.4f rule=%u ref=%u",
                         (double)st->relay.ku, (double)st->relay.tu_s, (double)st->relay.amplitude_c,
                         st->relay.cycles_used, (double)st->proposed_gains.kp,
                         (double)st->proposed_gains.ki, (double)st->proposed_gains.kd,
                         st->proposed_gains.rule, st->proposed_gains.refusal);
        } else {
            n = 0;
        }
        if (n < 0) {
            n = 0;
        }
        total += n;
        o = (cap > o && (size_t)n < cap - o) ? o + (size_t)n : cap - (cap > 0 ? 1 : 0);
    } else if (st->state == AUTOTUNE_ENGINE_ABORTED) {
        char reason[64];
        telemetry_sanitize_token(st->abort_reason, reason, sizeof(reason));
        n = snprintf(cap > o ? out + o : NULL, cap > o ? cap - o : 0, " reason=%s", reason);
        if (n < 0) {
            n = 0;
        }
        total += n;
        o = (cap > o && (size_t)n < cap - o) ? o + (size_t)n : cap - (cap > 0 ? 1 : 0);
    }

    return total;
}

uint8_t telemetry_ramp_lag_encode_rate_byte(float rate_c_per_hr)
{
    long v = lroundf(rate_c_per_hr);
    if (v > 126) v = 126;
    if (v < -126) v = -126;
    return (uint8_t)(v + 128);
}

int telemetry_ramp_lag_event_for_transition(bool prev_sustained, bool cur_sustained, float actual_c,
                                            float cur_commanded_rate, float cur_achieved_rate,
                                            float prev_held_s, float prev_commanded_rate,
                                            float prev_achieved_rate, int32_t *out_arg,
                                            uint8_t out_note[EVENT_LOG_NOTE_LEN])
{
    if (prev_sustained == cur_sustained) {
        return -1;
    }
    memset(out_note, 0, EVENT_LOG_NOTE_LEN);
    if (cur_sustained) {
        /* Rising edge -- this tick's own fields are the live, meaningful
         * ones (profile_exec_zone_status_t only fills them in while
         * ramp_lag_sustained is true). */
        out_note[0] = telemetry_ramp_lag_encode_rate_byte(cur_commanded_rate);
        out_note[1] = telemetry_ramp_lag_encode_rate_byte(cur_achieved_rate);
        *out_arg = (int32_t)lroundf(actual_c * 100.0f);
        return EVENT_CODE_FIRING_RAMP_LAG_STARTED;
    }
    /* Falling edge -- this tick's fields already read 0 (reset the same
     * tick ramp_lag_sustained cleared, see profile_executor_ramp_assist.c's
     * ramp_assist_zone_lag_tick()), so report what the CALLER remembered
     * from the last tick sustained was still true. */
    out_note[0] = telemetry_ramp_lag_encode_rate_byte(prev_commanded_rate);
    out_note[1] = telemetry_ramp_lag_encode_rate_byte(prev_achieved_rate);
    *out_arg = (int32_t)lroundf(prev_held_s);
    return EVENT_CODE_FIRING_RAMP_LAG_CLEARED;
}

/* E3h: an executor autotune run (profile_id 0xFF = PROFILE_EXEC_AT_PROFILE_ID) is not a firing: no STARTED/DONE/PAUSED/
 * RESUMED events. FAULTED is still logged, it is the only persistent record of a guard trip and its fault_guard. */
bool telemetry_firing_event_allowed(int firing_code, uint8_t profile_id)
{
    if (profile_id != 0xFFu) return true;
    return firing_code == EVENT_CODE_FIRING_FAULTED;
}

size_t telemetry_format_g4_follow_note(char *out, size_t cap, int zone1, int follow1)
{
    if (out == NULL || cap == 0) return 0;
    if (zone1 < 1 || zone1 > 99) zone1 = 0;
    int n;
    if (follow1 >= 1 && follow1 <= 99) n = snprintf(out, cap, "g4 stall z%d>z%d", zone1, follow1);
    else n = snprintf(out, cap, "g4 stall z%d", zone1);
    if (n < 0) { out[0] = '\0'; return 0; }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}

void telemetry_tc_ride_reset(telemetry_tc_ride_t *st)
{
    if (st != NULL) memset(st, 0, sizeof(*st));
}

int telemetry_tc_ride_step(telemetry_tc_ride_t *st, bool riding, uint32_t now_s, uint32_t *out_dur_s)
{
    if (st == NULL) return TELEMETRY_TC_RIDE_NONE;
    if (riding && !st->riding) {
        st->riding = true;
        st->start_s = now_s;
        st->logged = !st->ever_logged || now_s < st->last_logged_s || (now_s - st->last_logged_s) >= TELEMETRY_TC_RIDE_MIN_GAP_S;
        if (st->logged) {
            st->ever_logged = true;
            st->last_logged_s = now_s;
            return TELEMETRY_TC_RIDE_LOST;
        }
    } else if (!riding && st->riding) {
        const bool was = st->logged;
        st->riding = false;
        st->logged = false;
        if (was) {
            if (out_dur_s != NULL) *out_dur_s = now_s >= st->start_s ? now_s - st->start_s : 0u;
            return TELEMETRY_TC_RIDE_BACK;
        }
    }
    return TELEMETRY_TC_RIDE_NONE;
}

size_t telemetry_format_tc_ride_note(char *out, size_t cap, int zone1, int32_t dur_s)
{
    if (out == NULL || cap == 0) return 0;
    if (zone1 < 1 || zone1 > 99) zone1 = 0;
    int n;
    if (dur_s < 0) n = snprintf(out, cap, "tc lost z%d", zone1);
    else if (dur_s < 60) n = snprintf(out, cap, "tc back z%d %lds", zone1, (long)dur_s);
    else if (dur_s < 3600) n = snprintf(out, cap, "tc back z%d %ldm", zone1, (long)(dur_s / 60));
    else n = snprintf(out, cap, "tc back z%d %ldh%ldm", zone1, (long)(dur_s / 3600), (long)((dur_s % 3600) / 60));
    if (n < 0) { out[0] = '\0'; return 0; }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}

bool telemetry_leadback_event_due(bool *prev, bool deferred, bool running)
{
    if (prev == NULL) return false;
    const bool due = deferred && !*prev && running;
    *prev = deferred;
    return due;
}

size_t telemetry_format_drift_end_note(char *out, size_t cap, const char *existing, int zone1)
{
    if (out == NULL || cap == 0) return 0;
    char g4[24];
    int gn = snprintf(g4, sizeof(g4), "g4 short z%d", zone1);
    if (gn < 0 || (size_t)gn >= sizeof(g4)) gn = (int)(sizeof(g4) - 1u);
    char ex[EVENT_LOG_NOTE_LEN]; /* a copy: `existing` may be `out` itself */
    ex[0] = '\0';
    if (existing != NULL) { strncpy(ex, existing, sizeof(ex) - 1u); ex[sizeof(ex) - 1u] = '\0'; }
    const size_t el = strlen(ex);
    int n;
    if (el > 0u && el + 1u + (size_t)gn < cap) n = snprintf(out, cap, "%s %s", ex, g4);
    else n = snprintf(out, cap, "%s", g4);
    if (n < 0) { out[0] = '\0'; return 0; }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}

size_t telemetry_format_end_note(char *out, size_t cap, const char *existing, const char *tag, int zone1)
{
    if (out == NULL || cap == 0) return 0;
    char ex[EVENT_LOG_NOTE_LEN]; /* a copy: `existing` may be `out` itself */
    ex[0] = '\0';
    if (existing != NULL) { strncpy(ex, existing, sizeof(ex) - 1u); ex[sizeof(ex) - 1u] = '\0'; }
    char note[24];
    int nn = snprintf(note, sizeof(note), "%s z%d", tag, zone1);
    if (nn < 0 || (size_t)nn >= sizeof(note)) nn = (int)(sizeof(note) - 1u);
    const size_t el = strlen(ex);
    int n;
    if (el > 0u && el + 1u + (size_t)nn < cap) n = snprintf(out, cap, "%s %s", ex, note);
    else n = snprintf(out, cap, "%s", note);
    if (n < 0) { out[0] = '\0'; return 0; }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}

size_t telemetry_format_limit_end_note(char *out, size_t cap, unsigned limit_h, bool cooling)
{
    if (out == NULL || cap == 0) return 0;
    const int n = snprintf(out, cap, cooling ? "limit %uh cool" : "limit %uh", limit_h > 999u ? 999u : limit_h);
    if (n < 0) { out[0] = '\0'; return 0; }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}

size_t telemetry_format_plateau_end_note(char *out, size_t cap, const char *existing, int zone1) { return telemetry_format_end_note(out, cap, existing, "plateau", zone1); }

size_t telemetry_format_heatwork_end_note(char *out, size_t cap, const char *existing, int zone1) { return telemetry_format_end_note(out, cap, existing, "hwend", zone1); }

/* onezone1a: the guard 1 J7 end's note. An existing note (dwc=) is kept: the full "g1 short zN" when both fit, else the compact "g1s zN" appended, else the g1 note alone. */
size_t telemetry_format_j7_end_note(char *out, size_t cap, const char *existing, int zone1)
{
    if (out == NULL || cap == 0) return 0;
    char ex[EVENT_LOG_NOTE_LEN]; /* a copy: `existing` may be `out` itself */
    ex[0] = '\0';
    if (existing != NULL) { strncpy(ex, existing, sizeof(ex) - 1u); ex[sizeof(ex) - 1u] = '\0'; }
    const size_t el = strlen(ex);
    char full[24], cmp[24];
    int fn = snprintf(full, sizeof(full), "g1 short z%d", zone1);
    int cn = snprintf(cmp, sizeof(cmp), "g1s z%d", zone1);
    if (fn < 0 || (size_t)fn >= sizeof(full)) fn = (int)(sizeof(full) - 1u);
    if (cn < 0 || (size_t)cn >= sizeof(cmp)) cn = (int)(sizeof(cmp) - 1u);
    int n;
    if (el > 0u && el + 1u + (size_t)fn < cap) n = snprintf(out, cap, "%s %s", ex, full);
    else if (el > 0u && el + 1u + (size_t)cn < cap) n = snprintf(out, cap, "%s %s", ex, cmp);
    else n = snprintf(out, cap, "%s", full);
    if (n < 0) { out[0] = '\0'; return 0; }
    return ((size_t)n < cap) ? (size_t)n : cap - 1u;
}
