// Weak-zone / lead-zone decisions (profile_executor_weak_release.c): decision function (equal miss, lead cap, cap), offset precedence, cadence, plan and lead/laggard heat work in cones.
// docs/WITNESS_CONE.md "Weak-zone release: implementation (WP-WZ)". The executor integration is in
// test_profile_executor_prestart.c (test_wzr_executor).
#include "test_common.h"
#include "../drivers/control/profile_executor_weak_release.h"

#include <math.h>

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

static void test_forecast(void)
{
    // Schedule: 60 C/hr to 1222 C, 20 min hold (cone-6 class), a cool-down segment that is not part of the plan.
    static const witness_seg_t full[2] = {{1222.0f, 60.0f, 20.0f}, {500.0f, 100.0f, 0.0f}};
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
        static const witness_seg_t tail[3] = {{1222.0f, 60.0f, 20.0f}, {1180.0f, 100.0f, 30.0f}, {500.0f, 100.0f, 0.0f}};
        wzr_cone_cache_t c2;
        memset(&c2, 0, sizeof c2);
        TEST_CHECK(wzr_cone_cache_refresh(&c2, tail, 3, 6.0f) && c2.f_plan > fp, "a hold within 100 C of the peak after it is part of the plan");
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

void run_test_weak_release(void)
{
    TEST_SECTION("weak-zone release (WP-WZ)");
    test_offset_precedence();
    test_cadence();
    test_decide();
    test_forecast();
    test_coast();
}
