// Host tests for profile_feasibility_plan_curve() (App/drivers/control/profile_feasibility.c)
// -- the duration model backing /api/profile_exec's total_planned_s/
// elapsed_s/remaining_s and GET /api/profile_plan's polyline.
//
// Pure math, no zones_http.h getters involved (unlike profile_feasibility_
// segment()), so no stubs are needed here.
#include <string.h>

#include "test_common.h"

#include "../drivers/control/profile_feasibility.h"
#include "../drivers/control/profile_plan_remaining.h"
#include "../drivers/control/profile_executor.h"
#include "../drivers/http/profiles_http.h"

static profile_segment_t seg(float target_c, float ramp_c_per_hr, uint32_t dwell_min)
{
    profile_segment_t s;
    memset(&s, 0, sizeof(s));
    s.target_c = target_c;
    s.ramp_c_per_hr = ramp_c_per_hr;
    s.dwell_min = dwell_min;
    return s;
}

// A single ramp+dwell segment: 20C -> 1000C at 500C/hr (distance 980C, so
// 980/500 h = 7056s ramp), then a 30-minute dwell (1800s).
// Hand-checkable: 7056 + 1800 = 8856s.
static void test_plain_ramp_and_dwell(void)
{
    TEST_SECTION("plain ramp+dwell -- known total");
    profile_segment_t segs[1] = { seg(1000.0f, 500.0f, 30) };

    profile_plan_point_t points[8];
    size_t count = 0;
    int64_t total = profile_feasibility_plan_curve(segs, 1, 20.0f, points, 8, &count);

    TEST_CHECK(total == 8856, "plain ramp+dwell total should be 8856s (7056s ramp + 30min dwell)");
    TEST_CHECK(count == 3, "plain ramp+dwell should emit 3 points (start, ramp-end/dwell-start, dwell-end)");
    if (count == 3) {
        TEST_CHECK_NEAR(points[0].t, 0.0, 0.01, "point 0 t");
        TEST_CHECK_NEAR(points[0].c, 20.0, 0.01, "point 0 c (start_c)");
        TEST_CHECK_NEAR(points[1].t, 7056.0, 0.01, "point 1 t (ramp end, 980C @ 500C/hr)");
        TEST_CHECK_NEAR(points[1].c, 1000.0, 0.01, "point 1 c (segment target)");
        TEST_CHECK_NEAR(points[2].t, 8856.0, 0.01, "point 2 t (dwell end, +30min)");
        TEST_CHECK_NEAR(points[2].c, 1000.0, 0.01, "point 2 c (holds target through the dwell)");
    }
}

// A zero-ramp ("no rate constraint") segment must NOT silently contribute 0
// seconds as if that were a known answer -- it must make the whole total
// unknown (-1), the honesty rule this function exists to enforce.
static void test_zero_ramp_is_unknown_not_zero(void)
{
    TEST_SECTION("zero-ramp segment -- unknown total, not zero");
    profile_segment_t segs[1] = { seg(500.0f, 0.0f, 10) };

    int64_t total = profile_feasibility_plan_curve(segs, 1, 20.0f, NULL, 0, NULL);
    TEST_CHECK(total == -1, "a ramp_c_per_hr<=0 segment must report -1 (unknown), never 0");

    // Also true for a negative rate (same "no constraint" encoding).
    profile_segment_t segs_neg[1] = { seg(500.0f, -5.0f, 0) };
    int64_t total_neg = profile_feasibility_plan_curve(segs_neg, 1, 20.0f, NULL, 0, NULL);
    TEST_CHECK(total_neg == -1, "a negative ramp_c_per_hr segment must also report -1 (unknown)");
}

// Multi-segment profile: one rate-limited ramp+dwell, then a second
// zero-ramp segment -- the known first segment must not mask the second
// segment's unknown duration; the *whole profile's* total must be unknown,
// but points before the unknown segment must still carry correct times.
static void test_multi_segment_mixed_known_and_unknown(void)
{
    TEST_SECTION("multi-segment -- one unknown segment makes the whole total unknown");
    profile_segment_t segs[2] = {
        seg(520.0f, 300.0f, 0),  // 20 -> 520C at 300C/hr = exactly 6000s, no dwell
        seg(900.0f, 0.0f, 15),   // no rate constraint, then a 15-minute dwell
    };

    profile_plan_point_t points[8];
    size_t count = 0;
    int64_t total = profile_feasibility_plan_curve(segs, 2, 20.0f, points, 8, &count);

    TEST_CHECK(total == -1, "one unknown-duration segment must make the profile total -1");
    // Points: [start@0,20] [seg0 ramp end@6000,520] [seg1 step@6000,900] [seg1 dwell end@6900,900]
    TEST_CHECK(count == 4, "mixed profile should still emit all 4 points despite unknown total");
    if (count == 4) {
        TEST_CHECK_NEAR(points[1].t, 6000.0, 0.01, "segment 0's known ramp end lands at 6000s");
        TEST_CHECK_NEAR(points[1].c, 520.0, 0.01, "segment 0's target");
        TEST_CHECK_NEAR(points[2].t, 6000.0, 0.01, "segment 1's zero-ramp step is zero-width (plotted at its start time)");
        TEST_CHECK_NEAR(points[2].c, 900.0, 0.01, "segment 1's target");
        TEST_CHECK_NEAR(points[3].t, 6900.0, 0.01, "segment 1's dwell end, 15 min later");
    }
}

// A fully rate-limited multi-segment profile (all known) sums correctly --
// guards against a per-segment bug that only shows up once totals compound
// across more than one segment.
static void test_multi_segment_all_known_sums_correctly(void)
{
    TEST_SECTION("multi-segment -- all-known totals sum correctly");
    profile_segment_t segs[3] = {
        seg(220.0f, 200.0f, 0),   // 20 -> 220 @200C/hr = 1h = 3600s
        seg(220.0f, 100.0f, 60),  // no distance to travel (already at 220), + 60min dwell = 3600s
        seg(1000.0f, 780.0f, 0),  // 220 -> 1000 @780C/hr = 1h = 3600s
    };

    int64_t total = profile_feasibility_plan_curve(segs, 3, 20.0f, NULL, 0, NULL);
    TEST_CHECK(total == 10800, "3 segments of 3600s each should sum to 10800s");
}

static void test_open_dwell_is_unknown(void)
{
    TEST_SECTION("open-ended autotune dwell -- unknown total, no 2^32 s hold point");
    profile_segment_t segs[2] = { seg(100.0f, 100.0f, 0), seg(200.0f, 100.0f, PROFILE_EXEC_AT_OPEN_DWELL_MIN) };
    profile_plan_point_t points[8];
    size_t count = 0;
    int64_t total = profile_feasibility_plan_curve(segs, 2, 20.0f, points, 8, &count);
    TEST_CHECK(total == -1, "open dwell must make the total unknown (-1)");
    TEST_CHECK(count == 3, "open dwell emits no hold point (start + 2 arrivals)");
    profile_segment_t after[3] = { seg(100.0f, 100.0f, 0), seg(200.0f, 100.0f, PROFILE_EXEC_AT_OPEN_DWELL_MIN), seg(300.0f, 100.0f, 0) };
    count = 0;
    TEST_CHECK(profile_feasibility_plan_curve(after, 3, 20.0f, points, 8, &count) == -1 && count == 3,
               "no plan points after the first open dwell");
    TEST_CHECK(count == 3 && points[2].t < 100000.0f, "no huge plateau in the polyline");
    profile_segment_t ok[1] = { seg(100.0f, 100.0f, PROFILE_EXEC_AT_OPEN_DWELL_MIN - 1) };
    TEST_CHECK(profile_feasibility_plan_curve(ok, 1, 20.0f, NULL, 0, NULL) > 0, "a long but finite dwell stays known");
}


// PLAN-RELAYSTEP: a relay/IO step has no target and no rate. Blocking: adds its minutes at the present temperature; alongside: adds nothing; the
// temperature before it carries over to the next ramp.
static profile_segment_t io_seg(uint32_t minutes, uint8_t blocking)
{
    profile_segment_t s;
    memset(&s, 0, sizeof(s));
    s.seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    s.io_target = PROFILE_IO_TARGET_RELAY_BASE;
    s.io_state = 1;
    s.io_blocking = blocking;
    s.dwell_min = minutes;
    return s;
}

static void relay_walks(const profile_segment_t *segs, uint8_t n, uint8_t idx, bool dwelling, float cur_c, float dwell_left_s, float *total, bool *known)
{
    profile_plan_point_t pts[16];
    (void)profile_plan_remaining_ex(segs, n, idx, dwelling, cur_c, dwell_left_s, pts, 16, total, known);
}

static void test_relay_step_plan(void)
{
    TEST_SECTION("relay step: blocking adds minutes at the present temperature, alongside adds nothing, temperature carries over");
    profile_plan_point_t pts[16];
    size_t cnt = 0;
    /* between two ramps: 20 -> 120 at 100 C/h (3600 s), relay 10 min, 120 -> 220 at 100 C/h (3600 s) */
    profile_segment_t bt[3] = { seg(120.0f, 100.0f, 0), io_seg(10, 1), seg(220.0f, 100.0f, 0) };
    TEST_CHECK(profile_feasibility_plan_curve(bt, 3, 20.0f, pts, 16, &cnt) == 3600 + 600 + 3600, "blocking relay between two ramps adds its 10 min");
    TEST_CHECK(cnt == 4 && pts[2].t == 4200.0f && pts[2].c == 120.0f && pts[3].c == 220.0f, "blocking: flat at 120 C for the step, next ramp starts from 120 C, never 0 C");
    profile_segment_t al[3] = { seg(120.0f, 100.0f, 0), io_seg(10, 0), seg(220.0f, 100.0f, 0) };
    cnt = 0;
    TEST_CHECK(profile_feasibility_plan_curve(al, 3, 20.0f, pts, 16, &cnt) == 7200, "alongside relay adds nothing");
    TEST_CHECK(cnt == 3 && pts[2].c == 220.0f && pts[2].t == 7200.0f, "alongside: no point, ramp from 120 C");
    /* during a hold: ramp, hold 30 min, relay 5 min blocking */
    profile_segment_t hd[2] = { seg(120.0f, 100.0f, 30), io_seg(5, 1) };
    TEST_CHECK(profile_feasibility_plan_curve(hd, 2, 20.0f, NULL, 0, NULL) == 3600 + 1800 + 300, "blocking relay after a hold adds its minutes");
    TEST_CHECK(profile_feasibility_plan_curve(hd, 1, 20.0f, NULL, 0, NULL) == 3600 + 1800, "baseline without the relay step");
    /* last */
    profile_segment_t la[2] = { seg(120.0f, 100.0f, 0), io_seg(5, 0) };
    TEST_CHECK(profile_feasibility_plan_curve(la, 2, 20.0f, NULL, 0, NULL) == 3600, "alongside relay last adds nothing");
    /* two in a row */
    profile_segment_t two[4] = { seg(120.0f, 100.0f, 0), io_seg(5, 1), io_seg(7, 1), seg(220.0f, 100.0f, 0) };
    cnt = 0;
    TEST_CHECK(profile_feasibility_plan_curve(two, 4, 20.0f, pts, 16, &cnt) == 3600 + 300 + 420 + 3600, "two blocking relay steps in a row add both");
    TEST_CHECK(pts[cnt - 1].c == 220.0f && pts[cnt - 2].c == 120.0f, "carried temperature through both");
    profile_segment_t mix[4] = { seg(120.0f, 100.0f, 0), io_seg(5, 0), io_seg(7, 1), seg(220.0f, 100.0f, 0) };
    TEST_CHECK(profile_feasibility_plan_curve(mix, 4, 20.0f, NULL, 0, NULL) == 3600 + 420 + 3600, "alongside then blocking: only the blocking one counts");
    /* a relay step never makes the total unknown */
    profile_segment_t nr[1] = { io_seg(3, 1) };
    TEST_CHECK(profile_feasibility_plan_curve(nr, 1, 50.0f, NULL, 0, NULL) == 180, "a lone relay step is a known wait, not an unknown ramp to 0 C");
    /* no relay steps: identical */
    profile_segment_t plain[2] = { seg(120.0f, 100.0f, 10), seg(220.0f, 100.0f, 0) };
    TEST_CHECK(profile_feasibility_plan_curve(plain, 2, 20.0f, NULL, 0, NULL) == 3600 + 600 + 3600, "program without relay steps unchanged");

    TEST_SECTION("relay step: remaining time from the present state");
    float total = -1.0f;
    bool known = false;
    relay_walks(bt, 3, 0, false, 70.0f, 0.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - (1800.0f + 600.0f + 3600.0f)) < 0.5f, "ramp, blocking relay, ramp: 30 min + 10 min + 60 min");
    relay_walks(al, 3, 0, false, 70.0f, 0.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - (1800.0f + 3600.0f)) < 0.5f, "alongside relay adds nothing to the remaining time");
    relay_walks(hd, 2, 0, true, 120.0f, 600.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - 900.0f) < 0.5f, "during the hold: 10 min left + 5 min relay");
    relay_walks(hd, 2, 1, false, 120.0f, 200.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - 200.0f) < 0.5f, "in the blocking relay step: its remaining 200 s");
    relay_walks(la, 2, 0, false, 70.0f, 0.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - 1800.0f) < 0.5f, "alongside relay last adds nothing");
    relay_walks(two, 4, 1, false, 120.0f, 100.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - (100.0f + 420.0f + 3600.0f)) < 0.5f, "two in a row, in the first: rest of it + second + last ramp from 120 C");
    size_t n = profile_plan_remaining(bt, 3, 0, false, 70.0f, 0.0f, pts, 16);
    TEST_CHECK(n == 4 && pts[3].c == 220.0f && pts[2].c == 120.0f && pts[2].t == 2400.0f, "remaining curve never drops to 0 C");
    relay_walks(plain, 2, 0, false, 70.0f, 0.0f, &total, &known);
    TEST_CHECK(known && fabsf(total - (1800.0f + 600.0f + 3600.0f)) < 0.5f, "program without relay steps unchanged");

    TEST_SECTION("relay step: the slow (deferred climb) walk");
    profile_segment_t sl[3] = { seg(120.0f, 100.0f, 0), io_seg(10, 1), seg(220.0f, 100.0f, 0) };
    (void)profile_plan_remaining_slow(sl, 3, 0, false, 120.0f, 0.0f, pts, 16, &total, &known, 0.0f, 50.0f, 120.0f, 70.0f);
    TEST_CHECK(known && fabsf(total - (3600.0f + 600.0f + 3600.0f)) < 1.0f, "slow climb 70 -> 120 at 50 C/h (1 h), relay 10 min, then 120 -> 220 at the plan rate (1 h)");
}

void run_test_profile_plan_curve(void)
{
    test_relay_step_plan();
    test_open_dwell_is_unknown();
    test_plain_ramp_and_dwell();
    test_zero_ramp_is_unknown_not_zero();
    test_multi_segment_mixed_known_and_unknown();
    test_multi_segment_all_known_sums_correctly();
}
