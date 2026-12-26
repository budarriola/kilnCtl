/* LCDIDLE (owner 2026-12-26: "the graph always shows the whole firing"): the home chart while the executor is not RUNNING or PAUSED -- DONE,
 * FAULTED, IDLE, and the relay phase of an all-zones autotune (executor IDLE, relays heating).
 *
 * It draws the whole-firing kiln log (profile_executor_kiln_log_*, kiln_temp_log.h) from its 0:00: the kiln average, the setpoint that was
 * commanded so far (the run's own series, a break where none was), the dot at now. The time axis is h:mm from 0:00 to now; the kiln curve keeps
 * following the cooling until the average is below 60 C, after which the finished firing simply stays (the log closes) until the next start
 * clears it. The scale is that of the whole firing (round steps, at least 100 F / 55 C). With no firing since the restart the log holds the
 * live kiln average since the restart, drawn the same way with the legend "Kiln". No plan-still-to-come line (nothing is running), no other
 * marks. The executor's old 5 h 20 min history ring is not read here. LVGL task only. */
#include "ui_page_home_internal.h"

#include <math.h>
#include <string.h>

#include "esp_attr.h"
#include "autotune_engine.h"
#include "profile_executor.h"
#include "unit_pref.h"

static EXT_RAM_BSS_ATTR float s_log_off_s[UI_PAGE_HOME_CHART_POINTS];
static EXT_RAM_BSS_ATTR float s_log_temp_c[UI_PAGE_HOME_CHART_POINTS];
static EXT_RAM_BSS_ATTR float s_log_set_c[UI_PAGE_HOME_CHART_POINTS];

/* The Y axis of the whole-firing graph, shared by the run view (ui_page_home_refresh.c) and this one so the scale does not jump when a run ends:
 * the round-step axis of the data range, widened by the axis already shown for THIS log epoch (epoch_s = the log's start). A new epoch (a new
 * firing or autotune) or a log with no firing drops the hold, so a firing never inherits the last one's scale. Writes the chart range and ticks. */
void ui_home_whole_axis_apply(float lo, float hi, unit_pref_t unit, bool firing, uint32_t epoch_s)
{
    if (!firing || !s_ui_home_axis_hold_have || s_ui_home_axis_hold_epoch_s != epoch_s) s_ui_home_axis_hold_have = false;
    s_ui_home_axis_hold_epoch_s = epoch_s;
    int32_t axis_lo, axis_hi;
    ui_page_home_whole_y_axis_range(lo, hi, ui_home_freezing_point_disp(unit),
                                    (unit == UNIT_PREF_FAHRENHEIT) ? UI_PAGE_HOME_IDLE_MIN_SPAN_F : UI_PAGE_HOME_IDLE_MIN_SPAN_C,
                                    s_ui_home_axis_hold_have, s_ui_home_axis_hold_lo, s_ui_home_axis_hold_hi, &axis_lo, &axis_hi);
    if (firing) {
        s_ui_home_axis_hold_have = true;
        s_ui_home_axis_hold_lo = axis_lo;
        s_ui_home_axis_hold_hi = axis_hi;
    }
    lv_chart_set_axis_range(s_ui_home_chart, LV_CHART_AXIS_PRIMARY_Y, axis_lo, axis_hi);
    ui_home_chart_set_y_ticks(axis_lo, axis_hi, unit);
}

/* The graph mode for this tick: RUNNING/PAUSED draw the run view, an idle executor under an all-zones autotune the relay-phase log view, everything
 * else (DONE, FAULTED, IDLE) the whole finished firing. The one read of the engine's all-zones flag besides the Stop offer; lock-free. */
ui_home_graph_mode_t ui_home_graph_mode_now(profile_exec_state_t state)
{
    return ui_page_home_graph_mode(state == PROFILE_EXEC_RUNNING || state == PROFILE_EXEC_PAUSED, autotune_engine_allzones_active_unlocked());
}

void ui_home_chart_draw_live(bool relay_phase)
{
    const unit_pref_t unit = unit_pref_get();
    const size_t n = UI_PAGE_HOME_CHART_POINTS;
    profile_kiln_log_view_t v;
    if (!profile_executor_kiln_log_view(&v)) {
        for (size_t i = 0; i < n; i++) {
            s_ui_home_chart_actual_pts[i] = LV_CHART_POINT_NONE;
            s_ui_home_chart_planned_pts[i] = LV_CHART_POINT_NONE;
        }
        ui_home_chart_hide_y_ticks(); /* the first entry is written within seconds of the restart */
        ui_home_chart_set_x_ticks(0.0f, false);
        ui_home_chart_set_legend(false, false, false, false);
        lv_obj_add_flag(s_ui_home_chart_now_dot, LV_OBJ_FLAG_HIDDEN);
        ui_home_chart_refresh_if_changed();
        return;
    }
    /* The axis end moves once per 30 s (not every second: each change redraws the whole chart). */
    float horizon_s = ui_page_home_horizon_round_s((float)v.end_off_s);
    if (horizon_s < 60.0f) horizon_s = 60.0f;
    for (size_t i = 0; i < n; i++) {
        s_log_off_s[i] = horizon_s * (float)i / (float)(n - 1);
    }
    (void)profile_executor_kiln_log_sample(s_log_off_s, n, s_log_temp_c, s_log_set_c);

    /* The newest bucket is the live kiln average (the same zones as the curve, at most 30 s old), not the log's slot value, which can be one
     * interval old (4 min at 48 h); the buckets after it are empty. A closed log (a cooled firing) keeps its last entry. */
    size_t now_idx = n;
    if (!v.closed) {
        now_idx = ui_page_home_now_bucket_index(horizon_s, (float)v.end_off_s, n);
        const float live_c = profile_executor_kiln_log_live_c();
        for (size_t i = now_idx + 1u; i < n; i++) {
            s_log_temp_c[i] = NAN;
            s_log_set_c[i] = NAN;
        }
        if (isfinite(live_c)) s_log_temp_c[now_idx] = live_c;
    }

    bool have_range = false;
    float lo = 0.0f, hi = 0.0f;
    size_t last_valid = n;
    size_t temp_points = 0, set_points = 0;
    for (size_t i = 0; i < n; i++) {
        float tdisp = unit_pref_convert(s_log_temp_c[i], unit, UNIT_PREF_KIND_ABSOLUTE);
        float sdisp = unit_pref_convert(s_log_set_c[i], unit, UNIT_PREF_KIND_ABSOLUTE);
        s_ui_home_chart_actual_pts[i] = isnan(tdisp) ? LV_CHART_POINT_NONE : (int32_t)lroundf(tdisp); /* a gap in the log is a break */
        const bool plan_here = v.firing && !isnan(sdisp) && !ui_page_home_plan_dash_gap(i, n); /* dashed, as the legend shows it and as the run view draws it */
        s_ui_home_chart_planned_pts[i] = plan_here ? (int32_t)lroundf(sdisp) : LV_CHART_POINT_NONE;
        if (!isnan(tdisp)) {
            temp_points++;
            last_valid = i;
            if (!have_range) { lo = hi = tdisp; have_range = true; } else { if (tdisp < lo) lo = tdisp; if (tdisp > hi) hi = tdisp; }
        }
        if (v.firing && !isnan(sdisp)) {
            set_points++;
            if (!have_range) { lo = hi = sdisp; have_range = true; } else { if (sdisp < lo) lo = sdisp; if (sdisp > hi) hi = sdisp; }
        }
    }

    if (have_range) {
        ui_home_whole_axis_apply(lo, hi, unit, v.firing, v.start_s);
    } else {
        ui_home_chart_hide_y_ticks();
    }
    ui_home_chart_set_x_ticks(horizon_s, true); /* 0:00 .. now, h:mm */
    ui_home_chart_set_legend_name(!v.firing);   /* "Kiln" while there is no firing since the restart */
    /* A cooled firing is the picture that stays until the next start, and its curve ends at the bottom right: the legend goes to the top right. */
    ui_home_chart_set_legend(true, temp_points >= 2, set_points >= 2, v.closed && !relay_phase);

    if (last_valid != n) { /* the dot at now (the last entry once the log has closed), as during a run */
        lv_point_t dot_pos;
        lv_chart_get_point_pos_by_id(s_ui_home_chart, s_ui_home_chart_actual_series, (uint32_t)last_valid, &dot_pos);
        lv_obj_set_pos(s_ui_home_chart_now_dot, dot_pos.x - 3, dot_pos.y - 3);
        lv_obj_remove_flag(s_ui_home_chart_now_dot, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui_home_chart_now_dot, LV_OBJ_FLAG_HIDDEN);
    }
    ui_home_chart_refresh_if_changed();
}
