// Weak-zone / lead-zone decisions (profile_executor_weak_release.c): decision function (equal miss, lead cap, cap), offset precedence, cadence, plan and lead/laggard heat work in cones.
// docs/WITNESS_CONE.md "Weak-zone release: implementation (WP-WZ)". The executor integration is in
// test_profile_executor_prestart.c (test_wzr_executor).
#include "test_common.h"
#include "../drivers/control/profile_executor_weak_release.h"

#include <math.h>
#include <time.h>
#include <stdio.h>

_Static_assert(WZR_BACKSTOP_EXCESS_CONE <= 0.30 + 1e-9, "the lead cap is the coordinator ruling 0.30 cone, inside the owner band 0.35");
_Static_assert(WZR_LEAD_BACKOFF_C == 10.0f, "the lead back-off is the ruled 10 C, defined in one place");

static void test_offset_precedence(void)
{
    wzr_offset_src_t src;
    const float obs3[3] = {4.0f, 12.0f, 7.0f};
    float v = wzr_pick_offset(true, 9.0f, obs3, 3, true, 3.0f, &src);
    TEST_CHECK(src == WZR_SRC_OWN && v == 9.0f, "own observed set wins over median, learned, assumed");
    v = wzr_pick_offset(false, 9.0f, obs3, 3, true, 3.0f, &src);
    TEST_CHECK(src == WZR_SRC_MEDIAN && v == 7.0f, "no own set: median of the observed sets (odd count)");
    const float obs2[2] = {4.0f, 10.0f};
    v = wzr_pick_offset(false, 0.0f, obs2, 2, true, 3.0f, &src);
    TEST_CHECK(src == WZR_SRC_MEDIAN && v == 7.0f, "median of an even count is the mean of the middle two");
    const float obsn[2] = {NAN, 5.0f};
    v = wzr_pick_offset(false, 0.0f, obsn, 2, true, 3.0f, &src);
    TEST_CHECK(src == WZR_SRC_MEDIAN && v == 5.0f, "a NaN observed offset is ignored");
    v = wzr_pick_offset(false, 0.0f, NULL, 0, true, 3.0f, &src);
    TEST_CHECK(src == WZR_SRC_LEARNED && v == 3.0f, "no observed set: the learned offset");
    v = wzr_pick_offset(true, NAN, NULL, 0, false, 0.0f, &src);
    TEST_CHECK(src == WZR_SRC_ASSUMED && v == WZR_ASSUMED_LAG_C && v == 6.0f, "own NaN, nothing learned: the assumed 6 C lag");
    v = wzr_pick_offset(false, 0.0f, NULL, 0, true, NAN, &src);
    TEST_CHECK(src == WZR_SRC_ASSUMED, "a NaN learned offset falls through to the assumed lag");
}

static void test_per_zone_short_and_wait(void)
{
    wzr_state_t st;
    wzr_reset(&st);
    st.held_s = 600.0f;
    wzr_commit(&st, WZR_CAP, 0x1, 0.0, 0.0, false, false);
    wzr_record_short(&st, 0, 12.4f);
    st.held_s = 8100.0f;
    wzr_commit(&st, WZR_CAP, 0x2, 0.0, 0.0, false, false);
    wzr_record_short(&st, 1, 37.6f);
    TEST_CHECK(st.held_min_z[0] == 10 && st.held_min_z[1] == 135 && st.held_min_z[2] == 0, "WZNOTE: each zone keeps its own wait, the later release does not replace the earlier");
    TEST_CHECK(st.short_c[0] == 12 && st.short_c[1] == 38 && st.short_c[2] == 0, "WZNOTE: each zone keeps its own shortfall, rounded to whole C");
    wzr_record_short(&st, 2, NAN);
    TEST_CHECK(st.short_c[2] == 0, "WZNOTE: a NaN shortfall records 0");
    wzr_reset(&st);
    TEST_CHECK(st.short_c[0] == 0 && st.short_c[1] == 0 && st.held_min_z[0] == 0 && st.held_min_z[1] == 0, "WZNOTE: wzr_reset clears shortfall and wait");
}

static void test_cadence(void)
{
    wzr_state_t st;
    wzr_reset(&st);
    int due = 0;
    for (int i = 0; i < 59; i++) due += wzr_advance(&st, true, 1.0f, false, 1e9f);
    TEST_CHECK(due == 0, "no evaluation before 60 s of hold-back");
    TEST_CHECK(wzr_advance(&st, true, 1.0f, false, 1e9f), "first evaluation at 60 s");
    due = 0;
    for (int i = 0; i < 59; i++) due += wzr_advance(&st, true, 1.0f, false, 1e9f);
    TEST_CHECK(due == 0, "next evaluation not before another 60 s");
    TEST_CHECK(wzr_advance(&st, true, 1.0f, false, 1e9f), "second evaluation at 120 s");
    for (int i = 0; i < 100; i++) (void)wzr_advance(&st, false, 1.0f, false, 1e9f);
    TEST_CHECK_NEAR(st.held_s, 120.0, 0.01, "ticks without a held zone do not count");
    wzr_reset(&st);
    due = 0;
    for (int i = 0; i < 59; i++) due += wzr_advance(&st, true, 1.0f, true, 1e9f);
    TEST_CHECK(due == 0, "stretch on, big cap: still 60 s cadence");
    wzr_reset(&st);
    TEST_CHECK(wzr_advance(&st, true, 1.0f, true, 0.0f), "stretch_max_pct 0: due on the first held tick");
    wzr_reset(&st);
    TEST_CHECK(!wzr_advance(&st, true, 1.0f, false, 0.0f), "stretch off ignores the cap");
    wzr_reset(&st);
    st.released = true;
    st.rel_mask = 0x1;
    TEST_CHECK(wzr_advance(&st, true, 1.0f, true, 0.0f), "after a release a later zone is still evaluated (per-zone release)");
}

static wzr_reason_t decide(bool stretch_on, float held_s, float cap_s, bool ev, double e, bool sv, double s)
{
    wzr_state_t st;
    wzr_reset(&st);
    st.held_s = held_s;
    wzr_decide_in_t in = {.stretch_on = stretch_on, .cap_s = cap_s, .e_valid = ev, .e = e, .s_valid = sv, .s = s};
    return wzr_decide(&st, &in);
}

static void test_decide(void)
{
    const float big = 1e9f;
    // Equal miss: the heating ends when the lead excess E is at least the laggard's shortfall S, and E >= 0.
    TEST_CHECK(decide(true, 600, big, true, 0.10, true, 0.20) == WZR_NONE, "E < S: keep holding");
    TEST_CHECK(decide(true, 600, big, true, 0.20, true, 0.20) == WZR_EQUAL_MISS, "E == S ends the heating (E >= S)");
    TEST_CHECK(decide(true, 600, big, true, 0.25, true, 0.20) == WZR_EQUAL_MISS, "E > S ends the heating");
    TEST_CHECK(decide(true, 600, big, true, 0.0, true, 0.0) == WZR_EQUAL_MISS, "E == 0 with S == 0: both at the plan, the heating ends (E >= 0)");
    TEST_CHECK(decide(true, 600, big, true, -1e-9, true, 0.0) == WZR_NONE, "E < 0 never ends the heating: the leads are short of the plan");
    TEST_CHECK(decide(true, 600, big, true, -0.5, true, 0.0) == WZR_NONE, "E far below 0 never ends it either");
    {   /* HOLDCAP: E of the hottest laggard (no lead exists): the lead cap ends the heating, the equal miss never does */
        wzr_state_t st;
        wzr_reset(&st);
        wzr_decide_in_t in = {.stretch_on = false, .cap_s = big, .e_valid = true, .e = 0.30, .s_valid = true, .s = 0.10, .e_lag_only = true};
        TEST_CHECK(wzr_decide(&st, &in) == WZR_BACKSTOP, "HOLDCAP: laggard-only E at the lead cap ends the heating");
        in.e = 0.299;
        TEST_CHECK(wzr_decide(&st, &in) == WZR_NONE, "HOLDCAP: laggard-only E just under the cap, E >= S: no equal miss (a zone is not compared with itself)");
        in.e_lag_only = false;
        TEST_CHECK(wzr_decide(&st, &in) == WZR_EQUAL_MISS, "HOLDCAP: the same E and S with a real lead is the equal miss");
    }
    TEST_CHECK(decide(false, 600, big, true, 0.25, true, 0.20) == WZR_EQUAL_MISS, "stretch off: the equal-miss end still applies (the lock holds the schedule with or without stretch)");
    // Lead cap: E >= 0.30 ends the heating whatever the shortfall.
    TEST_CHECK(decide(true, 600, big, true, 0.29, true, 5.0) == WZR_NONE, "0.29 cone: under the lead cap, the shortfall is larger: keep holding");
    TEST_CHECK(decide(true, 600, big, true, WZR_BACKSTOP_EXCESS_CONE, true, 5.0) == WZR_BACKSTOP, "E at the lead cap ends the heating, whatever S");
    TEST_CHECK(decide(false, 600, big, true, 0.31, true, 5.0) == WZR_BACKSTOP, "stretch off: the lead cap applies");
    TEST_CHECK(decide(true, 600, big, true, 17.0, false, 0.0) == WZR_BACKSTOP, "the lead cap needs no weak-zone heat work");
    // Hold-back cap (stretch on only) releases the weak zone and the schedule runs on.
    TEST_CHECK(decide(true, 600, 0.0f, false, 0.0, false, 0.0) == WZR_CAP, "stretch_max_pct 0: release at once, no heat work needed");
    TEST_CHECK(decide(true, 600, 600.0f, true, -0.3, true, 0.9) == WZR_CAP, "held_s reaches the cap: release though E < 0");
    TEST_CHECK(decide(true, 599, 600.0f, true, -0.3, true, 0.9) == WZR_NONE, "one second under the cap: keep holding");
    TEST_CHECK(decide(false, 9e6f, 0.0f, true, -0.3, true, 0.9) == WZR_NONE, "stretch off: no cap");
    // Invalid inputs fail toward keep-together (only the cap releases); an invalid S still allows the lead cap.
    TEST_CHECK(decide(true, 600, big, false, 5.0, true, 0.1) == WZR_NONE, "E unavailable: keep-together");
    TEST_CHECK(decide(true, 600, big, true, NAN, true, 0.1) == WZR_NONE, "E NaN: keep-together");
    TEST_CHECK(decide(true, 600, big, true, 0.1, true, NAN) == WZR_NONE, "S NaN: no equal-miss end");
    TEST_CHECK(decide(true, 600, big, true, 0.1, false, 0.0) == WZR_NONE, "S unavailable: no equal-miss end");
    TEST_CHECK(decide(false, 600, big, true, 0.5, true, NAN) == WZR_BACKSTOP, "S NaN: the lead cap still works");
    wzr_state_t st;
    wzr_reset(&st);
    st.released = true;
    st.rel_mask = 0x1;
    st.held_s = 1e6f;
    {
        wzr_decide_in_t in2 = {.stretch_on = true, .cap_s = 0.0f};
        TEST_CHECK(wzr_decide(&st, &in2) == WZR_CAP, "decide after a release still evaluates the cap for the zones still held");
    }
    wzr_reset(&st);
    st.held_s = 840.0f;
    wzr_commit(&st, WZR_EQUAL_MISS, 0x2, 0.25, 0.20, true, true);
    TEST_CHECK(st.released && st.rel_mask == 0x2 && st.reason == WZR_EQUAL_MISS && st.rel_held_s == 840.0f, "commit records the summary");
    TEST_CHECK_NEAR(st.rel_e, 0.25, 1e-6, "commit records E");
    wzr_commit(&st, WZR_CAP, 0x1, 0.0, 0.0, false, false);
    TEST_CHECK(isnan(st.rel_e) && isnan(st.rel_s), "unavailable heat work is recorded as NaN");
    TEST_CHECK(st.rel_mask == 0x3 && st.n_rel == 2, "commit ORs the zone masks and counts releases");
    TEST_CHECK(st.held_s == 0.0f && st.since_eval_s == 0.0f, "commit restarts the hold-back clock for the zones still held");
}

// A heat-work state of a zone whose reading followed `full` (60 C/hr ramp to `peak_c`, then a hold of hold_s) from 20 C.
static void follow_hw(heatwork_state_t *hw, float peak_c, float hold_s)
{
    heatwork_reset(hw);
    for (float t = 20.0f; t < peak_c; t += 60.0f / 3600.0f * 10.0f) heatwork_accumulate(hw, t, true, 10.0f, true);
    for (float s = 0.0f; s < hold_s; s += 10.0f) heatwork_accumulate(hw, peak_c, true, 10.0f, true);
}

static void test_coast(void)
{
    TEST_SECTION("wzr_coast_f: the heat work still added while a zone cools (weaktop per-run coast)");
    const int cone = 10;
    const double hot = wzr_coast_f(cone, 1285.0, 36000.0), slow = wzr_coast_f(cone, 1285.0, 72000.0), quick = wzr_coast_f(cone, 1285.0, 7200.0);
    TEST_CHECK(hot > 0.0 && isfinite(hot), "a hot zone adds heat work while it cools");
    TEST_CHECK(slow > hot && hot > quick, "a slower cool-down (larger tau) coasts further");
    TEST_CHECK(wzr_coast_f(cone, 900.0, 36000.0) < 0.01 * hot, "a zone far below the cone temperature adds nothing");
    TEST_CHECK(wzr_coast_f(cone, NAN, 36000.0) == 0.0 && wzr_coast_f(cone, 10.0, 36000.0) == 0.0, "no reading or a cold one: no coast");
    TEST_CHECK_NEAR(wzr_coast_f(cone, 1285.0, 0.0), hot, 1e-4 * hot, "an unknown tau uses the default cooling time constant (= 0.2 x 36000 s)");
    TEST_CHECK_NEAR(wzr_coast_f(cone, 1285.0, 30.0), hot, 1e-4 * hot, "a tau under the sanity floor is not trusted: the default is used");
}

/* F of the first n segments at a cone and offset 6 C (the plan the cache counts is the schedule through the tail, so tests compare against this at the cache's own cone: the cone set depends on the whole schedule) */
static double f_at(int cone, const witness_seg_t *seg, int n)
{
    witness_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.seg = seg; in.n = n; in.start_c = 20.0f; in.peak_idx = witness_peak_index(seg, n); in.peak_hold_min = seg[in.peak_idx].hold_min; in.fast_rate_c_hr = 60.0f;
    return witness_forecast_f(cone, 0.0, 0.0, 6.0, &in);
}

static void test_forecast(void)
{
    // Schedule: 60 C/hr to 1222 C, 20 min hold (cone-6 class), a cool-down segment that is not part of the plan.
    static const witness_seg_t full[2] = {{1222.0f, 60.0f, 20.0f}, {500.0f, 0.0f, 0.0f}}; /* a free cool: not part of the plan */
    wzr_cone_cache_t cache;
    memset(&cache, 0, sizeof cache);
    TEST_CHECK(wzr_cone_cache_refresh(&cache, full, 2, 6.0f), "cone set selected for the planned schedule");
    TEST_CHECK(cache.glim > 0.0 && cache.glim <= 1.0, "guard cap is a F in (0, 1]");
    TEST_CHECK(cache.f_plan > 0.0 && isfinite(cache.f_plan), "plan heat work is a positive F");
    TEST_CHECK(cache.ln_per_cone > 0.3 && cache.ln_per_cone < 6.0, "one cone is a few tenths to a few units of ln F");
    const double fp = cache.f_plan, lpc = cache.ln_per_cone;
    TEST_CHECK(wzr_cone_cache_refresh(&cache, full, 2, 6.0f) && cache.f_plan == fp && cache.ln_per_cone == lpc, "same schedule and offset: cache hit, nothing recomputed");
    TEST_CHECK(wzr_cone_cache_refresh(&cache, full, 2, 0.0f) && cache.f_plan > fp, "a smaller cone offset (zone hotter than the cones) gives a larger plan heat work");
    TEST_CHECK(wzr_cone_cache_refresh(&cache, full, 2, 6.0f) && fabs(cache.f_plan - fp) < 1e-9, "back to the first offset: the same plan");
    TEST_CHECK(!wzr_cone_cache_refresh(&cache, full, 0, 6.0f), "empty schedule: no cone set");
    wzr_cone_cache_refresh(&cache, full, 2, 6.0f);
    {
        // The plan stops at the last segment within WZR_PLAN_TAIL_C of the peak: a cool-down far below it adds nothing, a second hold near it does.
        static const witness_seg_t tail[3] = {{1222.0f, 60.0f, 20.0f}, {1180.0f, 100.0f, 30.0f}, {500.0f, 0.0f, 0.0f}};
        wzr_cone_cache_t c2;
        memset(&c2, 0, sizeof c2);
        TEST_CHECK(wzr_cone_cache_refresh(&c2, tail, 3, 6.0f) && fabs(c2.f_plan - f_at(c2.set.firing, tail, 2)) < 1e-9 * c2.f_plan && c2.f_plan > f_at(c2.set.firing, tail, 1), "a hold within 100 C of the peak after it is part of the plan (the free cool behind it is not)");
    }

    heatwork_state_t plan_hw, hot, cold, mid;
    follow_hw(&plan_hw, 1222.0f, 20.0f * 60.0f);   // exactly the plan
    follow_hw(&hot, 1222.0f, 40.0f * 60.0f);       // 20 min over the plan
    follow_hw(&mid, 1222.0f, 10.0f * 60.0f);       // 10 min short
    follow_hw(&cold, 1000.0f, 0.0f);               // a zone that parked at 1000 C
    wzr_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.cones = &cache;
    in.n_zones = 3;
    for (int z = 0; z < 3; z++) {
        in.participates[z] = true;
        in.dt_c[z] = 6.0f;
    }
    in.hw[0] = &plan_hw;
    in.hw[1] = &cold;
    in.weak[1] = true;
    in.hw[2] = &hot;
    double e, s;
    bool ev, sv;
    wzr_forecast(&in, &e, &ev, &s, &sv);
    TEST_CHECK(ev && sv, "heat work available");
    { /* candseen: a remembered (soft) weak zone that has reached the plan is a lead once a healthy lead exists in the evaluation */
        wzr_fc_in_t sc = in;
        sc.weak[2] = true;
        sc.healthy = true; /* the executor sets it: a participating zone that is not weak */
        double es, ss;
        bool evs, svs;
        wzr_forecast(&sc, &es, &evs, &ss, &svs);
        TEST_CHECK(evs && wzr_forecast_caught_mask() == 0u && es < e - 0.05, "a weak zone over the plan without soft_mask stays a laggard: the lead excess is the plan zone's, lower");
        sc.soft_mask = 0x4;
        wzr_forecast(&sc, &es, &evs, &ss, &svs);
        TEST_CHECK(evs && wzr_forecast_caught_mask() == 0x4 && fabs(es - e) < 1e-9, "a soft zone over the plan with a healthy lead is a lead: caught, and its excess is the lead excess");
        sc.weak[0] = true; sc.healthy = false;
        wzr_forecast(&sc, &es, &evs, &ss, &svs);
        TEST_CHECK(wzr_forecast_caught_mask() == 0u && evs && wzr_forecast_lag_lead(), "no healthy lead (every zone weak, no cool after the peak): nothing is caught; E is valid and the lag-only one (HOLDCAP: the lead cap only)");
        sc.weak[0] = false; sc.healthy = true; sc.hw[2] = &mid; /* a soft zone still short of the plan stays a laggard */
        wzr_forecast(&sc, &es, &evs, &ss, &svs);
        TEST_CHECK(wzr_forecast_caught_mask() == 0u, "a soft zone short of the plan is not caught");
    }
    // Two leads: the plan zone and the hot zone; E is the hotter one over the plan, plus the coast allowance.
    in.participates[2] = false;
    double e_plan;
    bool ev2, sv2;
    double s2;
    wzr_forecast(&in, &e_plan, &ev2, &s2, &sv2);
    TEST_CHECK(ev2 && fabs(e_plan - WZR_COAST_CONE) < 0.08, "a lead that followed the plan exactly: E is about the coast allowance (0 over the plan)");
    in.participates[2] = true;
    in.hw[0] = &plan_hw;
    double e_two;
    wzr_forecast(&in, &e_two, &ev2, &s2, &sv2);
    TEST_CHECK(e_two > e_plan, "a hotter second lead raises E");
    {
        // E is the HOTTEST lead, not a mean of the two hottest (coordinator ruling 2026-12-21).
        in.participates[0] = false;
        double e_hot;
        wzr_forecast(&in, &e_hot, &ev2, &s2, &sv2);
        TEST_CHECK(fabs(e_hot - e_two) < 1e-9, "E is the hottest lead alone: the plan zone next to it does not pull it down");
        in.participates[0] = true;
    }
    TEST_CHECK(sv && s > 0.5, "a weak zone parked at 1000 C is more than half a cone short");
    // E ordering with the plan: short < plan < over.
    in.participates[2] = false;
    in.hw[0] = &mid;
    double e_mid;
    wzr_forecast(&in, &e_mid, &ev2, &s2, &sv2);
    TEST_CHECK(e_mid < e_plan, "a lead 10 min short of the plan has a lower E than one on the plan");
    TEST_CHECK(e_mid < WZR_COAST_CONE, "a lead short of the plan has E below the coast allowance");
    in.hw[0] = &hot;
    double e_over;
    wzr_forecast(&in, &e_over, &ev2, &s2, &sv2);
    TEST_CHECK(e_over > e_plan && e_over - e_plan < 1.0, "a lead 20 min over the plan has a higher, sane E");
    in.hw[0] = &plan_hw;
    in.participates[2] = true;
    // S: a weak zone nearer the plan has a smaller shortfall; at the plan about 0.
    heatwork_state_t warm;
    follow_hw(&warm, 1150.0f, 0.0f);
    in.hw[1] = &warm;
    double s_warm;
    wzr_forecast(&in, &e, &ev, &s_warm, &sv);
    TEST_CHECK(sv && s_warm < s, "a weak zone at 1150 C instead of 1000 C has a smaller shortfall");
    in.hw[1] = &plan_hw;
    wzr_forecast(&in, &e, &ev, &s_warm, &sv);
    TEST_CHECK(sv && s_warm < 0.08, "a weak zone that followed the plan has about no shortfall");
    in.hw[1] = &cold;
    // Missing inputs.
    {
        heatwork_state_t zero;
        heatwork_reset(&zero);
        in.hw[1] = &zero;
        double e3, s3;
        bool ev3, sv3;
        wzr_forecast(&in, &e3, &ev3, &s3, &sv3);
        TEST_CHECK(sv3 && s3 == WZR_CONE_CLAMP, "a weak zone with no heat work at all: the clamp");
        in.hw[1] = &cold;
        in.hw[0] = NULL;
        in.hw[2] = NULL;
        wzr_forecast(&in, &e3, &ev3, &s3, &sv3);
        TEST_CHECK(!ev3 && sv3, "no lead heat work: E unavailable (keep holding)");
        in.hw[0] = &plan_hw;
        in.hw[2] = &hot;
    }
    in.weak[1] = false;
    wzr_forecast(&in, &e, &ev, &s, &sv);
    TEST_CHECK(!sv, "no weak zone: S unavailable");
    in.weak[1] = true;
    in.participates[0] = in.participates[2] = false;
    wzr_forecast(&in, &e, &ev, &s, &sv);
    TEST_CHECK(!ev, "no healthy zone: E unavailable");
    in.participates[0] = in.participates[2] = true;
    cache.valid = false;
    wzr_forecast(&in, &e, &ev, &s, &sv);
    TEST_CHECK(!ev && !sv, "no cone set: nothing to compute");
    cache.valid = true;
    cache.ln_per_cone = 0.0;
    wzr_forecast(&in, &e, &ev, &s, &sv);
    TEST_CHECK(!ev && !sv, "no cone scale: nothing to compute");
}

static void test_cool_forecast(void)
{
    TEST_SECTION("endrule2 review: the cool forecast is the larger of the trail work at the reading plus the programmed-rate work from the reading down, and the free coast; a held dwell adds its heat work");
    const int cone = 10;
    const double lag = 94.0; /* a stored dead time */
    const double f_noTrail = wzr_cool_work_f(cone, 1285.0, 80.0, 1135.0, 6.0);
    const double f_trail = wzr_cool_forecast_f(cone, 1285.0, 80.0, 1135.0, 6.0, 0.0, lag);
    TEST_CHECK(f_trail > f_noTrail, "the zone trails a falling setpoint: the forecast adds the heat work of staying near its reading for the trail time");
    {   /* MED-B: the trail work is k(reading - dT) x trail time, never the work above the reading (a fast cool must not count 23 C of heat the zone never reaches) */
        const double tr = wzr_cool_trail_s(lag), want = wzr_k_per_h(cone, 1285.0 - 6.0) * tr / 3600.0 + wzr_cool_work_f(cone, 1285.0, 300.0, 1135.0, 6.0);
        TEST_CHECK_NEAR(wzr_cool_forecast_f(cone, 1285.0, 300.0, 1135.0, 6.0, 0.0, lag), want > wzr_coast_f(cone, 1285.0, 0.0) ? want : wzr_coast_f(cone, 1285.0, 0.0), 1e-12, "trail work = k(reading - dT) x trail_s / 3600, then the cool from the reading down (no heat above the reading)");
    }
    TEST_CHECK_NEAR(wzr_cool_trail_s(lag), lag * WZR_COOL_TRAIL_LAG_MUL, 1e-9, "the trail is WZR_COOL_TRAIL_LAG_MUL times the stored dead time");
    TEST_CHECK_NEAR(wzr_cool_trail_s(0.0), WZR_COOL_TRAIL_DEFAULT_S, 1e-9, "no stored dead time: the default trail");
    const double fast = wzr_cool_forecast_f(cone, 1285.0, 20000.0, 1135.0, 6.0, 0.0, lag); /* a programmed rate no zone can follow */
    {   /* MED-3: the zone trails the setpoint (capped trail time at this rate), then can only coast: trail work + coast, not the larger of the two */
        const double tr_cap = WZR_COOL_TRAIL_MAX_C / 20000.0 * 3600.0, tr = wzr_cool_trail_s(lag) < tr_cap ? wzr_cool_trail_s(lag) : tr_cap;
        TEST_CHECK_NEAR(fast, wzr_coast_f(cone, 1285.0, 0.0) + wzr_k_per_h(cone, 1285.0 - 6.0) * tr / 3600.0, 1e-12, "a cool faster than the zone's free coast: the trail work PLUS the free coast (the margin of the coast branch)");
        TEST_CHECK(fast > wzr_coast_f(cone, 1285.0, 0.0), "the coast branch carries a margin over the bare coast");
    }
    {   /* L7: the closed-form cool work against the 2 C midpoint sum it replaced: within 0.5 percent over the reading/rate/offset space */
        double worst = 0.0;
        for (double t0 = 1180.0; t0 <= 1340.0; t0 += 13.0) for (double rate = 40.0; rate <= 400.0; rate *= 1.7) for (double dT = 0.0; dT <= 18.0; dT += 6.0) {
            const double floor_c = t0 - 150.0 < 1135.0 ? t0 - 150.0 : 1135.0;
            double ref = 0.0;
            for (double t = floor_c; t < t0; t += 2.0) { const double hi = (t + 2.0 < t0) ? t + 2.0 : t0; ref += wzr_k_per_h(cone, 0.5 * (t + hi) - dT) * (hi - t) / rate; }
            const double got = wzr_cool_work_f(cone, t0, rate, floor_c, dT);
            if (ref > 0.0 && fabs(got / ref - 1.0) > worst) worst = fabs(got / ref - 1.0);
        }
        printf("   L7 closed-form cool work vs the 2 C sum: worst relative difference %.2e\n", worst);
        TEST_CHECK(worst < 5.0e-3, "the closed-form cool work matches the 2 C midpoint sum within 0.5 percent (the cool work is a fraction of the zone F: far under 0.01 cone)");
    }
    TEST_CHECK(wzr_cool_forecast_f(cone, NAN, 80.0, 1135.0, 6.0, 0.0, lag) == 0.0, "no reading: nothing");
    /* the hold of a blocking IO dwell between the tail and the cool */
    const double h30 = wzr_hold_work_f(cone, 1285.0, 6.0, 30.0), h60 = wzr_hold_work_f(cone, 1285.0, 6.0, 60.0);
    TEST_CHECK(h30 > 0.0 && isfinite(h30), "holding at the peak for 30 min adds heat work");
    TEST_CHECK_NEAR(h60, 2.0 * h30, 1e-9 * h60, "and in proportion to the dwell");
    TEST_CHECK(wzr_hold_work_f(cone, 1285.0, 6.0, 0.0) == 0.0 && wzr_hold_work_f(cone, NAN, 6.0, 30.0) == 0.0, "no dwell or no temperature: nothing");
    TEST_CHECK(wzr_hold_work_f(cone, 1200.0, 6.0, 30.0) < h30, "a zone holding lower adds less");
    /* wzr_forecast: the hold raises the lead's E, and is capped at the zone's own reading */
    wzr_cone_cache_t cc;
    static const witness_seg_t pk[2] = {{1285.0f, 60.0f, 0.0f}, {1000.0f, 80.0f, 0.0f}};
    memset(&cc, 0, sizeof cc);
    TEST_CHECK(wzr_cone_cache_refresh(&cc, pk, 2, 6.0f), "precondition: the cone cache for the plan");
    heatwork_state_t hw[2];
    for (int z = 0; z < 2; z++) { heatwork_reset(&hw[z]); for (float t = 20.0f; t < 1280.0f; t += 60.0f / 3600.0f * 10.0f) heatwork_accumulate(&hw[z], t, true, 10.0f, true); }
    wzr_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.cones = &cc; in.n_zones = 2;
    for (int z = 0; z < 2; z++) { in.participates[z] = true; in.dt_c[z] = 6.0f; in.reading_c[z] = 1280.0f; in.hw[z] = &hw[z]; }
    in.weak[1] = true;
    double e0, s0, e1, s1;
    bool ev, sv;
    wzr_forecast(&in, &e0, &ev, &s0, &sv);
    in.n_hold = 1; in.hold_seg_c[0] = 1285.0f; in.hold_seg_min[0] = 30.0f; in.hold_cap_c = 1.0e9f;
    wzr_forecast(&in, &e1, &ev, &s1, &sv);
    TEST_CHECK(e1 > e0 && s1 < s0, "a held IO dwell raises the lead's E and lowers the laggard's S (both zones hold)");
    {   /* endrule4: every zone has been held back at some time (all are laggards): with a cool after the peak the hottest laggard is the lead, else no lead (E invalid, as before) */
        wzr_fc_in_t aw = in;
        aw.n_hold = 0; aw.weak[0] = aw.weak[1] = true; aw.reading_c[0] = 1290.0f; aw.cool_thru = false;
        double ea, sa, eo, so;
        bool eva, sva, evo, svo;
        wzr_forecast(&aw, &ea, &eva, &sa, &sva);
        {   /* HOLDCAP: no cool after the peak and every zone a laggard (a cap release made the others laggards in turn): the hottest laggard's excess (coast included) is E for the lead cap ONLY */
            TEST_CHECK(eva && wzr_forecast_lag_lead(), "HOLDCAP: every zone a laggard, no cool after the peak: E is the hottest laggard's and flagged lag-only");
            wzr_fc_in_t hot1 = aw;   /* zone 1 hotter: the answer follows the hottest laggard */
            hot1.reading_c[1] = 1300.0f;
            double eh1; bool evh1, svh1; double sh1;
            wzr_forecast(&hot1, &eh1, &evh1, &sh1, &svh1);
            TEST_CHECK(evh1 && eh1 > ea, "HOLDCAP: a hotter laggard raises E (the hottest weak zone is the lead for the cap)");
            wzr_fc_in_t lone = aw;   /* a single participating zone is no lead AND laggard: still invalid */
            lone.participates[0] = false;
            double el; bool evl, svl; double sl;
            wzr_forecast(&lone, &el, &evl, &sl, &svl);
            TEST_CHECK(!evl && !wzr_forecast_lag_lead(), "HOLDCAP: one participating laggard only: no lead, E invalid, flag clear");
            wzr_forecast(&in, &el, &evl, &sl, &svl);
            TEST_CHECK(!wzr_forecast_lag_lead(), "HOLDCAP: a healthy lead exists: the flag is clear (a normal E)");
            wzr_forecast(&aw, &ea, &eva, &sa, &sva);
        }
        aw.cool_thru = true; aw.cool_rate_c_hr = 80.0f; aw.cool_floor_c = 1135.0f;
        wzr_forecast(&aw, &ea, &eva, &sa, &sva);
        TEST_CHECK(!wzr_forecast_lag_lead(), "HOLDCAP: with a cool after the peak the endrule4 lead is unchanged (flag clear: equal miss allowed)");
        wzr_fc_in_t one = aw;
        one.weak[0] = false;
        wzr_forecast(&one, &eo, &evo, &so, &svo);
        TEST_CHECK(eva && evo && fabs(ea - eo) < 1.0e-12, "endrule4: every zone a laggard (cool after the peak): E is the hottest zone's, as if it were the lead");
        wzr_fc_in_t hl = aw;   /* a weak zone hotter than a healthy one: the healthy zone stays the lead (its E, not the laggard's) */
        hl.weak[0] = true; hl.weak[1] = false; hl.reading_c[0] = 1300.0f; hl.reading_c[1] = 1280.0f;
        wzr_fc_in_t only = hl;
        only.participates[0] = false;
        double eh, sh;
        bool evh, svh;
        wzr_forecast(&hl, &eh, &evh, &sh, &svh);
        wzr_forecast(&only, &eo, &evo, &so, &svo);
        TEST_CHECK(evh && evo && fabs(eh - eo) < 1.0e-12, "endrule4: a healthy lead beats a hotter laggard for E (the laggard's excess is used only when no zone is healthy)");
        wzr_fc_in_t sg = aw;   /* LOW-3: a single participating zone (the other excluded) is both lead and laggard: no lead, E invalid */
        sg.participates[0] = false;
        wzr_forecast(&sg, &eh, &evh, &sh, &svh);
        TEST_CHECK(!evh, "endrule4 LOW-3: one participating laggard only (the other excluded): no lead, E invalid (no equal miss against itself)");
    }
    {   /* cost of the cool forecast (informational, host time): 3 zones, the worst case of about 100 exp() per zone (reading 50 C over the peak, floor peak - 150 C) */
        wzr_fc_in_t w3 = in;
        w3.n_zones = 3;
        heatwork_state_t h3[3];
        for (int z = 0; z < 3; z++) { h3[z] = hw[0]; w3.participates[z] = true; w3.dt_c[z] = 6.0f; w3.reading_c[z] = 1335.0f; w3.hw[z] = &h3[z]; w3.weak[z] = (z == 2); w3.cool_lag_s[z] = 94.0f; }
        w3.n_hold = 0;
        double sink = 0.0;
        const int N = 20000;
        w3.cool_thru = false;
        clock_t t0 = clock();
        for (int i = 0; i < N; i++) { double e, s; bool a, b; w3.reading_c[0] = 1335.0f + (float)(i & 3); wzr_forecast(&w3, &e, &a, &s, &b); sink += e + s; }
        const double no_us = (double)(clock() - t0) / CLOCKS_PER_SEC / N * 1e6;
        w3.cool_thru = true; w3.cool_rate_c_hr = 80.0f; w3.cool_floor_c = 1135.0f;
        t0 = clock();
        for (int i = 0; i < N; i++) { double e, s; bool a, b; w3.reading_c[0] = 1335.0f + (float)(i & 3); wzr_forecast(&w3, &e, &a, &s, &b); sink += e + s; }
        const double thru_us = (double)(clock() - t0) / CLOCKS_PER_SEC / N * 1e6;
        printf("   COOLCOST wzr_forecast, 3 zones, worst case: %.2f us without the cool forecast, %.2f us with it (ratio %.1f) [%g]\n", no_us, thru_us, thru_us / (no_us > 0.0 ? no_us : 1e-9), sink);
    }
    in.hold_cap_c = 1000.0f; /* a lower held target caps the work (the zones sit above it) */
    double e2, s2;
    wzr_forecast(&in, &e2, &ev, &s2, &sv);
    TEST_CHECK(e2 < e1, "the held target caps the hold work");
}

static void test_cool_through(void)
{
    TEST_SECTION("endrule2: the plan and the zones' forecast run through a programmed cool (wzr_cool_work_f, wzr_cool_end_c, the cone cache, wzr_forecast cool_thru)");
    const int cone = 10;
    /* the heat work of a controlled cool: positive, falls with the rate, zero when the zone is at or under the end temperature */
    const double w80 = wzr_cool_work_f(cone, 1285.0, 80.0, 1135.0, 6.0), w160 = wzr_cool_work_f(cone, 1285.0, 160.0, 1135.0, 6.0);
    TEST_CHECK(w80 > 0.0 && isfinite(w80), "a cool from 1285 C at 80 C/h adds heat work");
    TEST_CHECK_NEAR(w160 * 2.0, w80, 1e-9 * w80, "twice the cool rate, half the heat work");
    TEST_CHECK(wzr_cool_work_f(cone, 1285.0, 80.0, 1135.0, 6.0) > wzr_cool_work_f(cone, 1235.0, 80.0, 1135.0, 6.0), "a zone that starts the cool hotter adds more");
    TEST_CHECK(wzr_cool_work_f(cone, 1100.0, 80.0, 1135.0, 6.0) == 0.0 && wzr_cool_work_f(cone, NAN, 80.0, 1135.0, 6.0) == 0.0 && wzr_cool_work_f(cone, 1285.0, 0.0, 1135.0, 6.0) == 0.0,
               "at or under the end temperature, no reading, or no rate: nothing");
    TEST_CHECK(wzr_cool_work_f(cone, 1285.0, 80.0, 1135.0, 0.0) > w80, "a zone whose reading is hotter than the cone temperature (offset 6 C) adds less than at offset 0");
    TEST_CHECK_NEAR(wzr_cool_end_c(1285.0f, 1000.0f), 1135.0f, 1e-3f, "a cool that ends below peak - 150 C counts down to peak - 150 C");
    TEST_CHECK_NEAR(wzr_cool_end_c(1285.0f, 1160.0f), 1160.0f, 1e-3f, "a cool that ends above peak - 150 C counts down to its own end");
    /* the plan: through the cool, clamped at the floor; a cool ending above the floor stops there; a free cool (rate 0) is not part of the plan */
    static const witness_seg_t pk[2] = {{1285.0f, 60.0f, 0.0f}, {1000.0f, 80.0f, 0.0f}};
    static const witness_seg_t hi[2] = {{1285.0f, 60.0f, 0.0f}, {1160.0f, 80.0f, 0.0f}};
    static const witness_seg_t fr[2] = {{1285.0f, 60.0f, 0.0f}, {1000.0f, 0.0f, 0.0f}};
    static const witness_seg_t hh[3] = {{1285.0f, 60.0f, 0.0f}, {1000.0f, 80.0f, 0.0f}, {1100.0f, 80.0f, 60.0f}}; /* the cool, then a reheat and a hold */
    static const witness_seg_t no[1] = {{1285.0f, 60.0f, 0.0f}};
    wzr_cone_cache_t cn, cp, ch, cf, cx;
    memset(&cn, 0, sizeof cn); memset(&cp, 0, sizeof cp); memset(&ch, 0, sizeof ch); memset(&cf, 0, sizeof cf); memset(&cx, 0, sizeof cx);
    TEST_CHECK(wzr_cone_cache_refresh(&cn, no, 1, 6.0f) && wzr_cone_cache_refresh(&cp, pk, 2, 6.0f) && wzr_cone_cache_refresh(&ch, hi, 2, 6.0f) && wzr_cone_cache_refresh(&cf, fr, 2, 6.0f) && wzr_cone_cache_refresh(&cx, hh, 3, 6.0f), "cone sets selected");
    {
        static const witness_seg_t pk_clamped[2] = {{1285.0f, 60.0f, 0.0f}, {1135.0f, 80.0f, 0.0f}};
        static const witness_seg_t hi_end[2] = {{1285.0f, 60.0f, 0.0f}, {1160.0f, 80.0f, 0.0f}};
        TEST_CHECK_NEAR(cp.f_plan, f_at(cp.set.firing, pk_clamped, 2), 1e-9 * cp.f_plan, "the plan with a rate-controlled cool is the schedule through the cool, clamped at peak - 150 C");
        TEST_CHECK(cp.f_plan > f_at(cp.set.firing, pk_clamped, 1), "and that is more than the peak alone: the cool's heat work is in it");
        TEST_CHECK_NEAR(ch.f_plan, f_at(ch.set.firing, hi_end, 2), 1e-9 * ch.f_plan, "a cool that ends above the floor ends the plan at its own end (1160 C)");
        TEST_CHECK_NEAR(cf.f_plan, f_at(cf.set.firing, pk_clamped, 1), 1e-9 * cf.f_plan, "a free cool (rate 0) is not part of the plan: the plan stops at the tail");
        TEST_CHECK_NEAR(cx.f_plan, cp.f_plan, 1e-9 * cp.f_plan, "a reheat and a hold after the cool are not part of the plan (their heat work is common to every zone)");
    }
    /* the forecast: with cool_thru the cool replaces the natural coast, for a lead and for the laggard alike; a zone with no reading adds nothing */
    heatwork_state_t a, b;
    follow_hw(&a, 1285.0f, 0.0f);
    follow_hw(&b, 1285.0f, 0.0f);
    wzr_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.cones = &cp;
    in.n_zones = 3;
    for (int z = 0; z < 2; z++) { in.participates[z] = true; in.dt_c[z] = 6.0f; in.reading_c[z] = 1285.0f; }
    in.hw[0] = &a; in.hw[1] = &b; in.weak[1] = true;
    double e0, s0, e1, s1;
    bool ev, sv;
    wzr_forecast(&in, &e0, &ev, &s0, &sv);
    in.cool_thru = true; in.cool_rate_c_hr = 80.0f; in.cool_floor_c = 1135.0f;
    wzr_forecast(&in, &e1, &ev, &s1, &sv);
    TEST_CHECK(ev && sv && e1 > e0, "the forecast through the cool raises the lead's E over the natural-coast forecast");
    TEST_CHECK(s1 < s0, "and lowers the laggard's shortfall (it cools through the same programmed cool, which the plan counts)");
    in.reading_c[0] = NAN;
    double e2;
    wzr_forecast(&in, &e2, &ev, &s1, &sv);
    TEST_CHECK(ev && e2 < e1, "a lead with no live reading adds no cool heat work (a held or missing reading is never used)");
    in.reading_c[0] = 1285.0f;
    in.cool_from_c = 1148.0f; /* a drop-and-hold tail still to run: the cool starts there, below the reading */
    double e3;
    wzr_forecast(&in, &e3, &ev, &s1, &sv);
    TEST_CHECK(ev && e3 < e1, "a tail drop still to run: the cool starts from the last tail target (less cool work than from the reading), the drop to it counted as the zone coast");
    in.cool_from_c = 1.0e9f;
    wzr_forecast(&in, &e3, &ev, &s1, &sv);
    TEST_CHECK_NEAR(e3, e1, 1e-9, "no tail drop (cool_from_c at its none value): the cool starts at the reading, unchanged");
}

void run_test_weak_release(void)
{
    TEST_SECTION("weak-zone release (WP-WZ)");
    test_offset_precedence();
    test_per_zone_short_and_wait();
    test_cadence();
    test_decide();
    test_forecast();
    test_coast();
    test_cool_through();
    test_cool_forecast();
}
