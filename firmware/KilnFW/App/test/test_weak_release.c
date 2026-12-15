// Weak-zone equal-miss release (profile_executor_weak_release.c): decision function, offset precedence, cadence, forecast.
// docs/WITNESS_CONE_PLAN.md "Weak-zone release: implementation (WP-WZ)". The executor integration is in
// test_profile_executor_prestart.c (test_wzr_executor).
#include "test_common.h"
#include "../drivers/control/profile_executor_weak_release.h"

#include <math.h>

_Static_assert(WZR_BACKSTOP_EXCESS_F == WITNESS_F_DOWN, "one cone of over-fire is one F unit (F_down - F_upright)");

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
    TEST_CHECK(decide(true, 600, big, true, 0.30, true, 0.34) == WZR_NONE, "E < S: keep holding");
    TEST_CHECK(decide(true, 600, big, true, 0.34, true, 0.34) == WZR_EQUAL_MISS, "E == S releases (E >= S)");
    TEST_CHECK(decide(true, 600, big, true, 0.40, true, 0.34) == WZR_EQUAL_MISS, "E > S releases");
    TEST_CHECK(decide(true, 600, big, true, 0.0, true, 0.0) == WZR_NONE, "E == 0 never releases, even with S == 0");
    TEST_CHECK(decide(true, 600, big, true, 1e-9, true, 0.0) == WZR_EQUAL_MISS, "E > 0 with S == 0 releases");
    TEST_CHECK(decide(true, 600, big, true, -0.2, true, 0.0) == WZR_NONE, "E < 0 never releases");
    TEST_CHECK(decide(false, 600, big, true, 0.60, true, 0.34) == WZR_NONE, "stretch off: no equal-miss release");
    TEST_CHECK(decide(false, 600, big, true, 0.99, true, 0.10) == WZR_NONE, "stretch off: 0.99 cone is under the backstop");
    TEST_CHECK(decide(false, 600, big, true, 1.00, true, 5.0) == WZR_BACKSTOP, "stretch off: backstop at 1 cone");
    TEST_CHECK(decide(true, 600, big, true, 1.00, true, 5.0) == WZR_BACKSTOP, "stretch on: backstop at 1 cone, even when E < S");
    TEST_CHECK(decide(true, 600, big, true, 17.0, false, 0.0) == WZR_BACKSTOP, "backstop needs no weak-zone forecast");
    TEST_CHECK(decide(true, 600, 0.0f, false, 0.0, false, 0.0) == WZR_CAP, "stretch_max_pct 0: release at once, no forecast needed");
    TEST_CHECK(decide(true, 600, 600.0f, true, 0.01, true, 0.9) == WZR_CAP, "held_s reaches the cap: release though E < S");
    TEST_CHECK(decide(true, 599, 600.0f, true, 0.01, true, 0.9) == WZR_NONE, "one second under the cap: keep holding");
    TEST_CHECK(decide(false, 9e6f, 0.0f, true, 0.01, true, 0.9) == WZR_NONE, "stretch off: no cap");
    // Invalid forecasts fail toward keep-together (only the cap releases); an invalid S still allows the backstop.
    TEST_CHECK(decide(true, 600, big, false, 5.0, true, 0.1) == WZR_NONE, "E unavailable: keep-together");
    TEST_CHECK(decide(true, 600, big, true, NAN, true, 0.1) == WZR_NONE, "E NaN: keep-together");
    TEST_CHECK(decide(true, 600, big, true, 0.5, true, NAN) == WZR_NONE, "S NaN: no equal-miss release");
    TEST_CHECK(decide(true, 600, big, true, 0.5, false, 0.0) == WZR_NONE, "S unavailable: no equal-miss release");
    TEST_CHECK(decide(false, 600, big, true, 1.5, true, NAN) == WZR_BACKSTOP, "S NaN, stretch off: the backstop still works");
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
    wzr_commit(&st, WZR_EQUAL_MISS, 0x2, 0.35, 0.34, true, true);
    TEST_CHECK(st.released && st.rel_mask == 0x2 && st.reason == WZR_EQUAL_MISS && st.rel_held_s == 840.0f, "commit records the summary");
    TEST_CHECK_NEAR(st.rel_e, 0.35, 1e-6, "commit records E");
    wzr_commit(&st, WZR_CAP, 0x1, 0.0, 0.0, false, false);
    TEST_CHECK(isnan(st.rel_e) && isnan(st.rel_s), "unavailable forecasts are recorded as NaN");
    TEST_CHECK(st.rel_mask == 0x3 && st.n_rel == 2, "commit ORs the zone masks and counts releases");
    TEST_CHECK(st.held_s == 0.0f && st.since_eval_s == 0.0f, "commit restarts the hold-back clock for the zones still held");
}

// A heat-work state from a 60 C/hr ramp from 20 C to peak_c.
static void ramp_hw(heatwork_state_t *hw, float peak_c)
{
    heatwork_reset(hw);
    for (float t = 20.0f; t < peak_c; t += 60.0f / 3600.0f * 10.0f) heatwork_accumulate(hw, t, true, 10.0f, true);
}

static void test_forecast(void)
{
    // Schedule: 60 C/hr to 1222 C, 20 min hold (cone-6 class).
    static const witness_seg_t full[1] = {{1222.0f, 60.0f, 20.0f}};
    wzr_cone_cache_t cache;
    memset(&cache, 0, sizeof cache);
    TEST_CHECK(wzr_cone_cache_refresh(&cache, full, 1), "cone set selected for the planned schedule");
    TEST_CHECK(cache.glim > 0.0 && cache.glim <= 1.0, "guard cap is a F in (0, 1]");
    TEST_CHECK(wzr_cone_cache_refresh(&cache, full, 1), "same schedule: cache hit stays valid");
    TEST_CHECK(!wzr_cone_cache_refresh(&cache, full, 0), "empty schedule: no cone set");

    static const witness_seg_t rem[2] = {{1222.0f, 60.0f, 20.0f}, {20.0f, 0.0f, 0.0f}};
    heatwork_state_t hot, mid, cold;
    ramp_hw(&hot, 1210.0f);
    ramp_hw(&mid, 1150.0f);
    ramp_hw(&cold, 1000.0f);
    wzr_cone_cache_refresh(&cache, full, 1);
    wzr_fc_in_t in;
    memset(&in, 0, sizeof in);
    in.cones = &cache;
    in.seg = rem;
    in.n = 2;
    in.peak_idx = 0;
    in.peak_hold_min = 20.0f;
    in.n_zones = 3;
    in.dur_s = (1222.0 - 1000.0) / 60.0 * 3600.0 + 20.0 * 60.0;
    for (int z = 0; z < 3; z++) {
        in.participates[z] = true;
        in.dt_c[z] = 6.0f;
    }
    in.hw[0] = &hot; in.actual_c[0] = 1210.0f;
    in.hw[1] = &cold; in.actual_c[1] = 1000.0f; in.weak[1] = true;
    in.hw[2] = &mid; in.actual_c[2] = 1150.0f;
    double e, s;
    bool ev, sv;
    wzr_forecast(&in, &e, &ev, &s, &sv);
    TEST_CHECK(ev && sv, "forecasts available");
    TEST_CHECK(e >= 0.0, "E is clipped at 0");
    TEST_CHECK(s > 0.0 && s <= 1.0, "weak zone parked at 1000 C has a shortfall in (0, 1]");
    // A hotter healthy zone gives a larger E; a hotter weak zone a smaller S.
    double e2, s2;
    bool ev2, sv2;
    in.participates[0] = false;
    wzr_forecast(&in, &e2, &ev2, &s2, &sv2);
    TEST_CHECK(ev2 && e2 <= e + 1e-12, "dropping the hottest healthy zone cannot raise E");
    in.participates[0] = true;
    heatwork_state_t warm;
    ramp_hw(&warm, 1100.0f);
    in.hw[1] = &warm; in.actual_c[1] = 1100.0f;
    wzr_forecast(&in, &e2, &ev2, &s2, &sv2);
    TEST_CHECK(sv2 && s2 < s, "a weak zone held at 1100 C instead of 1000 C has a smaller shortfall");
    in.actual_c[1] = NAN;
    wzr_forecast(&in, &e2, &ev2, &s2, &sv2);
    TEST_CHECK(!sv2 && ev2, "NaN weak reading: S unavailable, E still available");
    {
        double e3, s3;
        bool ev3, sv3;
        double saved = in.actual_c[2];
        in.actual_c[2] = NAN;
        wzr_forecast(&in, &e3, &ev3, &s3, &sv3);
        TEST_CHECK(ev3 && e3 >= 0.0, "one NaN healthy zone: E is still the max over the valid zones (lower bound), backstop stays live");
        in.actual_c[2] = saved;
    }
    in.actual_c[1] = 1100.0f;
    in.weak[1] = false;
    in.participates[1] = false;
    wzr_forecast(&in, &e2, &ev2, &s2, &sv2);
    TEST_CHECK(!sv2, "no weak zone: S unavailable");
    in.weak[1] = true; in.participates[1] = true;
    in.participates[0] = in.participates[2] = false;
    wzr_forecast(&in, &e2, &ev2, &s2, &sv2);
    TEST_CHECK(!ev2, "no healthy zone: E unavailable");
    in.participates[0] = in.participates[2] = true;
    cache.valid = false;
    wzr_forecast(&in, &e2, &ev2, &s2, &sv2);
    TEST_CHECK(!ev2 && !sv2, "no cone set: nothing to forecast");
}

void run_test_weak_release(void)
{
    TEST_SECTION("weak-zone release (WP-WZ)");
    test_offset_precedence();
    test_cadence();
    test_decide();
    test_forecast();
}
