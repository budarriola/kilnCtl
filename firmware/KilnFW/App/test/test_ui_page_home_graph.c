// Host tests for ui_page_home_graph.c -- the pure geometry/formatting seam
// factored out of ui_page_home.c's refresh_cb() so the LCD profile chart's
// match to main_page.html's web chart (M:SS x-axis ticks, 0..peak y-axis,
// current-position bucket index) can be checked without LVGL/esp_log stubs.
#include "test_common.h"
#include "../drivers/ui/ui_page_home_graph.h"
#include "../drivers/control/profile_plan_remaining.h"
#include "../drivers/control/kiln_temp_log.h"
#include "../drivers/control/cooling_text.h"

#include <math.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "font14_text_px.h"

/* TEST_CHECK_NEAR passes on a NaN (every comparison with NaN is false); these new checks must see a finite value. */
#define CHECK_FIN_NEAR(x, want, tol, msg) TEST_CHECK(isfinite((x)) && fabsf((x) - (want)) <= (tol), msg)

void run_test_ui_page_home_graph(void)
{
    TEST_SECTION("ui_page_home_graph: format_mmss");
    {
        char buf[16];
        ui_page_home_format_mmss(0, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "0:00") == 0, "0s -> 0:00");

        ui_page_home_format_mmss(59, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "0:59") == 0, "59s -> 0:59");

        ui_page_home_format_mmss(60, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "1:00") == 0, "60s -> 1:00");

        // Screenshot's own tick values (owner-supplied reference): total
        // elapsed MINUTES, never rolled over to hours -- 125:59 is 125
        // minutes 59 seconds, not 2:05:59.
        ui_page_home_format_mmss(125u * 60u + 59u, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "2 h 6 min") == 0, "LCDFIX 3: 125m59s -> 2 h 6 min, never 125:59");

        ui_page_home_format_mmss(377u * 60u + 57u, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "6 h 18 min") == 0, "LCDFIX 3: 377m57s -> 6 h 18 min");
        ui_page_home_format_mmss(581u * 60u, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "9 h 41 min") == 0, "LCDFIX 3: the plan time 581:00 reads 9 h 41 min");
        ui_page_home_format_mmss(3599u, buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "59:59") == 0, "under an hour stays m:ss");
    }

    TEST_SECTION("ui_page_home_graph: x_ticks");
    {
        float t[4];
        ui_page_home_x_ticks(0.0f, t);
        TEST_CHECK_NEAR(t[0], 0.0f, 0.001f, "horizon 0: tick0");
        TEST_CHECK_NEAR(t[3], 0.0f, 0.001f, "horizon 0: tick3");

        ui_page_home_x_ticks(300.0f, t);
        TEST_CHECK_NEAR(t[0], 0.0f, 0.001f, "horizon 300: tick0 == 0");
        TEST_CHECK_NEAR(t[1], 100.0f, 0.001f, "horizon 300: tick1 == h/3");
        TEST_CHECK_NEAR(t[2], 200.0f, 0.001f, "horizon 300: tick2 == 2h/3");
        TEST_CHECK_NEAR(t[3], 300.0f, 0.001f, "horizon 300: tick3 == h");

        // Negative horizon (should never happen post-guard, but the function
        // must not hand back negative tick times) clamps to all-zero.
        ui_page_home_x_ticks(-5.0f, t);
        TEST_CHECK_NEAR(t[3], 0.0f, 0.001f, "negative horizon clamps to 0");
    }

    TEST_SECTION("ui_page_home_graph: plan_peak_c");
    {
        TEST_CHECK(isnan(ui_page_home_plan_peak_c(NULL, 0)), "empty list -> NAN");

        profile_plan_point_t pts[4] = {
            {0.0f, 20.0f},
            {600.0f, 1170.0f}, // the screenshot's own peak value
            {1200.0f, 1170.0f},
            {1800.0f, 400.0f}, // controlled cool-down below peak
        };
        float peak = ui_page_home_plan_peak_c(pts, 4);
        TEST_CHECK_NEAR(peak, 1170.0f, 0.001f, "peak is the max c, not the last point");

        profile_plan_point_t single[1] = {{0.0f, 55.5f}};
        TEST_CHECK_NEAR(ui_page_home_plan_peak_c(single, 1), 55.5f, 0.001f, "single point is its own peak");
    }

    TEST_SECTION("ui_page_home_graph: now_bucket_index");
    {
        // 10 buckets over a 900s horizon (matches this page's own
        // UI_PAGE_HOME_CHART_POINTS-style bucket math, t_i = i*h/(n-1)).
        TEST_CHECK(ui_page_home_now_bucket_index(900.0f, 0.0f, 10) == 0, "elapsed 0 -> bucket 0");
        TEST_CHECK(ui_page_home_now_bucket_index(900.0f, 900.0f, 10) == 9, "elapsed == horizon -> last bucket");
        TEST_CHECK(ui_page_home_now_bucket_index(900.0f, 450.0f, 10) == 4 ||
                       ui_page_home_now_bucket_index(900.0f, 450.0f, 10) == 5,
                   "elapsed == half horizon -> a middle bucket");
        // Overrun (elapsed past the plotted horizon, e.g. a stale read)
        // clamps to the last bucket rather than extrapolating past it.
        TEST_CHECK(ui_page_home_now_bucket_index(900.0f, 5000.0f, 10) == 9, "overrun elapsed clamps to last bucket");
        // Degenerate inputs return the single safe index instead of
        // dividing by zero.
        TEST_CHECK(ui_page_home_now_bucket_index(0.0f, 10.0f, 10) == 0, "zero horizon -> 0");
        TEST_CHECK(ui_page_home_now_bucket_index(900.0f, 10.0f, 1) == 0, "point_count<2 -> 0");
        TEST_CHECK(ui_page_home_now_bucket_index(900.0f, 10.0f, 0) == 0, "point_count==0 -> 0");
    }

    TEST_SECTION("ui_page_home_graph: build_x_label");
    {
        char buf[64];

        // has_span == false (idle, no history / a plan that came back empty):
        // no label written, buffer left untouched, function reports "no
        // label" -- this is the case that must stay hidden on the LCD.
        memset(buf, 0x7A, sizeof(buf));
        bool wrote = ui_page_home_build_x_label(300.0f, false, buf, sizeof(buf));
        TEST_CHECK(!wrote, "has_span=false -> no label produced");
        TEST_CHECK(buf[0] == (char)0x7A, "has_span=false -> out buffer untouched");

        // has_span == true, matches the running-profile case (0..horizon_s,
        // four M:SS ticks) -- same numbers ui_page_home_x_ticks() itself
        // returns for horizon 300.
        wrote = ui_page_home_build_x_label(300.0f, true, buf, sizeof(buf));
        TEST_CHECK(wrote, "has_span=true -> label produced");
        TEST_CHECK(strcmp(buf, "0:00|1:40|3:20|5:00") == 0, "horizon 300 -> 0:00|1:40|3:20|5:00");

        // has_span == true also covers idle-with-history: same shape, driven
        // by whatever the caller's own (different) horizon_s span is --
        // proves the function does not special-case a "running" value.
        wrote = ui_page_home_build_x_label(90.0f, true, buf, sizeof(buf));
        TEST_CHECK(wrote, "history span -> label produced");
        TEST_CHECK(strcmp(buf, "0:00|0:30|1:00|1:30") == 0, "horizon 90 -> 0:00|0:30|1:00|1:30");

        // A too-small out buffer must never overflow -- snprintf-backed
        // truncation, same discipline as ui_page_home_format_mmss().
        char tiny[6];
        wrote = ui_page_home_build_x_label(300.0f, true, tiny, sizeof(tiny));
        TEST_CHECK(wrote, "truncated buffer still reports a label was produced");
        TEST_CHECK(strlen(tiny) == sizeof(tiny) - 1, "truncated buffer is NUL-terminated within its capacity");
    }

    TEST_SECTION("ui_page_home_graph: x_ticks/format_mmss over real-run horizons");
    {
        // Tonight's 3-zone firing: ~27 minutes total. Ticks must land at
        // 0, 9:00, 18:00, 27:00 and each format cleanly as mm:ss (no hour
        // rollover -- see ui_page_home_format_mmss()'s own header comment).
        float t[4];
        float horizon_27min = 27.0f * 60.0f;
        ui_page_home_x_ticks(horizon_27min, t);
        TEST_CHECK_NEAR(t[1], 9.0f * 60.0f, 0.01f, "27min horizon: tick1 == 9:00");
        TEST_CHECK_NEAR(t[2], 18.0f * 60.0f, 0.01f, "27min horizon: tick2 == 18:00");
        TEST_CHECK_NEAR(t[3], 27.0f * 60.0f, 0.01f, "27min horizon: tick3 == 27:00");
        char buf[16];
        ui_page_home_format_mmss((uint32_t)t[3], buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "27:00") == 0, "27min horizon: full-span tick formats as 27:00");

        // Autotune's worst-case 4-hour budget: ticks at 0, 80:00, 160:00,
        // 240:00 -- large enough that a naive hh:mm choice would need to
        // differ from the 27-minute case's mm:ss, which is exactly why this
        // page's ticks stay unit-of-minutes (M:SS) at every horizon rather
        // than switching formats and forcing the label-width/tick-count
        // logic to handle two shapes.
        float horizon_4h = 4.0f * 3600.0f;
        ui_page_home_x_ticks(horizon_4h, t);
        TEST_CHECK_NEAR(t[3], 240.0f * 60.0f, 0.01f, "4h horizon: full span == 240 minutes");
        ui_page_home_format_mmss((uint32_t)t[3], buf, sizeof(buf));
        TEST_CHECK(strcmp(buf, "4 h") == 0, "LCDFIX 3: 4h horizon: full-span tick is 4 h, never 240:00");
    }

    TEST_SECTION("ui_page_home_graph: y_axis_range");
    {
        int32_t lo, hi;

        // Tonight's firing spans ~36-63 C -- a real, few-tens-of-degrees
        // range. 10% pad on each side, freezing floor (0 C) does not apply
        // (36 C is well above it).
        ui_page_home_y_axis_range(36.0f, 63.0f, 0.0f, &lo, &hi);
        TEST_CHECK(lo < 36 && hi > 63, "36-63C range: padded on both sides");
        TEST_CHECK_NEAR((float)lo, 36.0f - (63.0f - 36.0f) * 0.1f, 1.0f, "36-63C range: ~10% pad on the low side");
        TEST_CHECK_NEAR((float)hi, 63.0f + (63.0f - 36.0f) * 0.1f, 1.0f, "36-63C range: ~10% pad on the high side");

        // A span of a few degrees (e.g. an idle bench sitting at 31-33C) --
        // still must pad sensibly and never collapse lo==hi.
        ui_page_home_y_axis_range(31.0f, 33.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi > lo, "small few-degree range: axis_hi > axis_lo");
        TEST_CHECK(lo <= 31 && hi >= 33, "small few-degree range: still spans the real data");

        // Degenerate all-same-value span (lo == hi) -- e.g. exactly one
        // sample recorded so far, or a stuck sensor. THE load-bearing
        // assertion: axis_hi must come back strictly greater than axis_lo,
        // or lv_chart_set_axis_range()'s zero-height axis divides by zero
        // one call downstream (see ui_page_home_y_axis_range()'s own header
        // comment in ui_page_home_graph.h for exactly where). Verified this
        // is not vacuous by removing the `if (range < 1.0f) range = 1.0f;`
        // guard in ui_page_home_graph.c and re-running: with the guard
        // removed, this exact call returns axis_lo == axis_hi == 45 and this
        // assertion fails -- restored afterward.
        ui_page_home_y_axis_range(45.0f, 45.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi > lo, "degenerate all-same-value span (lo==hi==45): axis_hi > axis_lo, guard held");

        // Freezing floor: a real sub-zero low must NOT be clamped up (the
        // excursion has to stay visible), but padding that merely DIPS below
        // freezing on an otherwise-above-freezing range must be raised to
        // the floor.
        ui_page_home_y_axis_range(-5.0f, 10.0f, 0.0f, &lo, &hi);
        TEST_CHECK(lo < 0, "genuine sub-zero low (-5C): axis_lo stays unclamped below freezing");

        ui_page_home_y_axis_range(1.0f, 5.0f, 0.0f, &lo, &hi);
        TEST_CHECK(lo >= 0, "above-freezing data whose padding alone dips below 0: axis_lo floored at freezing");
    }

    TEST_SECTION("ui_page_home_graph: y_axis_range minimum 5-degree span (owner request 2026-09-28)");
    {
        int32_t lo, hi;

        // Flat data (lo == hi): the degenerate guard already keeps hi > lo,
        // but the owner's new rule is stronger -- the returned span must be
        // at least UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP (5), not just "more than
        // zero". 20C flat reading, well clear of the freezing floor.
        ui_page_home_y_axis_range(20.0f, 20.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP,
                   "flat data (20==20): span >= 5");
        TEST_CHECK(lo <= 20 && hi >= 20, "flat data (20==20): still covers the real reading");

        // A 1C range (e.g. 30-31C) -- under the 5-degree minimum, must be
        // widened, symmetrically, around the data's own midpoint (30.5).
        ui_page_home_y_axis_range(30.0f, 31.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP, "1C range (30-31): span >= 5");
        TEST_CHECK(lo <= 30 && hi >= 31, "1C range (30-31): still covers the real data");
        // Roughly symmetric around the 30.5 midpoint: the extra width added
        // below 30 and above 31 should be nearly equal (within the 10% pad's
        // own asymmetry budget), not all piled onto one side.
        float below = 30.0f - (float)lo, above = (float)hi - 31.0f;
        TEST_CHECK(fabsf(below - above) <= 1.0f, "1C range (30-31): widened roughly symmetrically");

        // A range already >= 5C must be left alone by this rule (still gets
        // the ordinary 10% pad, same as the pre-existing "36-63C" case
        // above) -- no extra widening beyond what padding already does.
        ui_page_home_y_axis_range(40.0f, 46.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP, "6C range (40-46): span >= 5 (unsurprising)");
        TEST_CHECK_NEAR((float)lo, 40.0f - (46.0f - 40.0f) * 0.1f, 1.0f,
                         "6C range (40-46, already >= 5): ordinary 10% pad only, not further widened");
        TEST_CHECK_NEAR((float)hi, 46.0f + (46.0f - 40.0f) * 0.1f, 1.0f,
                         "6C range (40-46, already >= 5): ordinary 10% pad only, not further widened");

        // Negative temperatures, flat: the freezing-floor clamp must not be
        // allowed to quietly claw the span back under 5 once the low side
        // gets special-cased. A genuine sub-zero flat reading (-10C) is
        // itself below the floor, so the floor clamp does not fire at all
        // (lo < floor_i), and the widened span must still hold.
        ui_page_home_y_axis_range(-10.0f, -10.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP, "flat sub-zero data (-10C): span >= 5");
        TEST_CHECK(lo <= -10 && hi >= -10, "flat sub-zero data (-10C): still covers the real reading");

        // Near-zero flat data (e.g. a bench sitting at exactly the freezing
        // floor, 0C): widening pushes the low edge below the floor even
        // though the real reading is AT the floor -- this is the case the
        // final integer-level re-widen guard exists for (the floor clamp
        // would otherwise claw the span back under 5).
        ui_page_home_y_axis_range(0.0f, 0.0f, 0.0f, &lo, &hi);
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP,
                   "flat at-freezing data (0C): span >= 5 even after the floor clamp");
        TEST_CHECK(lo <= 0 && hi >= 0, "flat at-freezing data (0C): still covers the real reading");
        // The floor decision uses the REAL data minimum (0, at the floor),
        // not the widened -2.5: the axis is floored at 0, and the final
        // integer re-widen is what restores the 5-degree span (0..3 -> 0..5).
        TEST_CHECK(lo == 0, "flat at-freezing data (0C): axis_lo floored at freezing, not widened below it");

        // Flat 1C: widened to -1.5..3.5, padded to -2..4; the real minimum
        // (1C) is above freezing so the floor applies (0..4), and the final
        // guard re-widens to 0..5.
        ui_page_home_y_axis_range(1.0f, 1.0f, 0.0f, &lo, &hi);
        TEST_CHECK(lo == 0, "flat 1C data: axis_lo floored at freezing despite the widened low edge dipping below it");
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP, "flat 1C data: span >= 5 after the floor clamp");

        // Same in Fahrenheit (floor 32F): 5 displayed degrees, not 9.
        ui_page_home_y_axis_range(33.0f, 33.0f, 32.0f, &lo, &hi);
        TEST_CHECK(lo == 32 && hi == 37, "flat 33F data: floored at 32F, span exactly 5F (32..37)");

        // Active-firing path: quantize + only-widen ratchet. Even a held
        // range narrower than 5 (e.g. carried from before this rule) cannot
        // shrink the result, since the ratchet only ever widens the fresh
        // (already >= 5) range.
        ui_page_home_active_y_axis_range(20.0f, 20.0f, 0.0f, true, 20, 21, &lo, &hi);
        TEST_CHECK(hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP,
                   "active range, flat data with a narrow held range (20..21): span >= 5");
        ui_page_home_active_y_axis_range(1.0f, 1.0f, 0.0f, false, 0, 0, &lo, &hi);
        TEST_CHECK(lo == 0 && hi - lo >= (int32_t)UI_PAGE_HOME_GRAPH_MIN_SPAN_DISP,
                   "active range, flat 1C first tick: floored at 0 and span >= 5");
    }

    TEST_SECTION("ui_page_home_graph: legend_visibility");
    {
        bool show_actual, show_plan;

        // Idle single-dot state: no span at all, so no legend regardless of
        // what has_actual_multi/has_planned claim -- a stray true here would
        // be exactly the "confident wrong number" this codebase's other
        // honesty guards warn against (has_planned should never legitimately
        // be true without has_span, but the function must not trust that).
        ui_page_home_legend_visibility(false, false, false, &show_actual, &show_plan);
        TEST_CHECK(!show_actual && !show_plan, "no span, no plan -> nothing shown");
        ui_page_home_legend_visibility(false, true, true, &show_actual, &show_plan);
        TEST_CHECK(!show_actual && !show_plan, "no span (even if actual/plan claimed) -> nothing shown");

        // Idle-with-history or a running plan that came back empty: actual
        // line only, and it has at least two real points.
        ui_page_home_legend_visibility(true, true, false, &show_actual, &show_plan);
        TEST_CHECK(show_actual && !show_plan, "span, multi-point actual, no plan -> actual only");

        // A live running profile with a real plan curve: both series drawn.
        ui_page_home_legend_visibility(true, true, true, &show_actual, &show_plan);
        TEST_CHECK(show_actual && show_plan, "span + multi-point actual + plan -> both shown");

        // The defect this housekeeping fix targets: the very first tick of a
        // run plots exactly ONE actual point (the run_start_c anchor) --
        // has_actual_multi is false even though has_span is true (a live
        // plan curve is being drawn). The Actual row must be suppressed
        // (nothing visible to key -- a lone point is not a line, and
        // per-point markers are gone), while the Plan row -- which IS a real
        // multi-point dashed line at this tick -- still shows.
        ui_page_home_legend_visibility(true, false, true, &show_actual, &show_plan);
        TEST_CHECK(!show_actual && show_plan, "single-sample actual, span+plan -> Actual suppressed, Plan shown");

        // Same single-sample case but no plan either (e.g. a run whose plan
        // curve came back empty) -- nothing to show at all.
        ui_page_home_legend_visibility(true, false, false, &show_actual, &show_plan);
        TEST_CHECK(!show_actual && !show_plan, "single-sample actual, no plan -> nothing shown");
    }

    TEST_SECTION("ui_page_home_graph: active_y_axis_range (autoscale-during-firing defect fix)");
    {
        int32_t lo, hi;

        // THE clipping bug this task is about: plan peaks at 60C, kiln
        // starts at 25C, actual has overshot to 62C -- ABOVE the planned
        // peak. The old 0..plan_peak behaviour would have hard-clipped this
        // at 60. The fixed axis must cover the overshoot.
        ui_page_home_active_y_axis_range(25.0f, 62.0f, 0.0f, false, 0, 0, &lo, &hi);
        TEST_CHECK((float)hi > 62.0f, "overshoot above plan peak (62C, plan peak 60C folded into hi): axis_hi covers it, not clipped at 60");
        TEST_CHECK((float)lo <= 25, "starting temp (25C) still within axis_lo");

        // Degenerate span guard still holds through this wrapper (same
        // load-bearing lroundf(44.9)==lroundf(45.1)==45 case as the
        // underlying ui_page_home_y_axis_range()).
        ui_page_home_active_y_axis_range(45.0f, 45.0f, 0.0f, false, 0, 0, &lo, &hi);
        TEST_CHECK(hi > lo, "degenerate all-same-value span: axis_hi > axis_lo, guard held through the wrapper");

        // Anti-jitter, quantization: two raw ranges that differ by a
        // fraction of a degree (simulating tick-to-tick sensor noise) but do
        // not cross a UI_PAGE_HOME_AXIS_QUANT_STEP_DISP-unit step boundary
        // must quantize to the EXACT SAME integer pair -- this is what stops
        // the label from flickering every refresh.
        // These two raw padded highs straddle an INTEGER rounding boundary
        // (hi=59.5 -> 10%-padded raw 61.9 -> lroundf 62; hi=59.6 -> raw
        // 62.56 -> lroundf 63) -- exactly the kind of one-tick sensor drift
        // that would flip the displayed integer bound every refresh without
        // quantization. Both land in the SAME UI_PAGE_HOME_AXIS_QUANT_STEP_
        // DISP=5 step (60..65), so the quantized, jitter-resistant result
        // must be identical.
        int32_t lo_a, hi_a, lo_b, hi_b;
        ui_page_home_active_y_axis_range(30.0f, 59.5f, 0.0f, false, 0, 0, &lo_a, &hi_a);
        ui_page_home_active_y_axis_range(30.0f, 59.6f, 0.0f, false, 0, 0, &lo_b, &hi_b);
        TEST_CHECK(lo_a == lo_b && hi_a == hi_b,
                   "sub-degree tick-to-tick drift that doesn't cross a quant step: identical quantized axis");

        // Anti-jitter, only-widen ratchet: a held range from a "previous
        // tick" must never be narrowed by a new tick whose own raw range is
        // smaller (e.g. the accumulated actual/planned lo/hi dipped a hair).
        // The returned range must still cover the held one.
        ui_page_home_active_y_axis_range(25.0f, 60.0f, 0.0f, false, 0, 0, &lo_a, &hi_a);
        // Next tick: a narrower raw range (as if the accumulated hi dropped)
        // fed in WITH the previous tick's own result held.
        ui_page_home_active_y_axis_range(25.0f, 40.0f, 0.0f, true, lo_a, hi_a, &lo_b, &hi_b);
        TEST_CHECK(lo_b <= lo_a && hi_b >= hi_a,
                   "only-widen ratchet: a narrower raw range this tick never shrinks the held axis");

        // And it DOES widen when the new data genuinely exceeds the held
        // range (a real overshoot arriving on a later tick).
        int32_t lo_c, hi_c;
        ui_page_home_active_y_axis_range(25.0f, 70.0f, 0.0f, true, lo_a, hi_a, &lo_c, &hi_c);
        TEST_CHECK(hi_c > hi_a, "genuine growth beyond the held range widens the axis");

        // Quantize never collapses: sweep lo/hi pairs across every possible
        // alignment against the UI_PAGE_HOME_AXIS_QUANT_STEP_DISP=5 grid
        // (raw_lo/raw_hi landing exactly on a step boundary, just past one,
        // and just before one) and confirm axis_hi > axis_lo always holds --
        // this is the case the removed `if (q_hi <= q_lo)` guard in
        // ui_page_home_active_y_axis_range() used to cover defensively.
        // ui_page_home_y_axis_range()'s own axis_hi>axis_lo contract makes
        // that guard provably unreachable (see this function's own header
        // comment in ui_page_home_graph.c), so this sweep stands in as the
        // proof instead of an untested guard.
        for (int base = 0; base < 50; base += 1) {
            int32_t lo_s, hi_s;
            // hi is always at least 1 above lo, matching
            // ui_page_home_y_axis_range()'s own guarantee.
            ui_page_home_active_y_axis_range((float)base, (float)base + 1.0f, 0.0f, false, 0, 0, &lo_s, &hi_s);
            TEST_CHECK(hi_s > lo_s, "quantize sweep: axis_hi > axis_lo at every grid alignment");
        }
    }

    TEST_SECTION("ui_page_home_graph: axis_ratchet_should_reset (run-identity defect fix, review of 98c3278)");
    {
        // Ordinary IDLE -> active start: prev_active false, always resets
        // regardless of elapsed_s values (nothing meaningful to compare).
        TEST_CHECK(ui_page_home_axis_ratchet_should_reset(true, false, 0, 0),
                   "IDLE -> active start: ratchet resets");

        // Not active this tick: no reset decision to make (caller does not
        // even consult this while idle, but the function must not claim a
        // reset here either).
        TEST_CHECK(!ui_page_home_axis_ratchet_should_reset(false, true, 0, 100),
                   "not active this tick: no reset");

        // THE BUG: a new run started from DONE. The old ui_page_home.c edge
        // check used `state != PROFILE_EXEC_IDLE` for "active", so DONE
        // already counted as active and profile_executor_start() allows a
        // new run to begin straight from DONE with no IDLE tick in between
        // -- the old code's IDLE->active edge never fired and the axis hold
        // was never reset. Here: previous tick was DONE (active=true,
        // elapsed=1620, a finished ~27 minute run), this tick is the new
        // run's first RUNNING sample (active=true, elapsed=0 -- total_elapsed_s
        // resets to 0 exactly once, at profile_executor_run()).
        TEST_CHECK(ui_page_home_axis_ratchet_should_reset(true, true, 0, 1620),
                   "new run started from DONE: ratchet resets (elapsed_s dropped)");

        // Same bug, FAULTED source instead of DONE.
        TEST_CHECK(ui_page_home_axis_ratchet_should_reset(true, true, 0, 340),
                   "new run started from FAULTED: ratchet resets (elapsed_s dropped)");

        // Stop/restart both happening inside one ~1 Hz refresh interval:
        // sampled state is "active" on the tick before (RUNNING, elapsed=50)
        // AND the tick after (the new run's RUNNING, elapsed=2) -- no IDLE
        // tick was ever observed, yet this is still a different run and must
        // still reset.
        TEST_CHECK(ui_page_home_axis_ratchet_should_reset(true, true, 2, 50),
                   "stop/restart within one refresh interval: ratchet resets (elapsed_s dropped)");

        // Regression guard: within a SINGLE run, elapsed_s only ever
        // increases (or holds flat across a PAUSE) -- the ratchet must NOT
        // reset on every ordinary tick, or the only-widen behaviour this
        // whole mechanism exists for would never accumulate.
        TEST_CHECK(!ui_page_home_axis_ratchet_should_reset(true, true, 51, 50),
                   "same run, elapsed_s advanced by one tick: no reset");
        TEST_CHECK(!ui_page_home_axis_ratchet_should_reset(true, true, 50, 50),
                   "same run, elapsed_s flat across a PAUSE tick: no reset");
        TEST_CHECK(!ui_page_home_axis_ratchet_should_reset(true, true, 1600, 10),
                   "same run, elapsed_s far advanced from an early tick: no reset");
    }

    TEST_SECTION("ui_page_home_graph: lag_notice debounce (PID_EXPANSION_PLAN.md 7.4)");
    {
        // Counter climbs one per held tick, resets instantly the moment the
        // lock clears -- no debounce on the way down.
        uint32_t ticks = 0;
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        TEST_CHECK(ticks == 1, "1st held tick -> counter 1");
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        TEST_CHECK(ticks == 4, "4 consecutive held ticks -> counter 4");
        TEST_CHECK(!ui_page_home_lag_notice_should_show(ticks),
                   "below UI_PAGE_HOME_LAG_NOTICE_DEBOUNCE_TICKS (5): not shown yet -- "
                   "a momentary lock must not flicker the notice on");

        ticks = ui_page_home_lag_notice_tick(true, ticks);
        TEST_CHECK(ticks == UI_PAGE_HOME_LAG_NOTICE_DEBOUNCE_TICKS,
                   "5th consecutive held tick reaches the threshold");
        TEST_CHECK(ui_page_home_lag_notice_should_show(ticks),
                   "threshold reached: notice shows");

        // Clearing is immediate, not debounced -- one non-held tick zeroes
        // the counter and the notice hides on the very next refresh.
        ticks = ui_page_home_lag_notice_tick(false, ticks);
        TEST_CHECK(ticks == 0, "lock clears: counter resets to 0 immediately");
        TEST_CHECK(!ui_page_home_lag_notice_should_show(ticks),
                   "counter 0: notice hidden the instant the lock clears");

        // A single noisy tick that flickers the lock momentarily (held, then
        // clear, then held again) must never accumulate across the gap --
        // each held run starts counting from 0 again.
        ticks = ui_page_home_lag_notice_tick(true, 0);
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        ticks = ui_page_home_lag_notice_tick(false, ticks); // momentary clear
        TEST_CHECK(ticks == 0, "momentary clear mid-run resets the count, not just held-back one tick");
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        ticks = ui_page_home_lag_notice_tick(true, ticks);
        TEST_CHECK(!ui_page_home_lag_notice_should_show(ticks),
                   "re-accumulating from the reset: still below threshold after only 4 more held ticks");

        // Saturation: never wraps back to a small value after a very long
        // sustained lag (a multi-day firing kept behind schedule).
        TEST_CHECK(ui_page_home_lag_notice_tick(true, UINT32_MAX) == UINT32_MAX,
                   "counter saturates at UINT32_MAX rather than wrapping");
    }

    TEST_SECTION("ui_page_home_graph: lag_notice_active (commit 1e03448 rich-field wiring)");
    {
        // Rich data present: reported immediately, no extra debounce beyond
        // what firmware's own EXEC_SUSTAINED_LAG_S already applied -- a
        // debounced_ticks of 0 (first ever tick) still shows if the zone is
        // already sustained.
        TEST_CHECK(ui_page_home_lag_notice_active(true, true, 0),
                   "rich data, zone sustained, tick 0: shows immediately (no client debounce)");
        TEST_CHECK(!ui_page_home_lag_notice_active(true, false, 0),
                   "rich data, no zone sustained: hidden");
        TEST_CHECK(!ui_page_home_lag_notice_active(true, false, UI_PAGE_HOME_LAG_NOTICE_DEBOUNCE_TICKS),
                   "rich data path ignores debounced_ticks entirely -- a stale nonzero "
                   "counter from a prior fallback-mode tick must not force it on");

        // Old-firmware fallback: behaves exactly like
        // ui_page_home_lag_notice_should_show() did before this pass.
        TEST_CHECK(!ui_page_home_lag_notice_active(false, false, UI_PAGE_HOME_LAG_NOTICE_DEBOUNCE_TICKS - 1u),
                   "fallback path, below threshold: hidden");
        TEST_CHECK(ui_page_home_lag_notice_active(false, false, UI_PAGE_HOME_LAG_NOTICE_DEBOUNCE_TICKS),
                   "fallback path, at threshold: shows");
        TEST_CHECK(!ui_page_home_lag_notice_active(false, true, 0),
                   "fallback path ignores any_zone_sustained entirely (older board never sets it)");
    }

    TEST_SECTION("ui_page_home_graph: finish_short_text and notice choice");
    {
        char b[96];
        {
            const char *nm[3] = {"Bottom", NULL, "Top"};
            TEST_CHECK(ui_page_home_target_miss_text(0x05u, nm, 3, b, sizeof(b)) > 0 && strstr(b, "Bottom, Top") != NULL && strstr(b, "Target not reached") != NULL && strlen(b) <= 58, "only some zones missed: the line names them, within the strip");
            TEST_CHECK(ui_page_home_target_miss_text(0x02u, nm, 3, b, sizeof(b)) > 0 && strstr(b, "Zone 2") != NULL && ui_page_home_target_miss_text(0u, nm, 3, b, sizeof(b)) == 0, "an unnamed zone reads Zone n; no zone: no text");
        }
        TEST_CHECK(ui_page_home_finish_short_text(true, true, true, false, b, sizeof(b)) > 0 && strstr(b, "Finished short") != NULL && strstr(b, "heat off") != NULL && strstr(b, "thermocouples") != NULL && strlen(b) <= 58, "DONE, finish_short, early end: the finished-short line names elements and thermocouples, at most 58 chars (the strip width)");
        TEST_CHECK(ui_page_home_finish_short_text(true, true, true, true, b, sizeof(b)) > 0 && strstr(b, "Finished short") != NULL && strstr(b, "heat off") != NULL && strstr(b, "all elements") != NULL && strstr(b, "thermocouples") != NULL && strlen(b) <= 58,
                   "NOCTHOT M3/M1: an early end whose notice mask names several zones: 'Check all elements+thermocouples', no single zone, within the strip's width (58 chars)"); 
        TEST_CHECK(ui_page_home_finish_short_text(true, true, true, false, b, sizeof(b)) > 0 && strstr(b, "all elements") == NULL && strstr(b, "Check elements + thermocouples") != NULL, "NOCTHOT M3: without the flag the line names the elements and the thermocouples");
        TEST_CHECK(ui_page_home_finish_short_text(true, true, false, true, b, sizeof(b)) > 0 && strstr(b, "Target not reached") != NULL && strstr(b, "all elements") == NULL, "NOCTHOT M3: a whole program that missed its target keeps its own line whatever the flag");
        TEST_CHECK(ui_page_home_finish_short_text(true, true, false, false, b, sizeof(b)) > 0 && strstr(b, "Target not reached") != NULL && strstr(b, "heat off") == NULL, "DONE, finish_short, whole program ran (target missed): the target-not-reached line");
        TEST_CHECK(ui_page_home_finish_short_text(true, false, true, false, b, sizeof(b)) == 0 && b[0] == '\0', "DONE without finish_short: nothing");
        TEST_CHECK(ui_page_home_finish_short_text(false, true, true, false, b, sizeof(b)) == 0, "the next run started (state not DONE; the flag is cleared at run start): nothing");
        TEST_CHECK(ui_page_home_finish_short_text(true, true, true, false, NULL, 0) == 0, "no buffer: nothing");
        (void)ui_page_home_finish_short_text(true, true, true, false, b, sizeof(b));
        TEST_CHECK(strstr(b, "autotune") == NULL, "the text carries no autotune word");
        TEST_CHECK(ui_page_home_release_reason_is_early_end(4) && ui_page_home_release_reason_is_early_end(5) && ui_page_home_release_reason_is_early_end(6) && ui_page_home_release_reason_is_early_end(7) && ui_page_home_release_reason_is_early_end(8) && ui_page_home_release_reason_is_early_end(9) && ui_page_home_release_reason_is_early_end(10) && ui_page_home_release_reason_is_early_end(11) && ui_page_home_release_reason_is_early_end(12) && !ui_page_home_release_reason_is_early_end(14) &&
                       !ui_page_home_release_reason_is_early_end(0) && !ui_page_home_release_reason_is_early_end(1) && !ui_page_home_release_reason_is_early_end(2) && !ui_page_home_release_reason_is_early_end(3),
                   "early ends are the drift, J7, plateau and heat-work release reasons only");
        TEST_CHECK(ui_page_home_release_reason_is_early_end(12) && ui_page_home_release_reason_is_early_end(13) && !ui_page_home_release_reason_is_early_end(14), "TIMELIMIT: reasons 12 and 13 (the longest-firing limit) are early ends, 14 is not");
        {   /* STALLEND: the cone was reached (reason 7): the line must not send the user to the elements; the no-current line fits the strip with a 6-letter zone name */
            char hb[96];
            TEST_CHECK(ui_page_home_heatwork_end_text(hb, sizeof(hb)) > 0 && strstr(hb, "Cone") != NULL && strstr(hb, "heat is off") == NULL && strstr(hb, "Heat is off") != NULL && strstr(hb, "element") == NULL && strlen(hb) <= 55,
                       "the heat-work end line says the cone was reached and the peak was not, heat is off, no 'check elements', at most 55 chars");
            TEST_CHECK(ui_page_home_heatwork_end_text(NULL, 0) == 0, "no buffer: nothing");
            TEST_CHECK(ui_page_home_lead_end_text(8, hb, sizeof(hb)) > 0 && strstr(hb, "heat work") != NULL && strstr(hb, "element") == NULL && strlen(hb) <= 55 &&
                       ui_page_home_lead_end_text(9, hb, sizeof(hb)) > 0 && strstr(hb, "slow") != NULL && strstr(hb, "day") != NULL && strstr(hb, "element") == NULL && strlen(hb) <= 55 &&
                       ui_page_home_lead_end_text(7, hb, sizeof(hb)) == 0 && ui_page_home_lead_end_text(8, NULL, 0) == 0,
                       "LEADBACK M2: the 0.30 cone end and the 12 h end have their own LCD line (no 'check elements', at most 55 chars); other reasons give none");
            TEST_CHECK(ui_page_home_no_current_text("Bottom", hb, sizeof(hb)) > 0 && strstr(hb, "Bottom") != NULL && strstr(hb, "no current") != NULL && strstr(hb, "Breaker off") != NULL && strstr(hb, "check element") != NULL && strlen(hb) <= 55,
                       "the no-current line with a 6-letter zone name keeps 'breaker off, check element' inside 55 chars");
            TEST_CHECK(ui_page_home_no_current_text("A very long zone name", hb, sizeof(hb)) > 0 && strstr(hb, "check element") != NULL && strlen(hb) <= 55, "a long zone name is cut to 8 chars so the advice is never cut by the strip");
            TEST_CHECK(ui_page_home_no_current_text(NULL, hb, sizeof(hb)) > 0 && strstr(hb, "Zone") != NULL && ui_page_home_no_current_text("x", NULL, 0) == 0, "no name: 'Zone'; no buffer: nothing");
            TEST_CHECK(ui_page_home_weld_text("Bottom", hb, sizeof(hb)) > 0 && strcmp(hb, "Bottom: relay stuck on. Breaker off, replace relay") == 0 && strlen(hb) <= 55, "WELD-REPORT: the LCD line is the web page's sentence (main_page.html weldLine()), at most 55 chars");
            TEST_CHECK(ui_page_home_weld_text("A very long zone name", hb, sizeof(hb)) > 0 && strncmp(hb, "A very l: relay stuck on", 24) == 0 && strlen(hb) <= 55 && ui_page_home_weld_text(NULL, hb, sizeof(hb)) > 0 && strncmp(hb, "Zone: relay", 11) == 0 && ui_page_home_weld_text("x", NULL, 0) == 0, "WELD-REPORT: a long name is cut to 8 chars, no name reads 'Zone', no buffer: nothing");
        }
        {   /* FSNOTICE-REBOOT: the line after a reboot, from the stored reason and zone mask */
            char rb[96];
            TEST_CHECK(ui_page_home_finish_short_boot_text(0, 0, rb, sizeof(rb)) > 0 && strcmp(rb, "Last firing: target not reached, see web page") == 0, "after a reboot: a plain target miss (reason 0) keeps its line");
            TEST_CHECK(ui_page_home_finish_short_boot_text(3, 1, rb, sizeof(rb)) > 0 && strstr(rb, "target not reached") != NULL, "after a reboot: a weak-zone cap release is a target miss, not an early end");
            TEST_CHECK(ui_page_home_finish_short_boot_text(2, 0, rb, sizeof(rb)) > 0 && strstr(rb, "heat work") != NULL && ui_page_home_finish_short_boot_text(2, 5, rb, sizeof(rb)) > 0 && strstr(rb, "target not reached") != NULL, "HOLDCAP: after a reboot a lead-cap end with no zone short says the heat work was there; with a zone short it is a target miss");
            { char hb2[96], rb2[96];
              TEST_CHECK(ui_page_home_lead_end_text(11, hb2, sizeof(hb2)) > 0 && strstr(hb2, "Hold cut short") != NULL && strstr(hb2, "element, relay, thermocouple") != NULL && strlen(hb2) <= 55 && ui_page_home_finish_short_boot_text(11, 1, rb2, sizeof(rb2)) > 0 && strstr(rb2, "hold cut.") != NULL && strstr(rb2, "element, relay, thermocouple") != NULL && strstr(rb2, "eat off") == NULL && strlen(rb2) <= 58, "GLAZEHOLD-G1: the live and boot lines say the hold after the peak was cut short and what to check, 55 characters at most"); }
            TEST_CHECK(ui_page_home_finish_short_boot_text(4, 1, rb, sizeof(rb)) > 0 && strcmp(rb, "Last firing ended early. Check elements + thermocouples") == 0, "after a reboot: a drift end says the last firing ended early");
            TEST_CHECK(ui_page_home_finish_short_boot_text(6, 3, rb, sizeof(rb)) > 0 && strstr(rb, "all elements") != NULL, "after a reboot: a plateau end on several zones says all elements");
            TEST_CHECK(ui_page_home_finish_short_boot_text(6, 2, rb, sizeof(rb)) > 0 && strstr(rb, "all elements") == NULL && strstr(rb, "stalled") != NULL && strstr(rb, "relay") != NULL && strstr(rb, "thermocouple") != NULL && strstr(rb, "elements") != NULL && strlen(rb) <= 58, "ONEZONE-G1 M5: after a reboot a plateau end on one zone says the last firing stalled and names elements, relay and thermocouple, one line");
            TEST_CHECK(ui_page_home_finish_short_boot_text(5, 1, rb, sizeof(rb)) > 0 && strstr(rb, "stalled") != NULL && strstr(rb, "relay") != NULL && strstr(rb, "thermocouple") != NULL && strlen(rb) <= 58, "ONEZONE-G1 M5: after a reboot a one-zone J7 end says the same");
            {   char sb[96];
                {   /* ATWIN L2 review 1: the notice shows after the autotune ended, goes for good when a firing runs, and returns for the next autotune's end */
                    ui_page_home_end_latch_t lt = {false};
                    char lb[160];
                    TEST_CHECK(ui_page_home_autotune_end_line(&lt, true, false, false, "zone 1: thermocouple reading invalid", lb, sizeof(lb)) > 0 && strstr(lb, "Autotune ended: zone 1") == lb, "ATWIN L2: idle after an autotune that ended on its own: the notice shows");
                    TEST_CHECK(ui_page_home_autotune_end_line(&lt, false, false, false, "zone 1: x", lb, sizeof(lb)) == 0 && lb[0] == 0, "ATWIN L2: while the autotune's own executor run winds down: nothing shown, not hidden for good");
                    TEST_CHECK(ui_page_home_autotune_end_line(&lt, true, false, false, "zone 1: x", lb, sizeof(lb)) > 0, "ATWIN L2: and shown again once the executor is idle");
                    (void)ui_page_home_autotune_end_line(&lt, false, true, false, "zone 1: x", lb, sizeof(lb)); /* a firing runs */
                    TEST_CHECK(ui_page_home_autotune_end_line(&lt, true, false, false, "zone 1: x", lb, sizeof(lb)) == 0, "ATWIN L2: after a later firing the old notice does not come back");
                    (void)ui_page_home_autotune_end_line(&lt, false, false, true, NULL, lb, sizeof(lb)); /* the next autotune runs */
                    TEST_CHECK(ui_page_home_autotune_end_line(&lt, true, false, false, "zone 2: y", lb, sizeof(lb)) > 0 && strstr(lb, "zone 2: y") != NULL, "ATWIN L2: the next autotune's end shows again");
                    TEST_CHECK(ui_page_home_autotune_end_line(NULL, true, false, false, "x", lb, sizeof(lb)) == 0, "ATWIN L2: no latch, no notice");
                }
                TEST_CHECK(ui_page_home_autotune_end_text("zone 1: thermocouple reading invalid", sb, sizeof(sb)) > 0 && strcmp(sb, "Autotune ended: zone 1: thermocouple reading invalid") == 0 && ui_page_home_autotune_end_text("", sb, sizeof(sb)) == 0 && sb[0] == 0 && ui_page_home_autotune_end_text(NULL, sb, sizeof(sb)) == 0 && ui_page_home_autotune_end_text("x", NULL, 0) == 0, "ATWIN L2: the autotune-ended notice names the reason; no reason, no notice");
                TEST_CHECK(ui_page_home_stall_end_text(false, sb, sizeof(sb)) > 0 && strstr(sb, "Not getting hotter") != NULL && strstr(sb, "elements") != NULL && strstr(sb, "relay") != NULL && strstr(sb, "thermocouple") != NULL && strlen(sb) <= 58 && ui_page_home_stall_end_text(false, NULL, 0) == 0,
                           "ONEZONE-G1 M5: the live one-zone line says not getting hotter and names elements, relay and thermocouple, at most 58 chars (the strip's width, no scrolling)");
            }
            TEST_CHECK(ui_page_home_finish_short_boot_text(7, 1, rb, sizeof(rb)) > 0 && strstr(rb, "cone") != NULL && strstr(rb, "element") == NULL, "after a reboot: a heat-work end says the cone was reached");
            TEST_CHECK(ui_page_home_finish_short_boot_text(8, 1, rb, sizeof(rb)) > 0 && strstr(rb, "enough heat work in one zone") != NULL && strstr(rb, "element") == NULL, "after a reboot: an over-fire end says one zone had enough heat work, no element advice");
            TEST_CHECK(ui_page_home_finish_short_boot_text(9, 1, rb, sizeof(rb)) > 0 && strstr(rb, "too slow") != NULL && strstr(rb, "element") == NULL, "after a reboot: a slow end says the kiln is too slow, no element advice");
            TEST_CHECK(ui_page_home_finish_short_boot_text(14, 1, rb, sizeof(rb)) > 0 && strcmp(rb, "Last firing ended early, see web page") == 0, "after a reboot: a reason this build does not know says the plain ended-early line, no guessed advice");
            TEST_CHECK(ui_page_home_finish_short_boot_text(12, 0, rb, sizeof(rb)) > 0 && strstr(rb, "longest-firing limit") != NULL && strstr(rb, "element") == NULL && ui_page_home_lead_end_text(12, rb, sizeof(rb)) > 0 && strstr(rb, "longest-firing limit") != NULL, "TIMELIMIT: reason 12 says the firing stopped at the limit, live and after a reboot, no element advice");
            TEST_CHECK(ui_page_home_finish_short_boot_text(13, 0, rb, sizeof(rb)) > 0 && strstr(rb, "cooling cut short") != NULL && strlen(rb) <= 55 && ui_page_home_lead_end_text(13, rb, sizeof(rb)) > 0 && strstr(rb, "Cooling cut short") != NULL && strstr(rb, "Heat is off") != NULL && strlen(rb) <= 55, "TIMELIMIT: reason 13 says only the cooling was cut short");
            {
                char lt[112];
                TEST_CHECK(ui_page_home_limit_start_text(40 * 3600 + 24 * 60, 36, lt, sizeof(lt)) > 0 && strcmp(lt, "Planned time 40 h 24 min. The kiln stops at the 36 h limit; change it on the web page.") == 0, "TIMELIMIT: the start dialog warns about a program longer than the limit");
                TEST_CHECK(ui_page_home_limit_start_text(36 * 3600, 36, lt, sizeof(lt)) == 0 && lt[0] == '\0' && ui_page_home_limit_start_text(-1, 36, lt, sizeof(lt)) == 0 && ui_page_home_limit_start_text(3600, 36, NULL, 0) == 0, "TIMELIMIT: nothing at the limit, under it, or when the planned time is not known");
                TEST_CHECK(ui_page_home_limit_start_text(999 * 3600 + 59 * 60, 168, lt, sizeof(lt)) <= 95, "TIMELIMIT: the longest line stays short (the dialog does not scroll)");
            }
            { bool heat = false, notlast = false;
              for (unsigned r = 0; r < 14u; r++) for (unsigned m = 1; m < 4u; m += 2u) { (void)ui_page_home_finish_short_boot_text((uint8_t)r, (uint8_t)m, rb, sizeof(rb)); if (strstr(rb, "eat off") || strstr(rb, "eat is off")) heat = true; if (strncmp(rb, "Last firing", 11) != 0) notlast = true; }
              TEST_CHECK(!heat && !notlast, "after a reboot: every line speaks of the last firing and none says that heat is off (a relay may be on again)"); }
            {   /* TCTWO-ALONE (reason 10): the lost thermocouples are named, live and after a reboot, one line that fits the strip */
                char tb[96];
                const char *nm[3] = {"Bottom", "Middle", "Top"};
                TEST_CHECK(ui_page_home_tclost_end_text(false, 0x06u, nm, 3, tb, sizeof(tb)) > 0 && strcmp(tb, "Finished short, Middle, Top thermocouples lost") == 0, "TCTWO-ALONE: the live line names the two lost thermocouples");
                TEST_CHECK(ui_page_home_tclost_end_text(true, 0x06u, nm, 3, tb, sizeof(tb)) > 0 && strcmp(tb, "Last firing short: Middle, Top thermocouples lost") == 0, "TCTWO-ALONE: after a reboot the line says the last firing, no heat off");
                TEST_CHECK(ui_page_home_tclost_end_text(false, 0x02u, nm, 3, tb, sizeof(tb)) > 0 && strcmp(tb, "Finished short, Middle thermocouple lost") == 0, "TCTWO-ALONE: one lost thermocouple: singular");
                TEST_CHECK(ui_page_home_tclost_end_text(false, 0x03u, NULL, 0, tb, sizeof(tb)) > 0 && strcmp(tb, "Finished short, Zone 1, Zone 2 thermocouples lost") == 0, "TCTWO-ALONE: no names: Zone n");
                const char *lg[3] = {"Bottom element", "Middle element", "Top element"};
                TEST_CHECK(ui_page_home_tclost_end_text(false, 0x06u, lg, 3, tb, sizeof(tb)) > 0 && strlen(tb) <= 55 && ui_page_home_tclost_end_text(true, 0x06u, lg, 3, tb, sizeof(tb)) > 0 && strlen(tb) <= 58, "TCTWO-ALONE: long names are cut so the line fits (55 live, 58 after a reboot), no scrolling");
                TEST_CHECK(ui_page_home_finish_short_boot_text(10, 0x06u, tb, sizeof(tb)) > 0 && strstr(tb, "Last firing short") == tb && strstr(tb, "Zone 2, Zone 3") != NULL, "TCTWO-ALONE: the name-free boot helper still names the zones");
                TEST_CHECK(ui_page_home_tclost_end_text(false, 0x07u, nm, 3, tb, sizeof(tb)) > 0 && strstr(tb, "See web page") != NULL && strlen(tb) <= 55, "TCTWO-ALONE: three lost zones: the plain line");
                TEST_CHECK(ui_page_home_tclost_end_text(false, 0x06u, nm, 3, NULL, 0) == 0, "TCTWO-ALONE: no buffer: nothing");
            }
            TEST_CHECK(ui_page_home_finish_short_boot_text(0, 0, NULL, 0) == 0, "no buffer: nothing");
            TEST_CHECK(ui_page_home_lowlevel_gap(586.0f, 1063.0f) == false && ui_page_home_lowlevel_gap(586.0f, 1093.0f) == true, "ATLOWLVL-START: a gap of 477 C is quiet, 507 C warns");
            TEST_CHECK(ui_page_home_lowlevel_gap(-273.15f, 1300.0f) == false, "ATLOWLVL-START: the unknown fit temperature is never judged");
            { char ll[200]; size_t lln = ui_page_home_lowlevel_text(586, 1100, "C", ll, sizeof(ll));
              TEST_CHECK(strcmp(ll, "Heating settings were measured at 586 C, far below this firing's peak of 1100 C. It may end early. Run autotune at a higher cone.") == 0 && lln == strlen(ll) && lln <= 130, "ATLOWLVL-START: the dialog line, exact text, at most 130 chars (2 lines of the 400 px dialog beside the base text)");
              ui_page_home_lowlevel_text(1087, 2012, "F", ll, sizeof(ll));
              TEST_CHECK(strstr(ll, "1087 F") != NULL && strstr(ll, "2012 F") != NULL, "ATLOWLVL-START: the user's unit"); }
        }
        TEST_CHECK(ui_page_home_notice_pick(true, true, true, true, true, true) == UI_HOME_NOTICE_HIDDEN_BY_TRIP, "a live trip strip hides every notice");
        TEST_CHECK(ui_page_home_notice_pick(false, true, true, true, true, true) == UI_HOME_NOTICE_SAFETY_SILENT, "LCDFIX 5: a silent safety processor beats every other notice but the trip strip");
        TEST_CHECK(ui_page_home_notice_pick(false, false, true, true, true, true) == UI_HOME_NOTICE_DIVERGED, "config mismatch beats pause and finished short");
        TEST_CHECK(ui_page_home_notice_pick(false, false, false, true, true, true) == UI_HOME_NOTICE_PAUSE, "pause beats finished short");
        TEST_CHECK(ui_page_home_notice_pick(false, false, false, false, true, true) == UI_HOME_NOTICE_FINISH_SHORT, "finished short shows when nothing outranks it");
        TEST_CHECK(ui_page_home_notice_pick(false, false, false, false, false, true) == UI_HOME_NOTICE_SETUP, "LCDFIX 5: the first-setup line shows when nothing else does");
        TEST_CHECK(ui_page_home_notice_pick(false, false, false, false, false, false) == UI_HOME_NOTICE_LAG, "otherwise the lag notice logic decides");
        /* next start: the text is empty once the state leaves DONE, so the pick falls back */
        const bool at_start = ui_page_home_finish_short_text(false, true, true, false, b, sizeof(b)) > 0;
        TEST_CHECK(ui_page_home_notice_pick(false, false, false, false, at_start, false) == UI_HOME_NOTICE_LAG, "after the next start the finished-short line is gone");
    }

    TEST_SECTION("ui_page_home_graph: tc_noise_text (TCNOISE, one short advice line)");
    {
        char b[96];
        const char *const nm[3] = {"Top", NULL, "A rather long zone name"};
        TEST_CHECK(ui_page_home_tc_noise_text(0u, nm, 3, b, sizeof(b)) == 0 && b[0] == '\0', "empty mask: no text");
        TEST_CHECK(ui_page_home_tc_noise_text(1u, nm, 3, b, sizeof(b)) > 0 && strcmp(b, "Top thermocouple jumps when its heater switches") == 0, "one zone: its configured name");
        TEST_CHECK(ui_page_home_tc_noise_text(2u, nm, 3, b, sizeof(b)) > 0 && strncmp(b, "Zone 2 thermocouple jumps", 25) == 0, "an unnamed zone: Zone n");
        TEST_CHECK(ui_page_home_tc_noise_text(4u, nm, 3, b, sizeof(b)) > 0 && strstr(b, "A rather long z") != NULL && strstr(b, "A rather long zo") == NULL, "a long name is cut at 15 characters");
        TEST_CHECK(ui_page_home_tc_noise_text(5u, nm, 3, b, sizeof(b)) > 0 && strncmp(b, "Top, A rather long z: thermocouples jump", 40) == 0, "several zones: names only");
        TEST_CHECK(ui_page_home_tc_noise_text(1u, NULL, 0, b, sizeof(b)) > 0 && strncmp(b, "Zone 1 thermocouple", 19) == 0, "no names given: Zone n");
        TEST_CHECK(ui_page_home_tc_noise_text(7u, nm, 3, b, sizeof(b)) > 0 && strlen(b) < 70, "all three zones: short enough for one 480 px strip line");
        TEST_CHECK(ui_page_home_tc_noise_text(1u, nm, 3, b, sizeof(b)) < 55, "one zone with a short name: under 55 characters");
        TEST_CHECK(ui_page_home_ct_silent_text(0u, nm, 3, b, sizeof(b)) == 0 && b[0] == '\0', "SENSOR-SILENT: empty mask: no text");
        TEST_CHECK(ui_page_home_ct_silent_text(1u, nm, 3, b, sizeof(b)) > 0 && strcmp(b, "Top: no current sensor reading, see web page") == 0, "SENSOR-SILENT: one zone: exact text");
        TEST_CHECK(ui_page_home_ct_silent_text(4u, nm, 3, b, sizeof(b)) > 0 && strlen(b) <= 58, "SENSOR-SILENT: a 15 character name still fits one strip line (458 px)");
        TEST_CHECK(ui_page_home_ct_silent_text(5u, nm, 3, b, sizeof(b)) > 0 && strncmp(b, "No current sensor reading: ", 27) == 0, "SENSOR-SILENT: several zones: names only");
        TEST_CHECK(ui_page_home_ct_silent_text(2u, NULL, 0, b, sizeof(b)) > 0 && strncmp(b, "Zone 2: no current sensor", 25) == 0, "SENSOR-SILENT: an unnamed zone reads Zone n");
        const char *const nm3[3] = {"AAAAAAAAAAAAAAA", "BBBBBBBBBBBBBBB", "CCCCCCCCCCCCCCC"};
        TEST_CHECK(ui_page_home_tc_noise_text(7u, nm3, 3, b, sizeof(b)) > 0 && strncmp(b, "AAAAAAAAAAAAAAA, BBBBBBBBBBBBBBB, CCCCCCCCCCCCCCC:", 49) == 0, "three 15-character names all fit the list");
        { unsigned shown = 0; for (uint16_t t = 0; t < 200u; t++) if (ui_page_home_tc_noise_show(t)) shown++;
          TEST_CHECK(shown > 40u && shown < 80u, "the notice shows in turns with the progress block: under half of the ticks, never always"); }
        { unsigned on_run = 0, on_idle = 0; for (uint16_t t = 0; t < 200u; t++) { if (ui_page_home_tc_noise_visible(true, t)) on_run++; if (ui_page_home_tc_noise_visible(false, t)) on_idle++; }
          TEST_CHECK(on_idle == 200u, "with no progress block (IDLE after Stop, the relay phase) the notice stays steadily: alternating with nothing resizes the chart");
          TEST_CHECK(on_run > 40u && on_run < 80u, "with the progress block shown the notice still alternates"); }
        char tiny[8];
        ui_page_home_tc_noise_text(1u, nm, 3, tiny, sizeof(tiny));
        TEST_CHECK(strlen(tiny) == 7, "truncates safely into a small buffer");
    }

    TEST_SECTION("ui_page_home_graph: pause_reason_text");
    {
        char b[96];
        TEST_CHECK(ui_page_home_pause_reason_text(NULL, b, sizeof(b)) == 0 && b[0] == '\0', "NULL reason: empty");
        TEST_CHECK(ui_page_home_pause_reason_text("", b, sizeof(b)) == 0, "empty reason: empty");
        TEST_CHECK(ui_page_home_pause_reason_text("pico_reboot_undecided", b, sizeof(b)) > 0 &&
                       strstr(b, "Heat withheld") != NULL,
                   "pico_reboot_undecided: heat withheld text");
        TEST_CHECK(ui_page_home_pause_reason_text("pico_fatal_reboot", b, sizeof(b)) > 0 &&
                       strstr(b, "fatal") != NULL,
                   "pico_fatal_reboot text");
        TEST_CHECK(ui_page_home_pause_reason_text("pico_fatal_before_esp_boot", b, sizeof(b)) > 0 &&
                       strstr(b, "before this restart") != NULL,
                   "pico_fatal_before_esp_boot text");
        TEST_CHECK(ui_page_home_pause_reason_text("pico_repeated_reboot", b, sizeof(b)) > 0 &&
                       strstr(b, "twice") != NULL,
                   "pico_repeated_reboot text");
        TEST_CHECK(ui_page_home_pause_reason_text("heat_grant_unconfirmed", b, sizeof(b)) > 0 &&
                       strstr(b, "heat grant") != NULL,
                   "heat_grant_unconfirmed text");
        TEST_CHECK(ui_page_home_pause_reason_text("something_new", b, sizeof(b)) > 0 &&
                       strstr(b, "something_new") != NULL,
                   "unknown reason shown verbatim");
        TEST_CHECK(strlen(b) < 60, "short enough for one 480px strip line");
        char tiny[8];
        ui_page_home_pause_reason_text("pico_fatal_reboot", tiny, sizeof(tiny));
        TEST_CHECK(strlen(tiny) == 7, "truncates safely into a small buffer");
    }

    TEST_SECTION("ui_page_home_graph: lagging_zone_indices");
    {
        uint8_t idx[8];
        // No zones lagging -- mask 0.
        TEST_CHECK(ui_page_home_lagging_zone_indices(0x00, 8, idx, 8) == 0,
                   "empty mask -> 0 zones");

        // Zone 0 only.
        size_t n = ui_page_home_lagging_zone_indices(0x01, 8, idx, 8);
        TEST_CHECK(n == 1 && idx[0] == 0, "mask 0x01 -> zone 0 only");

        // Zones 1 and 3, lowest-index-first.
        n = ui_page_home_lagging_zone_indices(0x0Au /* 0b1010 */, 8, idx, 8);
        TEST_CHECK(n == 2 && idx[0] == 1 && idx[1] == 3, "mask 0x0A -> zones 1,3 in index order");

        // All 5 real MAX31856 channels lagging (max_zones caps the scan --
        // this codebase's channel count, not the full 8 mask bits).
        n = ui_page_home_lagging_zone_indices(0xFFu, 5, idx, 8);
        TEST_CHECK(n == 5 && idx[0] == 0 && idx[4] == 4,
                   "max_zones=5 caps the scan even though the mask has bits set above it");

        // out_cap smaller than the number of set bits truncates rather than
        // overflowing the caller's buffer.
        uint8_t small[2];
        n = ui_page_home_lagging_zone_indices(0xFFu, 8, small, 2);
        TEST_CHECK(n == 2 && small[0] == 0 && small[1] == 1,
                   "out_cap=2 truncates to the first 2 zones, does not overflow");
    }

    TEST_SECTION("ui_page_home_graph: active horizon (L26, L28)");
    {
        TEST_CHECK_NEAR(ui_page_home_active_horizon_s(1000.0f, 400.0f), 1000.0f, 0.01f, "plan longer than elapsed");
        TEST_CHECK_NEAR(ui_page_home_active_horizon_s(1000.0f, 1500.0f), 1500.0f, 0.01f, "run outlasts plan extends axis");
        TEST_CHECK_NEAR(ui_page_home_active_horizon_s(0.0f, 0.0f), 1.0f, 0.01f, "floor of 1 s");
        TEST_CHECK_NEAR(ui_page_home_active_horizon_s(7.2e9f, 0.0f), UI_PAGE_HOME_GRAPH_MAX_HORIZON_S, 0.01f,
                        "huge horizon clamps to 99 h");
        TEST_CHECK_NEAR(ui_page_home_active_horizon_s(NAN, 5.0f), 5.0f, 0.01f, "NaN plan horizon ignored");
        char lbl[64];
        TEST_CHECK(ui_page_home_build_x_label(ui_page_home_active_horizon_s(7.2e9f, 0.0f), true, lbl, sizeof(lbl)) &&
                       strstr(lbl, "99 h") != NULL && strstr(lbl, "5940:00") == NULL,
                   "LCDFIX 3: clamped horizon labels as 99 h, never 5940:00");
    }

    TEST_SECTION("ui_page_home_graph: h:mm axis, hours-and-minutes line, 12-hour clock (2026-12-25)");
    {
        char b[48];
        ui_page_home_format_hmm(0, b, sizeof(b));
        TEST_CHECK(strcmp(b, "0:00") == 0, "0 s -> 0:00");
        ui_page_home_format_hmm(7229, b, sizeof(b));
        TEST_CHECK(strcmp(b, "2:00") == 0, "120:29 -> 2:00");
        ui_page_home_format_hmm(14457, b, sizeof(b));
        TEST_CHECK(strcmp(b, "4:01") == 0, "240:57 rounds to 4:01");
        ui_page_home_format_hmm(21686, b, sizeof(b));
        TEST_CHECK(strcmp(b, "6:01") == 0, "361:26 -> 6:01");
        ui_page_home_format_hm_words(3u * 3600u + 43u * 60u, b, sizeof(b));
        TEST_CHECK(strcmp(b, "3 h 43 min") == 0, "3 h 43 min");
        ui_page_home_format_hm_words(8u * 3600u + 8u * 60u, b, sizeof(b));
        TEST_CHECK(strcmp(b, "8 h 8 min") == 0, "LCDFIX 7: minutes are not zero padded (one duration text)");
        ui_page_home_format_hm_words(7200, b, sizeof(b));
        TEST_CHECK(strcmp(b, "2 h") == 0, "LCDFIX 7: a whole hour is 2 h");
        ui_page_home_format_hm_words(300, b, sizeof(b));
        TEST_CHECK(strcmp(b, "5 min") == 0, "under an hour is minutes only");
        char t[96];
        ui_page_home_progress_text_ex(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, "", false, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, 8 h 8 min left") == 0, "progress line without a clock");
        ui_page_home_progress_text_ex(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, "1:36 AM", false, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, 8 h 8 min left, done about 1:36 AM") == 0, "progress line with the finish time");
        ui_page_home_progress_text_ex(600, -1, "1:36 AM", false, t, sizeof(t));
        TEST_CHECK(strcmp(t, "10 min elapsed") == 0, "unknown remaining: elapsed only, no finish time");
        ui_page_home_progress_text_ex(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, "1:36 AM", true, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, 8 h 8 min left, 1:36 AM, maybe sooner") == 0 && strlen(t) <= 66, "ATCANDLE-L5: the hold may end early: maybe sooner, no promise of a latest time");
        ui_page_home_progress_text_ex(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, NULL, true, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, 8 h 8 min left, maybe less") == 0, "ATCANDLE-L5: maybe less, without a clock");
        ui_page_home_progress_text_about(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, "1:36 AM", false, true, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, about 8 h 8 min left, done 1:36 AM") == 0, "G4SAG-R2: a measured finish time says about, once");
        ui_page_home_progress_text_about(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, "", false, true, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, about 8 h 8 min left") == 0, "G4SAG-R2: about without a clock");
        ui_page_home_progress_text_about(3u * 3600u + 43u * 60u, 8 * 3600 + 8 * 60, "1:36 AM", false, false, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h 43 min elapsed, 8 h 8 min left, done about 1:36 AM") == 0, "G4SAG-R2: without the flag the line is as before");
        ui_page_home_progress_text_ex(600, -1, "1:36 AM", true, t, sizeof(t));
        TEST_CHECK(strcmp(t, "10 min elapsed") == 0, "ATCANDLE-L5: unknown remaining stays elapsed only");
        char tiny[8];
        ui_page_home_progress_text_ex(3600, 3600, "1:01 AM", false, tiny, sizeof(tiny));
        TEST_CHECK(strlen(tiny) == 7, "small buffer truncates, stays terminated");
    }

    TEST_SECTION("ui_page_home_graph: L10 finish time names the day when it is not today; L9 plan time in hours and minutes");
    {
        /* Local broken-down times built field by field, so the test does not depend on the machine's time zone (production: localtime_r of now and now + left). */
        struct tm now_tm, fin_tm;
        memset(&now_tm, 0, sizeof(now_tm));
        now_tm.tm_year = 126; now_tm.tm_mon = 11; now_tm.tm_mday = 28; now_tm.tm_hour = 9; now_tm.tm_min = 5; now_tm.tm_wday = 1; now_tm.tm_yday = 361; /* Mon 28 Dec 2026, 9:05 */
        char c[32], t[96];
        fin_tm = now_tm; fin_tm.tm_hour = 17; fin_tm.tm_min = 40;
        ui_page_home_finish_clock_text(&now_tm, &fin_tm, 8 * 3600 + 35 * 60, c, sizeof(c));
        TEST_CHECK(strcmp(c, "5:40 PM") == 0, "same day: the clock alone");
        fin_tm = now_tm; fin_tm.tm_mday = 29; fin_tm.tm_yday = 362; fin_tm.tm_wday = 2; fin_tm.tm_hour = 10; fin_tm.tm_min = 43;
        ui_page_home_finish_clock_text(&now_tm, &fin_tm, 25 * 3600 + 38 * 60, c, sizeof(c));
        TEST_CHECK(strcmp(c, "Tue 10:43 AM") == 0, "L10: tomorrow names the day");
        fin_tm = now_tm; fin_tm.tm_mday = 29; fin_tm.tm_yday = 362; fin_tm.tm_wday = 2; fin_tm.tm_hour = 0; fin_tm.tm_min = 5;
        ui_page_home_finish_clock_text(&now_tm, &fin_tm, 15 * 3600, c, sizeof(c));
        TEST_CHECK(strcmp(c, "Tue 12:05 AM") == 0, "L10: after midnight is another day, 12-hour clock");
        fin_tm = now_tm; fin_tm.tm_year = 127; fin_tm.tm_mon = 0; fin_tm.tm_mday = 5; fin_tm.tm_yday = 4; fin_tm.tm_wday = 2;
        ui_page_home_finish_clock_text(&now_tm, &fin_tm, 189 * 3600, c, sizeof(c));
        TEST_CHECK(strcmp(c, "Tue 5 Jan") == 0, "L10: more than 5 days ahead names the date, never a bare clock");
        TEST_CHECK(ui_page_home_finish_clock_text(&now_tm, &fin_tm, -1, c, sizeof(c)) == 0 && c[0] == '\0', "unknown remaining: no clock");
        TEST_CHECK(ui_page_home_finish_clock_text(NULL, &fin_tm, 10, c, sizeof(c)) == 0 && c[0] == '\0', "no clock set: no time");
        /* The longest lines the Home progress label can show must fit its width (464 px page content, 3 px padding each side, 6 px margin), kerning not counted. */
        ui_page_home_progress_text_ex(47u * 3600u + 59u * 60u, 47 * 3600 + 59 * 60, "Wed 12:59 AM", false, t, sizeof(t));
        TEST_CHECK(font14_text_px(t) <= 464 - 6 - 6, "L10: the longest progress line with a weekday fits one line");
        ui_page_home_progress_text_ex(47u * 3600u + 59u * 60u, 47 * 3600 + 59 * 60, "Wed 28 Dec", false, t, sizeof(t));
        TEST_CHECK(font14_text_px(t) <= 464 - 6 - 6, "L10: the longest progress line with a date fits one line");
        ui_page_home_progress_text_ex(3u * 3600u, 25 * 3600, "Tue 10:43 AM", false, t, sizeof(t));
        TEST_CHECK(strcmp(t, "3 h elapsed, 25 h left, done Tue 10:43 AM") == 0, "L10: a day-named finish reads \"done Tue 10:43 AM\"");
        ui_page_home_progress_text_ex(3u * 3600u + 43u * 60u, 13 * 3600 + 8 * 60, "Wed 12:36 AM", true, t, sizeof(t));
        TEST_CHECK(font14_text_px(t) <= 464 - 6 - 6, "L10: an autotune that ends after midnight and may end sooner fits one line");
        ui_page_home_format_lag_span(45.0f, c, sizeof(c));
        TEST_CHECK(strcmp(c, "45 s") == 0, "L9: a lag under a minute keeps seconds");
        ui_page_home_format_lag_span(7200.0f, c, sizeof(c));
        TEST_CHECK(strcmp(c, "2 h") == 0, "L9: a lag of 7200 s reads 2 h, never 7200s");
        ui_page_home_format_lag_span(5400.0f, c, sizeof(c));
        TEST_CHECK(strcmp(c, "1 h 30 min") == 0, "L9: a lag of 90 min reads 1 h 30 min");
        ui_page_home_format_plan_time(45u * 60u, c, sizeof(c));
        TEST_CHECK(strcmp(c, "45:00") == 0, "L9: under an hour keeps M:SS");
        ui_page_home_format_plan_time(452u * 60u, c, sizeof(c));
        TEST_CHECK(strcmp(c, "7 h 32 min") == 0, "L9: 452 minutes is 7 h 32 min, never 452:00");
        ui_page_home_format_plan_time(3600u, c, sizeof(c));
        TEST_CHECK(strcmp(c, "1 h") == 0, "L9: exactly an hour");
    }

    TEST_SECTION("ui_page_home_graph: kiln average with drop-outs, one zone, none valid");
    {
        float v[3] = {800.0f, 810.0f, 790.0f};
        CHECK_FIN_NEAR(ui_page_home_kiln_mean(v, 0x7, 3), 800.0f, 0.01f, "three zones: mean");
        v[1] = NAN;
        CHECK_FIN_NEAR(ui_page_home_kiln_mean(v, 0x7, 3), 795.0f, 0.01f, "a NAN zone is skipped, not counted as 0");
        CHECK_FIN_NEAR(ui_page_home_kiln_mean(v, 0x1, 3), 800.0f, 0.01f, "one zone in the run: that zone");
        CHECK_FIN_NEAR(ui_page_home_kiln_mean(v, 0x5, 3), 795.0f, 0.01f, "mask leaves zone 1 out");
        TEST_CHECK(isnan(ui_page_home_kiln_mean(v, 0x2, 3)), "only zone in mask invalid -> gap");
        TEST_CHECK(isnan(ui_page_home_kiln_mean(v, 0x0, 3)), "empty mask -> gap");
        float w[3] = {NAN, NAN, NAN};
        TEST_CHECK(isnan(ui_page_home_kiln_mean(w, 0x7, 3)), "no valid zone -> gap");
        v[1] = 810.0f;
        v[2] = 1.0e9f;
        TEST_CHECK(ui_page_home_kiln_mean(v, 0x7, 3) > 1.0e8f, "no clamping of real data");
    }

    TEST_SECTION("ui_page_home_graph: the average curve reaches now");
    {
        // 12 h axis, 120 points: a bucket is ~362 s; now = 3 h 43 min.
        float horizon = 43200.0f, now = 13380.0f;
        size_t n = 120, k = ui_page_home_now_bucket_index(horizon, now, n);
        TEST_CHECK(k == 37, "now bucket is the nearest one");
        CHECK_FIN_NEAR(ui_page_home_actual_bucket(k, k, 800.0f, 812.5f), 812.5f, 0.001f, "now bucket takes the live average");
        CHECK_FIN_NEAR(ui_page_home_actual_bucket(k, k, 800.0f, NAN), 800.0f, 0.001f, "no live value: the recorded one");
        TEST_CHECK(isnan(ui_page_home_actual_bucket(k, k, NAN, NAN)), "no value at all: gap");
        CHECK_FIN_NEAR(ui_page_home_actual_bucket(k - 1, k, 790.0f, 812.5f), 790.0f, 0.001f, "earlier bucket: recorded");
        TEST_CHECK(isnan(ui_page_home_actual_bucket(k + 1, k, 790.0f, 812.5f)), "nothing after now");
        float bucket = horizon / (float)(n - 1);
        TEST_CHECK(fabsf((float)k * bucket - now) <= bucket / 2.0f + 0.01f, "curve end is within half a bucket of now");
    }

    TEST_SECTION("ui_page_home_graph: the plan's dashes are left-out points");
    {
        const size_t n = 120;
        size_t gaps = 0;
        for (size_t i = 0; i < n; i++) {
            if (!ui_page_home_plan_dash_gap(i, n)) {
                continue;
            }
            gaps++;
            TEST_CHECK(i >= 2 && i <= n - 3, "the first two and the last two points are always drawn");
            TEST_CHECK(!ui_page_home_plan_dash_gap(i - 1, n) && !ui_page_home_plan_dash_gap(i + 1, n) &&
                           !ui_page_home_plan_dash_gap(i - 2, n) && !ui_page_home_plan_dash_gap(i + 2, n),
                       "never two gaps with less than a line piece between them");
            TEST_CHECK(!ui_page_home_plan_dash_gap(i, i), "the now bucket is never left out");
        }
        TEST_CHECK(gaps == 24, "one point in five is left out");
    }

    TEST_SECTION("ui_page_home_graph: plan still to come, joined to the past without a jump");
    {
        // Past: 300 C/h ramp already ran for 1 h and a ramp lock stalled the setpoint at 450 C; the table says 600 C
        // at 300 C/h, hold 60 min, then ramp to 1000 C at 200 C/h.
        profile_segment_t segs[3];
        memset(segs, 0, sizeof(segs));
        segs[0].target_c = 600.0f; segs[0].ramp_c_per_hr = 300.0f; segs[0].dwell_min = 60;
        segs[1].target_c = 1000.0f; segs[1].ramp_c_per_hr = 200.0f; segs[1].dwell_min = 0;
        profile_plan_point_t r[8];
        size_t rn = profile_plan_remaining(segs, 2, 0, false, 450.0f, 0.0f, r, 8);
        TEST_CHECK(rn == 4, "start, ramp end, hold end, ramp end");
        CHECK_FIN_NEAR(r[0].t, 0.0f, 0.001f, "starts at now");
        CHECK_FIN_NEAR(r[0].c, 450.0f, 0.001f, "starts at the present setpoint");
        CHECK_FIN_NEAR(r[1].t, 1800.0f, 0.01f, "150 C left at 300 C/h = 30 min");
        CHECK_FIN_NEAR(r[2].t, 1800.0f + 3600.0f, 0.01f, "then the 60 min hold");
        CHECK_FIN_NEAR(r[3].t, 1800.0f + 3600.0f + 7200.0f, 0.01f, "then 400 C at 200 C/h");
        // join: now bucket 10 at t=3600; value there is the present setpoint, next bucket starts from it.
        float v_now = ui_page_home_plan_joined(10, 10, 3600.0f, 3590.0f, 440.0f, NAN, 450.0f, r, rn);
        float v_next = ui_page_home_plan_joined(11, 10, 3960.0f, 3590.0f, NAN, NAN, 450.0f, r, rn);
        CHECK_FIN_NEAR(v_now, 450.0f, 0.001f, "now bucket = present setpoint");
        CHECK_FIN_NEAR(v_next, 450.0f + 300.0f * 370.0f / 3600.0f, 0.01f, "exactly the rate times the time after now");
        CHECK_FIN_NEAR(ui_page_home_plan_joined(5, 10, 1800.0f, 3590.0f, 400.0f, 123.0f, 450.0f, r, rn), 400.0f, 0.001f,
                        "past bucket: the commanded setpoint");
        CHECK_FIN_NEAR(ui_page_home_plan_joined(5, 10, 1800.0f, 3590.0f, NAN, 123.0f, 450.0f, r, rn), 123.0f, 0.001f,
                        "past bucket the ring lost: the fallback");
        TEST_CHECK(isnan(ui_page_home_plan_joined(5, 10, 1800.0f, 3590.0f, NAN, NAN, 450.0f, r, rn)), "no fallback: gap");
        TEST_CHECK(isnan(ui_page_home_plan_joined(11, 10, 3.0e6f, 3590.0f, NAN, NAN, 450.0f, r, rn)), "beyond the plan: nothing");
        // paused / ramp lock: same setpoint at now, so the same rest -> no jump between ticks.
        profile_plan_point_t r2[8];
        size_t rn2 = profile_plan_remaining(segs, 2, 0, false, 450.0f, 0.0f, r2, 8);
        TEST_CHECK(rn2 == rn && r2[1].t == r[1].t, "a held setpoint gives the same plan next tick (relative times)");
        // dwelling: only the remaining hold, then the next ramp
        size_t rd = profile_plan_remaining(segs, 2, 0, true, 600.0f, 1200.0f, r, 8);
        TEST_CHECK(rd == 3, "dwelling: start, hold end, ramp end");
        CHECK_FIN_NEAR(r[1].t, 1200.0f, 0.01f, "remaining hold only");
        CHECK_FIN_NEAR(r[1].c, 600.0f, 0.001f, "hold level");
        CHECK_FIN_NEAR(r[2].t, 1200.0f + 7200.0f, 0.01f, "then the next ramp from the hold level");
        // changed segment: the rate was rewritten during the run (autotune); the plan from now uses the new rate only.
        segs[0].ramp_c_per_hr = 600.0f;
        rn = profile_plan_remaining(segs, 2, 0, false, 450.0f, 0.0f, r, 8);
        CHECK_FIN_NEAR(r[1].t, 900.0f, 0.01f, "new rate applies from now; nothing before now is re-walked");
        // open-ended dwell (all-zones autotune): the plan stops at the hold point
        segs[0].dwell_min = PROFILE_EXEC_AT_OPEN_DWELL_MIN;
        rn = profile_plan_remaining(segs, 2, 0, false, 450.0f, 0.0f, r, 8);
        TEST_CHECK(rn == 2, "open dwell ends the plan after the ramp");
        // one point of room: no overrun
        TEST_CHECK(profile_plan_remaining(segs, 2, 0, false, 450.0f, 0.0f, r, 1) == 1, "cap respected");
        TEST_CHECK(profile_plan_remaining(segs, 2, 0, false, NAN, 0.0f, r, 8) == 0, "no present setpoint: no plan");
        TEST_CHECK(profile_plan_remaining(segs, 2, 2, false, 450.0f, 0.0f, r, 8) == 1, "past the last segment: just the point");
        // PAUSEFIX: a hold whose setpoint is still climbing back after a resume: the climb (at the segment's own rate) comes before the rest of the dwell
        segs[0].dwell_min = 20; segs[0].target_c = 600.0f; segs[0].ramp_c_per_hr = 300.0f;
        float tot = 0.0f; bool known = false;
        (void)profile_plan_remaining_ex(segs, 2, 0, true, 600.0f, 1200.0f, NULL, 0, &tot, &known);
        CHECK_FIN_NEAR(tot, 1200.0f + 7200.0f, 0.5f, "PAUSEFIX: at the hold, the dwell and then the next ramp only (unchanged)");
        (void)profile_plan_remaining_ex(segs, 2, 0, true, 550.0f, 1200.0f, NULL, 0, &tot, &known);
        CHECK_FIN_NEAR(tot, 1200.0f + 7200.0f + 600.0f, 0.5f, "PAUSEFIX: 50 C under the hold at 300 C/h adds the 10 min climb");
        rn = profile_plan_remaining(segs, 2, 0, true, 550.0f, 1200.0f, r, 8);
        TEST_CHECK(rn == 4 && r[1].c == 600.0f, "PAUSEFIX: the plan line shows the climb to the hold first");
        // PAUSEFIX round 2 (LOW): a rate-0 hold climbs back at the executor's fallback rate (100 C/h): 50 C under it adds 30 min
        segs[0].ramp_c_per_hr = 0.0f;
        (void)profile_plan_remaining_ex(segs, 2, 0, true, 550.0f, 1200.0f, NULL, 0, &tot, &known);
        CHECK_FIN_NEAR(tot, 1200.0f + 1800.0f + 7200.0f, 0.5f, "PAUSEFIX: a rate-0 hold 50 C under its target adds the 30 min climb at the fallback rate");
        // PAUSEFIX r3 (LOW): the executor's own climb rate (lowest stored maximum ramp of the driving zones) is used when given: 50 C at 360 C/h is 10 min, not 30
        (void)profile_plan_remaining_rate(segs, 2, 0, true, 550.0f, 1200.0f, NULL, 0, &tot, &known, 360.0f);
        CHECK_FIN_NEAR(tot, 1200.0f + 500.0f + 7200.0f, 0.5f, "PAUSEFIX r3: a rate-0 hold climbs back at the executor's rate (360 C/h): 50 C add 500 s");
        (void)profile_plan_remaining_rate(segs, 2, 0, true, 550.0f, 1200.0f, NULL, 0, &tot, &known, 0.0f);
        CHECK_FIN_NEAR(tot, 1200.0f + 1800.0f + 7200.0f, 0.5f, "PAUSEFIX r3: no executor rate given: the 100 C/h fallback as before");
        segs[0].ramp_c_per_hr = 300.0f;
    }

    TEST_SECTION("ui_page_home_graph: idle with history, and a run longer than its plan");
    {
        // Idle with history: no plan at all, every bucket shows the recorded average.
        CHECK_FIN_NEAR(ui_page_home_actual_bucket(3, 120, 500.0f, NAN), 500.0f, 0.001f, "idle: now index beyond the buckets keeps all");
        TEST_CHECK(isnan(ui_page_home_actual_bucket(3, 120, NAN, NAN)), "idle: a gap stays a gap");
        // A run longer than its plan: the remaining plan has one point (past the end), the axis follows the run.
        profile_segment_t seg;
        memset(&seg, 0, sizeof(seg));
        seg.target_c = 1000.0f; seg.ramp_c_per_hr = 100.0f;
        profile_plan_point_t r[4];
        size_t rn = profile_plan_remaining(&seg, 1, 0, true, 1000.0f, 0.0f, r, 4);
        TEST_CHECK(rn == 1, "hold over: only the present point");
        TEST_CHECK(isnan(ui_page_home_plan_joined(11, 10, 3960.0f, 3590.0f, NAN, NAN, 1000.0f, r, rn)),
                   "nothing is planned after the plan has ended (no invented tail)");
    }
    TEST_SECTION("LCDIDLE: the whole-firing kiln temperature log (kiln_temp_log.h)");
    {
        static int16_t tb[KTL_SLOTS], sb[KTL_SLOTS];
        ktl_t k;
        ktl_init(&k, tb, sb);
        TEST_CHECK(isnan(ktl_temp_at(&k, 0.0f)), "no epoch: nothing, not zero");
        TEST_CHECK(!ktl_due(&k, 100u), "no epoch: nothing is due");
        ktl_start(&k, 1000u, KTL_FIRING);
        TEST_CHECK(ktl_due(&k, 1000u), "a fresh epoch is due at its own start");
        ktl_push(&k, 1000u, 20.0f, 25.0f);
        TEST_CHECK(!ktl_due(&k, 1029u) && ktl_due(&k, 1030u), "the next entry is owed 30 s later");
        ktl_push(&k, 1030u, 21.0f, NAN);
        CHECK_FIN_NEAR(ktl_temp_at(&k, 0.0f), 20.0f, 0.051f, "value at its own entry");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 15.0f), 20.5f, 0.051f, "linear between two entries");
        CHECK_FIN_NEAR(ktl_set_at(&k, 0.0f), 25.0f, 0.051f, "setpoint stored beside the temperature");
        TEST_CHECK(isnan(ktl_set_at(&k, 30.0f)), "no run: the setpoint is a gap");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 45.0f), 21.0f, 0.051f, "the newest value holds for one interval");
        TEST_CHECK(isnan(ktl_temp_at(&k, 70.0f)), "and no longer");
        TEST_CHECK(isnan(ktl_temp_at(&k, -1.0f)), "before the start: nothing");

        /* a gap is a break, never bridged; a stalled feeder leaves gaps, not skipped entries */
        ktl_start(&k, 0u, KTL_FIRING);
        ktl_push(&k, 0u, 100.0f, NAN);
        ktl_push(&k, 30u, NAN, NAN);
        ktl_push(&k, 60u, 120.0f, NAN);
        TEST_CHECK(isnan(ktl_temp_at(&k, 30.0f)) && isnan(ktl_temp_at(&k, 40.0f)) && isnan(ktl_temp_at(&k, 20.0f)), "the gap and the points nearer it are gaps (the curve breaks)");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 50.0f), 120.0f, 0.051f, "a point nearer a valid neighbour takes that neighbour");
        ktl_start(&k, 0u, KTL_FIRING);
        ktl_push(&k, 0u, 50.0f, NAN);
        ktl_push(&k, 300u, 60.0f, NAN);           /* entries 1..9 missed */
        TEST_CHECK(k.count == 11u && isnan(ktl_temp_at(&k, 150.0f)), "missed entries are gaps in their own slots");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 300.0f), 60.0f, 0.051f, "and the entry after them is intact");

        /* buffer halving: whole firing kept, interval doubled, short peaks survive */
        ktl_start(&k, 0u, KTL_FIRING);
        uint32_t t = 0;
        for (uint32_t m = 0; m < KTL_SLOTS; m++, t += 30u) ktl_push(&k, t, 20.0f + (float)m * 0.1f + ((m == 301u) ? 5.0f : 0.0f), 10.0f);
        TEST_CHECK(k.count == KTL_SLOTS && k.interval_s == 30u, "full at 720 entries, 30 s apart (6 h)");
        ktl_push(&k, t, 20.0f + 72.0f, 10.0f);
        TEST_CHECK(k.interval_s == 60u && k.count == KTL_SLOTS / 2u + 1u, "one more entry halves the buffer and doubles the interval");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 0.0f), 20.1f, 0.051f, "the start of the firing is still there after halving (max of the first pair)");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 150.0f * 60.0f), 20.0f + 301.0f * 0.1f + 5.0f, 0.051f, "the spike's pair holds its maximum exactly");

        /* L5: a later short peak survives exactly at every interval (a sample every 30 s, the largest per slot, with its own setpoint) */
        ktl_start(&k, 0u, KTL_FIRING);
        for (uint32_t sec = 0; sec < 25u * 3600u; sec += 30u) {
            const float peak = (sec == 24u * 3600u + 90u) ? 900.0f : 500.0f; /* a 30 s peak at 24 h 1.5 min, long after the interval is 120 s */
            if (ktl_due(&k, sec)) ktl_push(&k, sec, peak, peak + 1.0f);
        }
        TEST_CHECK(k.interval_s >= 120u, "25 h: the interval is 120 s or more");
        float pk = 0.0f, pks = 0.0f;
        for (uint32_t i = 0; i < k.count; i++) { const float v = ktl_unpack(k.temp_dc[i]); if (v > pk) { pk = v; pks = ktl_unpack(k.set_dc[i]); } }
        CHECK_FIN_NEAR(pk, 900.0f, 0.051f, "the 30 s peak at 24 h is stored exactly, whatever the phase of its slot");
        CHECK_FIN_NEAR(pks, 901.0f, 0.051f, "with the setpoint of that same moment");
        /* the sample grid does not drift, a missed sample is skipped on it, an early push does not move it */
        ktl_start(&k, 100u, KTL_FIRING);
        ktl_push(&k, 100u, 1.0f, NAN);
        TEST_CHECK(!ktl_due(&k, 129u) && ktl_due(&k, 130u), "next sample on the 30 s grid");
        ktl_push(&k, 131u, 2.0f, NAN);
        TEST_CHECK(!ktl_due(&k, 159u) && ktl_due(&k, 160u), "a push a second late: the grid stays at 160, no drift");
        ktl_push(&k, 400u, 3.0f, NAN);
        TEST_CHECK(!ktl_due(&k, 405u) && ktl_due(&k, 430u), "after a stall the next sample is on the grid again");
        /* merge: a gap loses to a reading, the larger reading keeps its own setpoint */
        {
            int16_t t = KTL_GAP, s = ktl_pack(5.0f);
            ktl_merge(&t, &s, ktl_pack(20.0f), ktl_pack(7.0f));
            TEST_CHECK(t == ktl_pack(20.0f) && s == ktl_pack(7.0f), "a reading replaces a gap, with its setpoint");
            ktl_merge(&t, &s, ktl_pack(10.0f), ktl_pack(99.0f));
            TEST_CHECK(t == ktl_pack(20.0f) && s == ktl_pack(7.0f), "a smaller reading changes nothing");
            ktl_merge(&t, &s, KTL_GAP, ktl_pack(99.0f));
            TEST_CHECK(t == ktl_pack(20.0f) && s == ktl_pack(7.0f), "a gap changes nothing");
        }

        /* a 30 h run: never cut, start kept, memory fixed */
        ktl_start(&k, 7000u, KTL_FIRING);
        const uint32_t run_start = 7000u;
        for (uint32_t sec = 0; sec <= 30u * 3600u; sec += 30u) {
            if (ktl_due(&k, run_start + sec)) ktl_push(&k, run_start + sec, 20.0f + (float)sec / 100.0f, 25.0f + (float)sec / 100.0f);
        }
        TEST_CHECK(k.count <= KTL_SLOTS && k.interval_s >= 240u, "30 h in 720 entries: the interval grew to 240 s");
        TEST_CHECK(ktl_covered_s(&k) >= 30u * 3600u - k.interval_s - 30u, "the log covers the whole 30 h");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 0.0f), 20.0f + 0.0f, 0.2f + 2.4f, "30 h run: the kiln curve still starts at the start (not the last 5 h 20 min)");
        CHECK_FIN_NEAR(ktl_set_at(&k, 0.0f), 25.0f, 2.6f, "30 h run: the commanded setpoint still starts at the start");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 5.0f * 3600.0f), 20.0f + 180.0f, 2.6f, "30 h run: 5 h in");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 29.0f * 3600.0f), 20.0f + 1044.0f, 2.6f, "30 h run: 29 h in");

        /* cooling is appended after the run ends, closes below 60 C, and only a new start clears it */
        ktl_start(&k, 0u, KTL_FIRING);
        ktl_push(&k, 0u, 20.0f, 20.0f);
        ktl_push(&k, 30u, 500.0f, 500.0f);
        ktl_note_cooling(&k, true, 500.0f);
        TEST_CHECK(!k.closed, "a live run never closes the log");
        ktl_note_cooling(&k, false, 400.0f);
        TEST_CHECK(!k.closed && ktl_due(&k, 60u), "after the run, above 60 C: the cooling keeps being added");
        ktl_push(&k, 60u, 400.0f, NAN);
        CHECK_FIN_NEAR(ktl_temp_at(&k, 60.0f), 400.0f, 0.051f, "cooling entry is appended");
        TEST_CHECK(isnan(ktl_set_at(&k, 60.0f)), "no setpoint is commanded after the run");
        ktl_note_cooling(&k, false, 61.0f);
        TEST_CHECK(!k.closed, "61 C: still open");
        ktl_note_cooling(&k, false, 59.9f);
        TEST_CHECK(k.closed && !ktl_due(&k, 100000u), "below 60 C the log closes and nothing more is added");
        uint32_t cnt = k.count;
        ktl_push(&k, 90u, 30.0f, NAN);
        TEST_CHECK(k.count == cnt, "a closed log ignores pushes");
        CHECK_FIN_NEAR(ktl_temp_at(&k, 0.0f), 20.0f, 0.051f, "the finished firing is still whole");
        ktl_start(&k, 5000u, KTL_FIRING);
        TEST_CHECK(!k.closed && k.count == 0u && isnan(ktl_temp_at(&k, 0.0f)), "only a new start clears it");
        ktl_start(&k, 0u, KTL_LIVE);
        ktl_push(&k, 0u, 30.0f, NAN);
        ktl_note_cooling(&k, false, 25.0f);
        TEST_CHECK(!k.closed, "the live-since-restart log never closes");
    }

    TEST_SECTION("LCDIDLE: mode and axis");
    {
        int32_t lo, hi;
        /* the graph that was on the panel: a curve of 1734..1752 F must not fill the screen */
        ui_page_home_idle_y_axis_range(1734.0f, 1752.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
        TEST_CHECK(hi - lo >= 100, "ripple of 18 F: the axis spans at least 100 F");
        TEST_CHECK(lo <= 1734 && hi >= 1752, "and still holds the data");
        TEST_CHECK(((hi - lo) % 5) == 0 && (lo % 5) == 0, "five whole equal steps, round bounds");
        ui_page_home_idle_y_axis_range(620.0f, 620.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
        TEST_CHECK(hi - lo == 100 && lo <= 620 && hi >= 620, "flat 620 F: exactly 100 F");
        ui_page_home_idle_y_axis_range(20.0f, 21.0f, 0.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_C, &lo, &hi);
        TEST_CHECK(hi - lo >= 55 && lo >= 0, "room temperature in C: at least 55 C, not below freezing");
        ui_page_home_idle_y_axis_range(20.0f, 1100.0f, 0.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_C, &lo, &hi);
        TEST_CHECK(lo <= 20 && hi >= 1100 && ((hi - lo) % 5) == 0, "a full firing's span is covered with round steps");
        ui_page_home_idle_y_axis_range(-40.0f, -30.0f, 0.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_C, &lo, &hi);
        TEST_CHECK(lo <= -40 && hi >= -30, "a genuine sub-zero reading is not clamped off the plot");
        /* L2: round steps in the displayed unit, a freezing floor starts the axis at zero, one rule for the run view and the after view */
        ui_page_home_idle_y_axis_range(77.0f, 1100.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
        TEST_CHECK(lo == 0 && hi == 1250 && ((hi - lo) % 250) == 0, "a 1100 F span: 0 to 1250 in steps of 250 (not 32 to 2532)");
        ui_page_home_idle_y_axis_range(70.0f, 2450.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
        TEST_CHECK(lo == 0 && hi == 2500, "a cone 6 span in F: 0 to 2500");
        ui_page_home_idle_y_axis_range(25.0f, 1222.0f, 0.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_C, &lo, &hi);
        TEST_CHECK(lo == 0 && hi == 1250, "a cone 6 span in C: 0 to 1250, more than half the height used");
        ui_page_home_idle_y_axis_range(40.0f, 1000.0f, 0.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_C, &lo, &hi);
        TEST_CHECK(lo == 0 && hi == 1000, "40 to 1000 C: 0 to 1000");
        ui_page_home_idle_y_axis_range(20.0f, 1500.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
        TEST_CHECK(lo == 0 && hi == 1500, "a step of 300 exists: 0 to 1500");
        ui_page_home_idle_y_axis_range(100.0f, 1900.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
        TEST_CHECK(lo == 0 && hi == 2000, "a step of 400 exists: 0 to 2000");
        for (int d = 20; d <= 2400; d += 7) { /* the data is always inside, in five equal round steps */
            ui_page_home_idle_y_axis_range((float)d, (float)d + 60.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, &lo, &hi);
            if (lo > d || hi < d + 60 || ((hi - lo) % 5) != 0) { TEST_CHECK(false, "data inside the axis, five equal steps"); break; }
        }
        {
            int32_t a_lo, a_hi, b_lo, b_hi;
            ui_page_home_whole_y_axis_range(20.0f, 1200.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, false, 0, 0, &a_lo, &a_hi);
            ui_page_home_whole_y_axis_range(30.0f, 150.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, true, a_lo, a_hi, &b_lo, &b_hi);
            TEST_CHECK(b_lo <= a_lo && b_hi >= a_hi, "the held axis never shrinks (the end of a run does not jump the scale)");
            ui_page_home_whole_y_axis_range(30.0f, 150.0f, 32.0f, UI_PAGE_HOME_IDLE_MIN_SPAN_F, false, 0, 0, &b_lo, &b_hi);
            TEST_CHECK(b_hi < a_hi, "control: without the hold it would");
        }
        TEST_CHECK_NEAR(ui_page_home_horizon_round_s(1.0f), 30.0f, 0.01f, "horizon: a second rounds up to 30 s");
        TEST_CHECK_NEAR(ui_page_home_horizon_round_s(30.0f), 30.0f, 0.01f, "horizon: exact 30 s stays");
        TEST_CHECK_NEAR(ui_page_home_horizon_round_s(31.0f), 60.0f, 0.01f, "horizon: 31 s rounds up to 60 s");
        TEST_CHECK_NEAR(ui_page_home_horizon_round_s(0.0f), 30.0f, 0.01f, "horizon: nothing is one step");
        TEST_CHECK(UI_PAGE_HOME_IDLE_MIN_SPAN_F >= 100.0f && UI_PAGE_HOME_IDLE_MIN_SPAN_C >= 55.0f, "the minimum span is 100 F / 55 C");

        TEST_CHECK(ui_page_home_graph_mode(true, false) == UI_HOME_GRAPH_RUN, "RUNNING/PAUSED: the run view with the plan");
        TEST_CHECK(ui_page_home_graph_mode(true, true) == UI_HOME_GRAPH_RUN, "a run is a run even with the autotune flag up");
        TEST_CHECK(ui_page_home_graph_mode(false, true) == UI_HOME_GRAPH_RELAY, "relay phase (executor idle, autotune heating): its own whole-firing view, never the quiet one");
        TEST_CHECK(ui_page_home_graph_mode(false, false) == UI_HOME_GRAPH_AFTER, "nothing live: the finished firing stays (log view), not the executor's leftover ring");
    }
    TEST_SECTION("WEBGRAPH-C: the per-zone rows of the whole-firing log (merge rules, halving, 24 h and 48 h)");
    {
        static int16_t tb[KTL_SLOTS], sb[KTL_SLOTS];
        static ktl_row_t rb[KTL_SLOTS];
        ktl_t k;
        ktl_init_rows(&k, tb, sb, rb);
        ktl_row_t a, b;
        /* mean duty with uneven fill: a slot that is the mean of 3 windows (30 %) merged with a slot of 1 window (70 %) is 40 %, not 50 % */
        ktl_row_clear(&a); ktl_row_clear(&b);
        a.duty[0] = 30; a.w[0] = 3; b.duty[0] = 70; b.w[0] = 1;
        ktl_row_merge(&a, &b, false);
        TEST_CHECK(a.duty[0] == 40 && a.w[0] == 4, "mean duty weights each half by the windows it holds (30 x3 + 70 x1 -> 40)");
        ktl_row_clear(&a); ktl_row_clear(&b);
        a.duty[0] = 100; a.w[0] = 1;
        ktl_row_merge(&a, &b, false); /* the other half is a missed slot: no duty, no weight */
        TEST_CHECK(a.duty[0] == 100 && a.w[0] == 1, "a half with no duty changes nothing");
        ktl_row_clear(&a); ktl_row_clear(&b);
        b.duty[1] = 55; b.w[1] = 2;
        ktl_row_merge(&a, &b, false);
        TEST_CHECK(a.duty[1] == 55 && a.w[1] == 2 && a.duty[0] == KTL_DUTY_NONE, "an empty older half takes the newer duty");
        /* guard: nonzero survives, the newer nonzero wins, zero never erases */
        ktl_row_clear(&a); ktl_row_clear(&b);
        a.guard[0] = 3; a.guard[1] = 4; b.guard[1] = 6; b.guard[2] = 0;
        ktl_row_merge(&a, &b, false);
        TEST_CHECK(a.guard[0] == 3 && a.guard[1] == 6 && a.guard[2] == 0, "guard: a nonzero code survives a merge, the newer nonzero one wins");
        /* phase: the later wins, a missed slot does not erase it */
        ktl_row_clear(&a); ktl_row_clear(&b);
        a.phase = KTL_PH_FIRING; b.phase = KTL_PH_COOLING;
        ktl_row_merge(&a, &b, false);
        TEST_CHECK(a.phase == KTL_PH_COOLING, "phase: a slot spanning two phases keeps the later");
        ktl_row_clear(&b);
        ktl_row_merge(&a, &b, false);
        TEST_CHECK(a.phase == KTL_PH_COOLING, "phase: a missed slot (no sample) changes nothing");
        /* temperature row: the moment of the kiln maximum; a gap loses; two gaps keep the larger setpoint */
        {
            int16_t t = ktl_pack(100.0f), s = ktl_pack(110.0f);
            ktl_row_clear(&a); ktl_row_clear(&b);
            a.z_dc[0] = ktl_pack(90.0f); a.z_dc[1] = ktl_pack(110.0f); a.zmask = 3;
            b.z_dc[0] = ktl_pack(120.0f); b.z_dc[1] = ktl_pack(80.0f); b.zmask = 7;
            ktl_merge_row(&t, &s, &a, ktl_pack(100.0f), ktl_pack(111.0f), &b); /* equal kiln value: the older row stays */
            TEST_CHECK(a.z_dc[0] == ktl_pack(90.0f) && a.zmask == 3, "equal maxima: the older row stays");
            ktl_merge_row(&t, &s, &a, ktl_pack(101.0f), ktl_pack(112.0f), &b);
            TEST_CHECK(t == ktl_pack(101.0f) && a.z_dc[0] == ktl_pack(120.0f) && a.z_dc[1] == ktl_pack(80.0f) && a.zmask == 7 && s == ktl_pack(112.0f),
                       "the row of the larger kiln value wins as a whole (temperatures, mask, setpoint)");
            ktl_row_clear(&b); b.z_dc[0] = KTL_GAP;
            ktl_merge_row(&t, &s, &a, KTL_GAP, ktl_pack(500.0f), &b);
            TEST_CHECK(a.z_dc[0] == ktl_pack(120.0f), "a gap sample never replaces the row");
            int16_t t2 = KTL_GAP, s2 = ktl_pack(5.0f);
            ktl_row_clear(&a); ktl_row_clear(&b);
            ktl_merge_row(&t2, &s2, &a, KTL_GAP, ktl_pack(9.0f), &b);
            TEST_CHECK(t2 == KTL_GAP && s2 == ktl_pack(9.0f) && a.z_dc[0] == KTL_GAP, "two gaps stay a gap row, the larger setpoint");
        }
        /* 24 h and 48 h firings, one 30 s peak with its own row, a guard code and a phase change near the end */
        for (int day2 = 0; day2 < 2; day2++) {
            const uint32_t total = (day2 ? 48u : 24u) * 3600u, peak_at = total - 7200u + 90u;
            ktl_start(&k, 500u, KTL_FIRING);
            for (uint32_t sec = 0; sec < total; sec += 30u) {
                if (!ktl_due(&k, 500u + sec)) continue;
                ktl_row_t r;
                ktl_row_clear(&r);
                const bool peak = (sec == peak_at), early = (sec == 3630u); /* M2: a second peak at about 1 h goes through every halving */
                const float tk = peak ? 1000.0f : early ? 900.0f : 500.0f;
                r.z_dc[0] = ktl_pack(tk); r.z_dc[1] = ktl_pack(peak ? 940.0f : early ? 860.0f : 480.0f); r.zmask = 3;
                r.duty[0] = (uint8_t)(peak ? 90u : early ? 70u : 10u); r.w[0] = 1; r.guard[1] = peak ? 5u : early ? 7u : 0u;
                r.phase = (sec + 1800u >= total) ? KTL_PH_COOLING : KTL_PH_FIRING;
                ktl_push_row(&k, 500u + sec, tk, 700.0f, &r);
            }
            TEST_CHECK(k.interval_s == (day2 ? 240u : 120u) && k.count <= KTL_SLOTS, day2 ? "48 h: 240 s slots" : "24 h: 120 s slots");
            uint32_t pi = 0;
            for (uint32_t i = 0; i < k.count; i++) if (k.temp_dc[i] > k.temp_dc[pi]) pi = i;
            TEST_CHECK(k.temp_dc[pi] == ktl_pack(1000.0f) && k.row[pi].z_dc[0] == ktl_pack(1000.0f) && k.row[pi].z_dc[1] == ktl_pack(940.0f),
                       "the short peak survives with the temperatures of its own moment");
            TEST_CHECK(k.row[pi].guard[1] == 5u, "and its guard code");
            const uint32_t ws = k.interval_s / 30u;
            TEST_CHECK(k.row[pi].w[0] == ws && (int)k.row[pi].duty[0] >= (int)((90u + (ws - 1u) * 10u) / ws) - 1 && (int)k.row[pi].duty[0] <= (int)((90u + (ws - 1u) * 10u) / ws) + 1, "its duty is the mean over the slot, not the value at the peak");
            TEST_CHECK(k.row[0].phase == KTL_PH_FIRING && k.row[k.count - 1u].phase == KTL_PH_COOLING, "phases at the two ends");
            {   /* M2: the early peak (about 1 h, halved 3 or 4 times) keeps its row: temperatures, duty mean, guard */
                const uint32_t ei = 3630u / k.interval_s;
                TEST_CHECK(k.temp_dc[ei] == ktl_pack(900.0f) && k.row[ei].z_dc[0] == ktl_pack(900.0f) && k.row[ei].z_dc[1] == ktl_pack(860.0f) && k.row[ei].guard[1] == 7u,
                           "an early peak survives every halving with the temperatures and guard of its own moment");
                const int want = (int)((70u + (ws - 1u) * 10u) / ws);
                TEST_CHECK(k.row[ei].duty[0] != KTL_DUTY_NONE && (int)k.row[ei].duty[0] >= want - 1 && (int)k.row[ei].duty[0] <= want + 1, "and its duty mean");
            }
        }
        /* no rows: the same log still works and ktl_push leaves rows alone */
        ktl_init(&k, tb, sb);
        ktl_start(&k, 0u, KTL_FIRING);
        ktl_push(&k, 0u, 50.0f, 60.0f);
        TEST_CHECK(k.count == 1u && k.row == NULL, "a log without row storage is unchanged");
        ktl_init_rows(&k, tb, sb, rb);
        ktl_start(&k, 0u, KTL_FIRING);
        const uint32_t s1 = k.seq;
        ktl_start(&k, 0u, KTL_FIRING);
        TEST_CHECK(k.seq == s1 + 1u, "every start counts a new epoch");
    }

    TEST_SECTION("ui_page_home_graph: LCDFIX one duration text, notices, refusal text, legend corner");
    {
        char b[64];
        /* 7: the home page's text and the cooling banner's are the same function */
        static const uint32_t secs[] = { 0u, 40u, 59u, 90u, 450u, 600u, 3570u, 3600u, 7200u, 8u * 3600u + 8u * 60u, 14u * 3600u + 5u * 60u, 23u * 3600u + 40u * 60u, 86400u + 25u * 60u, 143u * 3600u + 50u * 60u };
        for (size_t i = 0; i < sizeof(secs) / sizeof(secs[0]); i++) {
            char c[64];
            ui_page_home_format_hm_words(secs[i], b, sizeof(b));
            cooling_text_duration(secs[i], c, sizeof(c));
            TEST_CHECK(secs[i] == 0u ? strcmp(b, "0 min") == 0 : strcmp(b, c) == 0, "LCDFIX 7: the LCD duration text is cooling_text_duration() for every length");
        }
        ui_page_home_format_hm_words(2u * 3600u, b, sizeof(b));
        TEST_CHECK(strcmp(b, "2 h") == 0, "LCDFIX 7: a whole hour is '2 h' on the progress line as on the cooling banner (no '2 h 00 min')");
        ui_page_home_format_hm_words(8u * 3600u + 8u * 60u, b, sizeof(b));
        TEST_CHECK(strcmp(b, "8 h 8 min") == 0, "LCDFIX 7: minutes are not zero padded, as on the web");
        ui_page_home_format_plan_time(581u * 60u, b, sizeof(b));
        TEST_CHECK(strcmp(b, "9 h 41 min") == 0, "LCDFIX 3: the plan time of a 9 h 41 min plan");
        ui_page_home_format_lag_span(7200.0f, b, sizeof(b));
        TEST_CHECK(strcmp(b, "2 h") == 0, "LCDFIX 7: the lag span uses the same text");
        TEST_CHECK(ui_page_home_build_x_label(581.0f * 60.0f, true, b, sizeof(b)) && strstr(b, "581:00") == NULL && strstr(b, "9 h 41 min") != NULL, "LCDFIX 3: the x label of a 9 h 41 min plan has no 581:00");

        /* 5: the two new lines fit the strip (55 chars) and say the right thing */
        char t[96];
        TEST_CHECK(ui_page_home_safety_silent_text(false, 0, "C", t, sizeof(t)) == strlen(t) && strlen(t) <= 55 && strstr(t, "Safety processor not answering") == t, "LCDFIX 5: silent safety processor line, at most 55 characters");
        TEST_CHECK(ui_page_home_safety_silent_text(true, 1262, "F", t, sizeof(t)) == strlen(t) && strcmp(t, "Safety processor not answering. Cooling, 1262 F") == 0 && strlen(t) <= 55, "LCDFIX 5: while the kiln cools the one line says both, still at most 55 characters");
        TEST_CHECK(ui_page_home_setup_text(NULL, t, sizeof(t)) == strlen(t) && strlen(t) <= 55 && strstr(t, "Setup") != NULL && strstr(t, "web page") != NULL, "LCDFIX 5: first-setup line points to the web page, at most 55 characters");
        TEST_CHECK(ui_page_home_setup_text("192.168.100.100", t, sizeof(t)) == strlen(t) && strlen(t) <= 55 && strstr(t, "http://192.168.100.100/setup") != NULL, "WIZ-B L14: with an address the first-setup line names it, at most 55 characters");
        TEST_CHECK(ui_page_home_setup_text("", t, sizeof(t)) == strlen(t) && strstr(t, "web page") != NULL, "WIZ-B L14: an empty address keeps the web page line");
        TEST_CHECK(ui_page_home_safety_silent_text(false, 0, "C", NULL, 0) == 0 && ui_page_home_setup_text(NULL, NULL, 0) == 0, "LCDFIX 5: no buffer, no write");
        uint8_t ticks = 0;
        bool shown = false;
        for (unsigned i = 0; i < UI_PAGE_HOME_SAFETY_SILENT_TICKS - 1u; i++) shown = ui_page_home_safety_silent_visible(true, &ticks);
        TEST_CHECK(!shown, "LCDFIX 5: a link silent for fewer than the debounce ticks is not told (boot)");
        TEST_CHECK(ui_page_home_safety_silent_visible(true, &ticks), "LCDFIX 5: silent for the debounce ticks in a row: told");
        TEST_CHECK(ui_page_home_safety_silent_visible(true, &ticks), "LCDFIX 5: and it stays told");
        TEST_CHECK(!ui_page_home_safety_silent_visible(false, &ticks) && ticks == 0u && !ui_page_home_safety_silent_visible(true, &ticks), "LCDFIX 5: one fresh frame clears it and restarts the debounce");

        /* 6: refusal text */
        strcpy(t, "the safety processor tripped (S7 E-stop). Release the E-stop -- resume");
        ui_page_home_pause_resume_refusal_text(true, t, sizeof(t));
        TEST_CHECK(strstr(t, "S7 E-stop") != NULL, "LCDFIX 6: the executor's reason is shown as it is");
        t[0] = '\0';
        ui_page_home_pause_resume_refusal_text(true, t, sizeof(t));
        TEST_CHECK(strcmp(t, "The run changed. Nothing was resumed.") == 0, "LCDFIX 6: no reason: the run changed (resume)");
        t[0] = '\0';
        ui_page_home_pause_resume_refusal_text(false, t, sizeof(t));
        TEST_CHECK(strcmp(t, "The run changed. Nothing was paused.") == 0, "LCDFIX 6: no reason: the run changed (pause)");

        /* 4: legend corner */
        TEST_CHECK(ui_page_home_legend_use_top(false, false, false) == false, "LCDFIX 4: nothing in the way: bottom right as asked");
        TEST_CHECK(ui_page_home_legend_use_top(false, true, false) == true, "LCDFIX 4: the curve runs into the bottom right: top right");
        TEST_CHECK(ui_page_home_legend_use_top(false, true, true) == false, "LCDFIX 4: both corners hit: keep the asked one");
        TEST_CHECK(ui_page_home_legend_use_top(true, false, false) == true, "LCDFIX 4: a closed run keeps the top right");
        TEST_CHECK(ui_page_home_legend_use_top(true, false, true) == false && ui_page_home_legend_use_top(true, true, true) == true, "LCDFIX 4: a finished curve that reaches the top right moves the legend down; both hit keeps the asked one");
    }
}
