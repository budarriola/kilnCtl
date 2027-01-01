#include "ui_page_home_graph.h"
#include "profile_history_search.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "cooling_text.h"

void ui_page_home_format_mmss(uint32_t seconds, char *out, size_t out_cap)
{
    if (seconds >= 3600u) {
        ui_page_home_format_hm_words(seconds, out, out_cap); /* LCDFIX 3: never "581:00" */
        return;
    }
    uint32_t m = seconds / 60u;
    uint32_t s = seconds % 60u;
    snprintf(out, out_cap, "%lu:%02lu", (unsigned long)m, (unsigned long)s);
}

void ui_page_home_x_ticks(float horizon_s, float out_ticks[4])
{
    if (horizon_s < 0.0f) {
        horizon_s = 0.0f;
    }
    out_ticks[0] = 0.0f;
    out_ticks[1] = horizon_s / 3.0f;
    out_ticks[2] = horizon_s * 2.0f / 3.0f;
    out_ticks[3] = horizon_s;
}

float ui_page_home_plan_peak_c(const profile_plan_point_t *pts, size_t n)
{
    if (n == 0) {
        return NAN;
    }
    float peak = pts[0].c;
    for (size_t i = 1; i < n; i++) {
        if (pts[i].c > peak) {
            peak = pts[i].c;
        }
    }
    return peak;
}

size_t ui_page_home_now_bucket_index(float horizon_s, float elapsed_s, size_t point_count)
{
    if (point_count < 2 || horizon_s <= 0.0f) {
        return 0;
    }
    if (elapsed_s < 0.0f) {
        elapsed_s = 0.0f;
    }
    if (elapsed_s > horizon_s) {
        elapsed_s = horizon_s;
    }
    /* Inverse of refresh_cb()'s t_i = i * horizon_s / (point_count-1). */
    float f = elapsed_s * (float)(point_count - 1) / horizon_s;
    long idx = lroundf(f);
    if (idx < 0) {
        idx = 0;
    }
    if ((size_t)idx > point_count - 1) {
        idx = (long)(point_count - 1);
    }
    return (size_t)idx;
}

bool ui_page_home_build_x_label(float horizon_s, bool has_span, char *out, size_t out_cap)
{
    if (!has_span) {
        return false;
    }
    float ticks[4];
    ui_page_home_x_ticks(horizon_s, ticks);
    char t1_buf[16], t2_buf[16], t3_buf[16];
    ui_page_home_format_plan_time((uint32_t)lroundf(ticks[1]), t1_buf, sizeof(t1_buf)); /* LCDFIX 3: an hour or more is "9 h 41 min", never "581:00" */
    ui_page_home_format_plan_time((uint32_t)lroundf(ticks[2]), t2_buf, sizeof(t2_buf));
    ui_page_home_format_plan_time((uint32_t)lroundf(ticks[3]), t3_buf, sizeof(t3_buf));
    snprintf(out, out_cap, "0:00|%s|%s|%s", t1_buf, t2_buf, t3_buf);
    return true;
}

void ui_page_home_y_axis_range(float lo, float hi, float floor_disp, int32_t *out_axis_lo, int32_t *out_axis_hi)
{
    /* 2026-09-28 owner request: never show less than
     * UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP degrees of vertical span. Widen the
     * raw data range symmetrically around its own midpoint FIRST, before the
     * usual 10% pad/degenerate-guard/freezing-floor logic below runs on top
     * of it -- see header comment. data_lo keeps the REAL data minimum for
     * the freezing-floor decision below: testing the widened lo instead
     * would stop flooring any above-freezing trace within 2.5 degrees of
     * the floor (e.g. flat 1 C data widened to -1.5..3.5). */
    const float data_lo = lo;
    if (hi - lo < UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP) {
        float mid = (lo + hi) * 0.5f;
        lo = mid - UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP * 0.5f;
        hi = mid + UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP * 0.5f;
    }

    float range = hi - lo;
    if (range < 1.0f) {
        range = 1.0f; /* degenerate/all-same-value guard -- see header comment */
    }
    float pad_c = range * 0.1f;
    int32_t axis_lo = (int32_t)lroundf(lo - pad_c);
    int32_t axis_hi = (int32_t)lroundf(hi + pad_c);

    int32_t floor_i = (int32_t)lroundf(floor_disp);
    if (axis_lo < floor_i && data_lo >= floor_i) {
        axis_lo = floor_i;
    }
    /* Second-stage guard: the float-side `range < 1.0f` floor above keeps
     * pad_c from being zero, but does NOT guarantee axis_lo/axis_hi round to
     * DIFFERENT integers -- e.g. lo=hi=45, range floored to 1.0, pad_c=0.1,
     * so lo-pad_c=44.9 and hi+pad_c=45.1 both round (lroundf) to the SAME
     * integer 45. Caught by this repo's negative-test discipline: a first
     * pass here had only the float guard and still failed the degenerate
     * lo==hi==45 test in test_ui_page_home_graph.c. Same integer-level
     * "axis_hi <= axis_lo -> axis_lo + 1" bump this file's caller already
     * uses for the 0..peak axis case (ui_page_home.c's state_active
     * branch). */
    if (axis_hi <= axis_lo) {
        axis_hi = axis_lo + 1;
    }
    /* Final integer-level floor: the freezing-floor clamp just above only
     * ever RAISES axis_lo, which can narrow the span back under
     * UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP even though the pre-clamp float math
     * already widened it to that span (e.g. a near-freezing flat reading
     * whose widened low edge dips just below the floor and gets clamped back
     * up). Re-widen upward -- never re-lower axis_lo, which would undo the
     * floor clamp this guard runs after -- so the 5-degree minimum holds on
     * the actual returned integers in every case, not just the common one. */
    if (axis_hi - axis_lo < (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP) {
        axis_hi = axis_lo + (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP;
    }
    *out_axis_lo = axis_lo;
    *out_axis_hi = axis_hi;
}

void ui_page_home_legend_visibility(bool has_span, bool has_actual_multi, bool has_planned,
                                     bool *out_show_actual, bool *out_show_plan)
{
    *out_show_actual = has_span && has_actual_multi;
    *out_show_plan = has_span && has_planned;
}

bool ui_page_home_axis_ratchet_should_reset(bool active, bool prev_active, uint32_t elapsed_s,
                                             uint32_t prev_elapsed_s)
{
    if (!active) {
        return false;
    }
    if (!prev_active) {
        return true; /* ordinary IDLE -> active start */
    }
    /* Both ticks active: total_elapsed_s is set to 0 exactly once, at
     * profile_executor_run(), and never decreases again until the next run
     * -- see this function's header comment in ui_page_home_graph.h. A drop
     * between two active ticks means a new run started in between, whether
     * or not an IDLE tick was ever observed. */
    return elapsed_s < prev_elapsed_s;
}

static int32_t quantize_floor_i32(int32_t v, int32_t step)
{
    int32_t r = v % step;
    if (r < 0) {
        r += step;
    }
    return v - r;
}

static int32_t quantize_ceil_i32(int32_t v, int32_t step)
{
    int32_t f = quantize_floor_i32(v, step);
    return (f == v) ? v : f + step;
}

void ui_page_home_active_y_axis_range(float lo, float hi, float floor_disp, bool have_held,
                                       int32_t held_lo, int32_t held_hi, int32_t *out_axis_lo,
                                       int32_t *out_axis_hi)
{
    int32_t raw_lo, raw_hi;
    ui_page_home_y_axis_range(lo, hi, floor_disp, &raw_lo, &raw_hi);

    /* Quantize outward to a round UI_PAGE_HOME_AXIS_QUANT_STEP_DISP-unit
     * step -- see this function's header comment in ui_page_home_graph.h for
     * why: a raw padded range recomputed every ~1s tick from a live trace
     * drifts by fractions of a degree as new samples land, which after
     * lroundf() flips the displayed integer bound back and forth on
     * consecutive refreshes. Flooring the low bound and ceiling the high
     * bound (never the reverse -- that would shrink the visible span below
     * the real data) means a tick that does not cross a step boundary always
     * quantizes to the exact same pair of integers as the tick before it. */
    /* No `q_hi <= q_lo` guard here (a prior version of this function had
     * one): ui_page_home_y_axis_range() above already guarantees raw_hi >
     * raw_lo (its own callers-facing contract, enforced by its own
     * axis_hi<=axis_lo bump). floor_i32(raw_lo) <= raw_lo < raw_hi <=
     * ceil_i32(raw_hi) therefore holds transitively with the middle
     * inequality strict, so floor_i32(raw_lo) < ceil_i32(raw_hi) always --
     * q_hi > q_lo is unreachable to violate and a defensive bump here would
     * be untested, unreachable dead code (this repo's negative-test rule:
     * every guard must be provable to fire, or it does not belong). See
     * test_ui_page_home_graph.c's "quantize never collapses" case, which
     * sweeps lo/hi pairs spanning every possible quantize-boundary alignment
     * and asserts q_hi > q_lo holds without this guard's help. */
    int32_t q_lo = quantize_floor_i32(raw_lo, UI_PAGE_HOME_AXIS_QUANT_STEP_DISP);
    int32_t q_hi = quantize_ceil_i32(raw_hi, UI_PAGE_HOME_AXIS_QUANT_STEP_DISP);

    /* Only-widen ratchet: once a bound has been shown this run, it never
     * moves back inward. Combined with quantization above this is what keeps
     * the axis from visibly breathing in and out while a firing is under
     * way -- the range can grow (a real overshoot, or the plan curve simply
     * having more of itself revealed) but a momentary dip in the accumulated
     * lo/hi (e.g. the actual trace briefly reads a hair cooler than a prior
     * sample) can never yank the axis back in. have_held is false only on
     * the first tick of a run (the caller resets its held state exactly
     * once, at the state_active false->true transition) -- see
     * ui_page_home.c's own call site comment for that reset. */
    if (have_held) {
        if (q_lo > held_lo) {
            q_lo = held_lo;
        }
        if (q_hi < held_hi) {
            q_hi = held_hi;
        }
    }

    *out_axis_lo = q_lo;
    *out_axis_hi = q_hi;
}

uint32_t ui_page_home_lag_notice_tick(bool ramp_lock_held, uint32_t prev_consecutive_ticks)
{
    if (!ramp_lock_held) {
        return 0u;
    }
    if (prev_consecutive_ticks >= UINT32_MAX) {
        return UINT32_MAX; /* saturate, never wrap */
    }
    return prev_consecutive_ticks + 1u;
}

bool ui_page_home_lag_notice_should_show(uint32_t consecutive_ticks)
{
    return consecutive_ticks >= UI_PAGE_HOME_LAG_NOTICE_DEBOUNCE_TICKS;
}

bool ui_page_home_lag_notice_active(bool have_rich_zone_data, bool any_zone_sustained,
                                     uint32_t debounced_ticks)
{
    if (have_rich_zone_data) {
        return any_zone_sustained;
    }
    return ui_page_home_lag_notice_should_show(debounced_ticks);
}

size_t ui_page_home_lagging_zone_indices(uint8_t mask, uint8_t max_zones, uint8_t *out_indices,
                                          size_t out_cap)
{
    size_t n = 0;
    for (uint8_t zi = 0; zi < max_zones && zi < 8u; zi++) {
        if (!(mask & (1u << zi))) {
            continue;
        }
        if (n >= out_cap) {
            break;
        }
        out_indices[n++] = zi;
    }
    return n;
}

float ui_page_home_active_horizon_s(float plan_horizon_s, float elapsed_s)
{
    float h = 1.0f;
    if (plan_horizon_s > h) {
        h = plan_horizon_s;
    }
    if (elapsed_s > h) {
        h = elapsed_s;
    }
    if (!(h <= UI_PAGE_HOME_GRAPH_MAX_HORIZON_S)) {
        h = UI_PAGE_HOME_GRAPH_MAX_HORIZON_S;
    }
    return h;
}

size_t ui_page_home_pause_reason_text(const char *reason, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (reason == NULL || reason[0] == '\0') {
        return 0;
    }
    if (strcmp(reason, "pico_reboot_undecided") == 0) {
        snprintf(out, out_cap, "Heat withheld: safety processor rebooted, cause unknown");
    } else if (strcmp(reason, "pico_fatal_reboot") == 0) {
        snprintf(out, out_cap, "Paused: safety processor rebooted after a fatal fault");
    } else if (strcmp(reason, "pico_fatal_before_esp_boot") == 0) {
        snprintf(out, out_cap, "Paused: safety processor reset after a fatal fault before this restart");
    } else if (strcmp(reason, "pico_repeated_reboot") == 0) {
        snprintf(out, out_cap, "Paused: safety processor rebooted twice within 15 min");
    } else if (strcmp(reason, "pico_lost_trip_latched") == 0) {
        snprintf(out, out_cap, "Paused: safety trip was lost across a restart; clear it and resume");
    } else if (strcmp(reason, "heat_grant_unconfirmed") == 0) {
        snprintf(out, out_cap, "Paused: heat grant not confirmed by safety processor");
    } else {
        snprintf(out, out_cap, "Paused: %.40s", reason);
    }
    return strlen(out);
}

bool ui_page_home_release_reason_is_early_end(uint8_t reason)
{
    return reason >= 4u && reason <= 13u;
}

size_t ui_page_home_lead_end_text(uint8_t reason, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    if (reason == 8u) snprintf(out, out_cap, "Enough heat work in one zone. Heat is off");
    else if (reason == 9u) snprintf(out, out_cap, "Kiln too slow to finish in a day. Heat off");
    else if (reason == 11u) snprintf(out, out_cap, "Hold cut short. Check element, relay, thermocouple"); /* GLAZEHOLD-G1 WZR_GLAZE_END */
    else if (reason == 12u) snprintf(out, out_cap, "Stopped at the longest-firing limit. Heat is off"); /* TIMELIMIT WZR_LIMIT_END (48 chars) */
    else if (reason == 13u) snprintf(out, out_cap, "Cooling cut short at the firing limit. Heat is off"); /* TIMELIMIT WZR_LIMIT_COOL_END (50 chars) */
    else if (reason == 2u) snprintf(out, out_cap, "Every zone had the cone's heat work. Heat is off"); /* HOLDCAP: only used when the end names no zone short (the caller checks the mask) */
    else out[0] = '\0';
    return strlen(out);
}

size_t ui_page_home_heatwork_end_text(char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    snprintf(out, out_cap, "Cone heat work reached, peak not. Heat is off");
    return strlen(out);
}

size_t ui_page_home_no_current_text(const char *zone_name, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    snprintf(out, out_cap, "%.8s: no current. Breaker off, check element", (zone_name != NULL && zone_name[0] != '\0') ? zone_name : "Zone");
    return strlen(out);
}

size_t ui_page_home_weld_text(const char *zone_name, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    snprintf(out, out_cap, "%.8s: relay stuck on. Breaker off, replace relay", (zone_name != NULL && zone_name[0] != '\0') ? zone_name : "Zone");
    return strlen(out);
}

ui_home_notice_t ui_page_home_notice_pick(bool trip_strip_shown, bool safety_silent, bool standing_diverged, bool pause_text, bool finish_short_text, bool setup_text)
{
    if (trip_strip_shown) return UI_HOME_NOTICE_HIDDEN_BY_TRIP;
    if (safety_silent) return UI_HOME_NOTICE_SAFETY_SILENT;
    if (standing_diverged) return UI_HOME_NOTICE_DIVERGED;
    if (pause_text) return UI_HOME_NOTICE_PAUSE;
    if (finish_short_text) return UI_HOME_NOTICE_FINISH_SHORT;
    if (setup_text) return UI_HOME_NOTICE_SETUP;
    return UI_HOME_NOTICE_LAG;
}

size_t ui_page_home_safety_silent_text(bool cooling, int hot_disp, const char *unit_suffix, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    if (cooling) {
        /* both facts, 49 characters at most ("Safety processor not answering. Cooling, 1262 F"); the long form would not fit with them */
        snprintf(out, out_cap, "Safety processor not answering. Cooling, %d %s", hot_disp, unit_suffix ? unit_suffix : "C");
    } else {
        snprintf(out, out_cap, "Safety processor not answering. Check its connection");
    }
    return strlen(out);
}

size_t ui_page_home_setup_text(const char *ip, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    /* WIZ-B L14: with an address the line names it (at most 54 characters: the strip holds 55). */
    if (ip != NULL && ip[0] != '\0' && strlen(ip) <= 15u) {
        snprintf(out, out_cap, "Setup not finished. Go to http://%s/setup", ip);
    } else {
        snprintf(out, out_cap, "Setup not finished, Start is refused. Use the web page");
    }
    return strlen(out);
}

bool ui_page_home_safety_silent_visible(bool unknown_now, uint8_t *tick_count)
{
    if (tick_count == NULL) {
        return unknown_now;
    }
    if (!unknown_now) {
        *tick_count = 0u;
        return false;
    }
    if (*tick_count < UI_PAGE_HOME_SAFETY_SILENT_TICKS) {
        (*tick_count)++;
    }
    return *tick_count >= UI_PAGE_HOME_SAFETY_SILENT_TICKS;
}

size_t ui_page_home_pause_resume_refusal_text(bool resume, char *inout, size_t cap)
{
    if (inout == NULL || cap == 0) {
        return 0;
    }
    if (inout[0] == '\0') {
        snprintf(inout, cap, resume ? "The run changed. Nothing was resumed." : "The run changed. Nothing was paused.");
    }
    return strlen(inout);
}

bool ui_page_home_legend_use_top(bool prefer_top, bool hit_bottom, bool hit_top)
{
    if (prefer_top) return !(hit_top && !hit_bottom);
    return hit_bottom && !hit_top;
}

bool ui_page_home_tc_noise_show(uint16_t tick)
{
    return (tick % 20u) < 6u; /* about 6 s in every 20 s at the 1 Hz refresh: a latched notice must not hide the progress block for the whole firing */
}

bool ui_page_home_tc_noise_visible(bool bar_running, uint16_t tick)
{
    return !bar_running || ui_page_home_tc_noise_show(tick); /* with no progress block (IDLE: after Stop, the autotune relay phase) the line stays: alternating with nothing would resize the chart every few seconds */
}

/* The zone names (15 characters each, "Zone n" for an unnamed one) of a notice mask, comma separated, and how many zones: shared by the TCNOISE and the SENSOR-SILENT lines. */
static size_t notice_zone_list(uint8_t zone_mask, const char *const *names, size_t name_count, char *list, size_t list_cap)
{
    size_t n = 0, len = 0;
    list[0] = '\0';
    for (size_t zi = 0; zi < 8 && zi < sizeof(zone_mask) * 8u; zi++) {
        if ((zone_mask & (1u << zi)) == 0u) {
            continue;
        }
        char piece[24];
        if (names != NULL && zi < name_count && names[zi] != NULL && names[zi][0] != '\0') {
            snprintf(piece, sizeof(piece), "%s%.15s", len ? ", " : "", names[zi]);
        } else {
            snprintf(piece, sizeof(piece), "%sZone %u", len ? ", " : "", (unsigned)zi + 1u);
        }
        const size_t pl = strlen(piece);
        if (len + pl < list_cap) {
            memcpy(list + len, piece, pl + 1u);
            len += pl;
        }
        n++;
    }
    return n;
}

size_t ui_page_home_tc_noise_text(uint8_t zone_mask, const char *const *names, size_t name_count, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    char list[64]; /* three 15-character names and their separators */
    const size_t n = notice_zone_list(zone_mask, names, name_count, list, sizeof(list));
    if (n == 0) {
        return 0;
    }
    if (n == 1) {
        snprintf(out, out_cap, "%s thermocouple jumps when its heater switches", list);
    } else {
        snprintf(out, out_cap, "%s: thermocouples jump with their heaters", list);
    }
    return strlen(out);
}

size_t ui_page_home_ct_silent_text(uint8_t zone_mask, const char *const *names, size_t name_count, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    char list[64];
    const size_t n = notice_zone_list(zone_mask, names, name_count, list, sizeof(list));
    if (n == 0) {
        return 0;
    }
    if (n == 1) {
        snprintf(out, out_cap, "%s: no current sensor reading, see web page", list);
    } else {
        snprintf(out, out_cap, "No current sensor reading: %s", list);
    }
    return strlen(out);
}

size_t ui_page_home_target_miss_text(uint8_t zone_mask, const char *const *names, size_t name_count, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    char list[64];
    if (notice_zone_list(zone_mask, names, name_count, list, sizeof(list)) == 0) {
        return 0;
    }
    snprintf(out, out_cap, "Target not reached: %.34s. See web page", list);
    return strlen(out);
}

size_t ui_page_home_finish_short_text(bool state_done, bool finish_short, bool early_end, bool all_zones, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (!state_done || !finish_short) {
        return 0;
    }
    snprintf(out, out_cap, early_end ? (all_zones ? "Finished short, heat off. Check all elements+thermocouples" : "Finished short, heat off. Check elements + thermocouples") : "Target not reached, see web page");
    return strlen(out);
}

size_t ui_page_home_tclost_end_text(bool boot, uint8_t lost_mask, const char *const *names, size_t name_count, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    char list[32];
    size_t n = 0, len = 0;
    list[0] = '\0';
    for (size_t zi = 0; zi < 8; zi++) {
        if ((lost_mask & (1u << zi)) == 0u) {
            continue;
        }
        char piece[16];
        if (names != NULL && zi < name_count && names[zi] != NULL && names[zi][0] != '\0') {
            snprintf(piece, sizeof(piece), "%s%.8s", n ? ", " : "", names[zi]);
        } else {
            snprintf(piece, sizeof(piece), "%sZone %u", n ? ", " : "", (unsigned)zi + 1u);
        }
        const size_t pl = strlen(piece);
        if (len + pl < sizeof(list)) {
            memcpy(list + len, piece, pl + 1u);
            len += pl;
        }
        n++;
    }
    /* Live at most 53 characters for two zones with 8-letter names (the strip's safe length is 55), after a reboot 56 (the line speaks of the last firing, no "heat off"). More than two zones, or none: the plain line. */
    if (n == 0u || n > 2u) {
        snprintf(out, out_cap, "%s", boot ? "Last firing short, thermocouples lost. See web page" : "Finished short, thermocouples lost. See web page");
    } else {
        snprintf(out, out_cap, "%s %s thermocouple%s lost", boot ? "Last firing short:" : "Finished short,", list, n == 1u ? "" : "s");
    }
    return strlen(out);
}

size_t ui_page_home_stall_end_text(bool boot, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    /* ONEZONE-G1 M5: a one-zone kiln that stopped getting hotter at full power ends as finished short, and the cause can be an element, the relay or a thermocouple. Live line 55 chars, after a reboot 56 (no "heat off" there). */
    snprintf(out, out_cap, "%s", boot ? "Last firing stalled. Check elements, relay, thermocouple" : "Not getting hotter. Check elements, relay, thermocouple");
    return strlen(out);
}

size_t ui_page_home_autotune_end_line(ui_page_home_end_latch_t *latch, bool exec_idle, bool firing_running, bool az_active, const char *reason, char *out, size_t out_cap)
{
    if (out != NULL && out_cap > 0) {
        out[0] = '\0';
    }
    if (latch == NULL) {
        return 0;
    }
    if (az_active) {
        latch->hidden = false; /* a new autotune: its end shows */
    } else if (firing_running) {
        latch->hidden = true; /* a firing started after the autotune ended: that end is history */
    }
    if (latch->hidden || !exec_idle) {
        return 0;
    }
    return ui_page_home_autotune_end_text(reason, out, out_cap);
}

size_t ui_page_home_autotune_end_text(const char *reason, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (reason == NULL || reason[0] == '\0') {
        return 0;
    }
    snprintf(out, out_cap, "Autotune ended: %s", reason);
    return strlen(out);
}

size_t ui_page_home_finish_short_boot_text(uint8_t reason, uint8_t mask, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    /* Own words, not the live line's: "Last firing", and no "heat is off" (a relay may be on again by now). At most 458 px in the strip's font. */
    const char *t;
    switch (reason) {
    case 2u: t = mask == 0u ? "Last firing: every zone had the cone's heat work" : "Last firing: target not reached, see web page"; break; /* HOLDCAP: a lead-cap end that names no zone short */
    case 0u: case 1u: case 3u: t = "Last firing: target not reached, see web page"; break;
    case 4u: t = "Last firing ended early. Check elements + thermocouples"; break;
    case 5u: return ui_page_home_stall_end_text(true, out, out_cap);  /* ONEZONE-G1 M5: the one-zone guard 1 end */
    case 6u:
        if ((mask & (uint8_t)(mask - 1u)) != 0u) { t = "Last firing ended early. Check all elements+thermocouples"; break; }
        return ui_page_home_stall_end_text(true, out, out_cap);
    case 7u: t = "Last firing: cone heat work reached, peak not"; break;                 /* not "check elements" */
    case 8u: t = "Last firing ended early: enough heat work in one zone"; break;        /* LEADBACK WZR_OVERFIRE_END */
    case 9u: t = "Last firing ended early: kiln too slow for one day"; break;           /* LEADBACK WZR_SLOW_END */
    case 10u: return ui_page_home_tclost_end_text(true, mask, NULL, 0, out, out_cap);          /* TCTWO-ALONE: the caller with zone names uses ui_page_home_tclost_end_text itself */
    case 11u: t = "Last firing: hold cut. Check element, relay, thermocouple"; break;    /* GLAZEHOLD-G1 WZR_GLAZE_END (57 chars) */
    case 12u: t = "Last firing: stopped at the longest-firing limit"; break;             /* TIMELIMIT WZR_LIMIT_END (49 chars) */
    case 13u: t = "Last firing: cooling cut short at the firing limit"; break;          /* TIMELIMIT WZR_LIMIT_COOL_END (50 chars) */
    default: t = "Last firing ended early, see web page"; break;                        /* a reason this build does not know (a newer build stored it) */
    }
    snprintf(out, out_cap, "%s", t);
    return strlen(out);
}

bool ui_page_home_lowlevel_gap(float fit_c, float peak_c)
{
    return isfinite(fit_c) && isfinite(peak_c) && fit_c > -200.0f && (peak_c - fit_c) > UI_PAGE_HOME_LOWLEVEL_GAP_C;
}

size_t ui_page_home_lowlevel_text(int fit_disp, int peak_disp, const char *unit_suffix, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    snprintf(out, out_cap, "Heating settings were measured at %d %s, far below this firing's peak of %d %s. It may end early. Run autotune at a higher cone.", fit_disp,
             unit_suffix ? unit_suffix : "C", peak_disp, unit_suffix ? unit_suffix : "C");
    return strlen(out);
}

size_t ui_page_home_fault_text(unsigned guard, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    snprintf(out, out_cap, "%sSee web page.", cooling_text_fault_words(guard));
    return strlen(out);
}

uint32_t ui_page_home_chart_signature(const int32_t *actual, const int32_t *planned, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        uint32_t a = actual ? (uint32_t)actual[i] : 0u;
        uint32_t p = planned ? (uint32_t)planned[i] : 0u;
        for (int b = 0; b < 4; b++) {
            h = (h ^ ((a >> (8 * b)) & 0xFFu)) * 16777619u;
        }
        for (int b = 0; b < 4; b++) {
            h = (h ^ ((p >> (8 * b)) & 0xFFu)) * 16777619u;
        }
    }
    return h;
}

void ui_page_home_format_hmm(uint32_t seconds, char *out, size_t out_cap)
{
    uint32_t mins = (seconds + 30u) / 60u;
    snprintf(out, out_cap, "%lu:%02lu", (unsigned long)(mins / 60u), (unsigned long)(mins % 60u));
}

void ui_page_home_format_hm_words(uint32_t seconds, char *out, size_t out_cap)
{
    /* LCDFIX 7: the LCD has ONE duration text, cooling_text_duration() (the cooling banner's): "40 s", "7 min 30 s", "45 min", "9 h 41 min", "5 h", above 24 h whole hours.
     * This name stays for the callers; only a zero length (a 0 min dwell) keeps its old "0 min". */
    if (seconds == 0u) {
        snprintf(out, out_cap, "0 min");
        return;
    }
    (void)cooling_text_duration(seconds, out, out_cap);
}

void ui_page_home_format_lag_span(float seconds, char *out, size_t out_cap)
{
    if (!(seconds >= 60.0f)) {
        snprintf(out, out_cap, "%lu s", (unsigned long)lroundf(seconds > 0.0f ? seconds : 0.0f));
    } else {
        ui_page_home_format_hm_words((uint32_t)lroundf(seconds), out, out_cap);
    }
}

size_t ui_page_home_finish_clock_text(const struct tm *now, const struct tm *fin, int64_t remaining_s, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (now == NULL || fin == NULL || remaining_s < 0) {
        return 0;
    }
    cooling_text_clock_t c;
    cooling_text_make_clock(now, fin, remaining_s > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)remaining_s, &c);
    return cooling_text_clock(&c, out, out_cap);
}

void ui_page_home_format_plan_time(uint32_t seconds, char *out, size_t out_cap)
{
    if (seconds < 3600u) {
        ui_page_home_format_mmss(seconds, out, out_cap);
    } else {
        ui_page_home_format_hm_words(seconds, out, out_cap);
    }
}

size_t ui_page_home_limit_start_text(int64_t planned_s, uint8_t limit_h, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (planned_s <= (int64_t)limit_h * 3600 || planned_s > (int64_t)UINT32_MAX) {
        return 0; /* unknown (negative), inside the limit, or no real figure */
    }
    /* Hours and minutes also above 24 h (the shared duration text drops the minutes there): "36 h" beside a 36 h limit would make no sense. */
    unsigned long m = (unsigned long)((planned_s + 59) / 60);
    char p[24];
    if (m % 60u) {
        snprintf(p, sizeof(p), "%lu h %lu min", m / 60u, m % 60u);
    } else {
        snprintf(p, sizeof(p), "%lu h", m / 60u);
    }
    snprintf(out, out_cap, "Planned time %s. The kiln stops at the %u h limit; change it on the web page.", p, (unsigned)limit_h);
    return strlen(out);
}

size_t ui_page_home_progress_text_ex(uint32_t elapsed_s, int64_t remaining_s, const char *finish_clock, bool may_end_sooner, char *out, size_t out_cap)
{
    return ui_page_home_progress_text_about(elapsed_s, remaining_s, finish_clock, may_end_sooner, false, out, out_cap);
}

/* G4SAG-R2: the same line; about = the remaining time is counted from the kiln's measured climb while the firing is put off, so the page says "about" and the LCD says it too (dashboard_json.c deferred_about) */
size_t ui_page_home_progress_text_about(uint32_t elapsed_s, int64_t remaining_s, const char *finish_clock, bool may_end_sooner, bool about, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    char e[24];
    ui_page_home_format_hm_words(elapsed_s, e, sizeof(e));
    int n;
    if (remaining_s < 0) {
        n = snprintf(out, out_cap, "%s elapsed", e);
    } else {
        char r[32];
        ui_page_home_format_hm_words((uint32_t)remaining_s, r, sizeof(r));
        if (about) { /* the figure is a measured guess: "about 8 h 08 min left, done 1:36 AM" (the clock then needs no "about" of its own) */
            if (finish_clock != NULL && finish_clock[0] != '\0') n = snprintf(out, out_cap, "%s elapsed, about %s left, done %s", e, r, finish_clock);
            else n = snprintf(out, out_cap, "%s elapsed, about %s left", e, r);
        } else
        if (finish_clock != NULL && finish_clock[0] != '\0') {
            n = may_end_sooner ? snprintf(out, out_cap, isalpha((unsigned char)finish_clock[0]) ? "%s elapsed, %s left, %s or sooner" : "%s elapsed, %s left, %s, maybe sooner", e, r, finish_clock) : snprintf(out, out_cap, isalpha((unsigned char)finish_clock[0]) ? "%s elapsed, %s left, done %s" : "%s elapsed, %s left, done about %s", e, r, finish_clock); /* a day-named finish drops "about": the line must stay on one 464 px row */
        } else {
            n = snprintf(out, out_cap, may_end_sooner ? "%s elapsed, %s left, maybe less" : "%s elapsed, %s left", e, r);
        }
    }
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n < out_cap ? (size_t)n : out_cap - 1u;
}

float ui_page_home_kiln_mean(const float *vals, uint8_t mask, size_t nz)
{
    return profile_history_mean_valid(vals, mask, nz);
}

float ui_page_home_actual_bucket(size_t i, size_t now_idx, float recorded_avg_c, float live_avg_c)
{
    if (i > now_idx) {
        return NAN;
    }
    if (i == now_idx && isfinite(live_avg_c)) {
        return live_avg_c;
    }
    return recorded_avg_c;
}

bool ui_page_home_plan_dash_gap(size_t i, size_t now_idx)
{
    return (i % 5u) == 2u && i != now_idx;
}

float ui_page_home_plan_joined(size_t i, size_t now_idx, float t_i, float now_s, float past_c, float fallback_c,
                               float now_setpoint_c, const profile_plan_point_t *rest, size_t rest_n)
{
    if (i < now_idx) {
        return isfinite(past_c) ? past_c : fallback_c;
    }
    if (i == now_idx) {
        return now_setpoint_c;
    }
    if (rest == NULL || rest_n == 0) {
        return NAN;
    }
    float dt = t_i - now_s;
    if (dt < 0.0f) {
        dt = 0.0f;
    }
    if (dt > rest[rest_n - 1].t + 0.5f) {
        return NAN;
    }
    for (size_t k = 1; k < rest_n; k++) {
        if (dt <= rest[k].t) {
            float t0 = rest[k - 1].t, t1 = rest[k].t;
            if (t1 <= t0) {
                return rest[k].c;
            }
            return rest[k - 1].c + (dt - t0) / (t1 - t0) * (rest[k].c - rest[k - 1].c);
        }
    }
    return rest[rest_n - 1].c;
}

/* ---- LCDIDLE ---- */

ui_home_graph_mode_t ui_page_home_graph_mode(bool run_live, bool relay_phase_active)
{
    if (run_live) return UI_HOME_GRAPH_RUN;
    return relay_phase_active ? UI_HOME_GRAPH_RELAY : UI_HOME_GRAPH_AFTER;
}

/* The round step sizes of the whole-firing axis, in the displayed unit. */
static const int32_t k_axis_steps[] = { 1, 2, 5, 10, 15, 20, 25, 40, 50, 75, 100, 150, 200, 250, 300, 400, 500, 1000 };

void ui_page_home_idle_y_axis_range(float lo, float hi, float floor_disp, float min_span_disp, int32_t *out_axis_lo, int32_t *out_axis_hi)
{
    if (!isfinite(lo) || !isfinite(hi) || hi < lo) {
        lo = hi = isfinite(lo) ? lo : 0.0f;
    }
    const size_t nsteps = sizeof(k_axis_steps) / sizeof(k_axis_steps[0]);
    const float span = hi - lo;
    const float need = (span > min_span_disp ? span : min_span_disp);
    const int32_t floor_i = (int32_t)lroundf(floor_disp);
    int32_t alo = 0, ahi = 0;
    size_t si = 0;
    while (si + 1 < nsteps && (float)k_axis_steps[si] * 5.0f < need) si++;
    for (; si < nsteps; si++) {
        const int32_t st = k_axis_steps[si];
        const float mid = (lo + hi) * 0.5f;
        alo = (int32_t)floorf((mid - 2.5f * (float)st) / (float)st) * st;
        if ((float)alo > lo) alo -= st;
        ahi = alo + 5 * st;
        if ((float)ahi < hi) {
            alo += st; /* the data sits in the top step: try one step higher */
            ahi = alo + 5 * st;
        }
        if ((float)alo <= lo && (float)ahi >= hi) break;
    }
    if (si >= nsteps) { /* cannot happen for a sane span; keep the last candidate covering the data */
        alo = (int32_t)floorf(lo);
        ahi = (int32_t)ceilf(hi) + 1;
    }
    /* The freezing floor (32 F, 0 C): data that is itself above it never draws an axis below it, and the axis then starts at ZERO, a round
     * number in both units (a 32 F start gave the labels 32, 532, 1032 ...). The step is re-chosen for the zero start, so the data still fits. */
    if (alo < floor_i && lo >= (float)floor_i && floor_i >= 0) {
        for (size_t k = 0; k < nsteps; k++) {
            alo = 0;
            ahi = 5 * k_axis_steps[k];
            if ((float)ahi >= hi && (float)ahi >= need) break;
        }
    }
    *out_axis_lo = alo;
    *out_axis_hi = ahi;
}

float ui_page_home_horizon_round_s(float span_s)
{
    if (!(span_s > 0.0f)) return 30.0f;
    return ceilf(span_s / 30.0f) * 30.0f;
}

void ui_page_home_whole_y_axis_range(float lo, float hi, float floor_disp, float min_span_disp, bool have_held, int32_t held_lo, int32_t held_hi,
                                     int32_t *out_axis_lo, int32_t *out_axis_hi)
{
    /* The data range is widened by the axis already shown for this firing, so the new axis always contains the old one: it only ever grows
     * (a real overshoot, more of the plan revealed), never breathes, and does not jump when the run ends and the view changes. */
    if (have_held) {
        if (isfinite(lo) && (float)held_lo < lo) lo = (float)held_lo;
        if (isfinite(hi) && (float)held_hi > hi) hi = (float)held_hi;
    }
    ui_page_home_idle_y_axis_range(lo, hi, floor_disp, min_span_disp, out_axis_lo, out_axis_hi);
}
