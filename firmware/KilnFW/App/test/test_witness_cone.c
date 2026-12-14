// WP1a tests (docs/WITNESS_CONE_PLAN.md sec 9.1): sensitivity S_c, states, hot-start threshold,
// hold-rate record. Pins are computed by re-integration of the model, not by the code under test.
//
// Sensitivity: |ln err| of F_c(dT) (effective-isothermal mapping, witness_f_at_offset) against exact
// re-integration, 780 cases (firing cones 010/04/6/10 and their guide/guard, ramps 15/60/150 C/hr,
// holds 0/15/30/60 min, dT -20..+50) plus drop-and-hold, slow-cool and two-step schedules. Bounds:
// 0.05 for |dT| <= 30 C, 0.01 at 50 C; the inverse witness_offset_for_f round-trips dT within 0.2 C.
//
// Guards that read Half (not Upright) at the firing cone's chart point (GUARD_HALF_NOTE lines in the
// test output): firing cone 016 at 15 C/hr (guard F 0.706), 015 at 15 (0.737), 1 at 15 (0.838) and
// 60 (0.763), 2 at 15 (0.827) and 60 (0.728). No guard reads Down; the guide always reads Down.
//
// Hold-rate record (model minutes for the guard cone to go from its F at the firing cone's 60 C/hr
// chart point to Down, held at that temperature; Orton's rule of thumb is 1-2 h for the next cone):
//   firing 010: 50.8 | 09: 53.8 | 08: 265.8 | 07: 61.8 | 06: 367.0 | 05: 146.5 | 04: 78.0 | 03: 29.5
//   02: 28.5 | 01: 28.8 | 1: 7.0 | 2: 9.2 | 3: 18.7 | 4: 49.3 | 5: 74.8 | 6: 19.7 | 7: 11.3 | 8: 12.3
//   9: 42.5 | 10: 16.5 minutes. Many are well under 1 h, so holds are probably credited too fast
//   (errs towards under-fire); 08 and 06 are over 4 h because of large chart gaps (08->07 33.9 C; 06->05 33.3 C). Printed live as "hold-rate record" lines.
#include "test_common.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/witness_cone.h"
#include "heatwork_chart_points.h"

#include <math.h>
#include <string.h>

#define WDT_S 10.0f

static int widx(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++)
        if (strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    return -1;
}

static float chart_temp(int cone, float rate)
{
    for (int i = 0; i < HEATWORK_CHART_POINT_COUNT; i++)
        if (HEATWORK_CHART_POINTS[i].cone_index == cone && HEATWORK_CHART_POINTS[i].rate_c_hr == rate)
            return HEATWORK_CHART_POINTS[i].temp_c;
    return -1.0f;
}

// Ramp from 20 C in WDT_S steps to peak_c with the whole curve shifted down by dt_c.
static void wramp(heatwork_state_t *s, float peak_c, float rate, float dt_c)
{
    float t = 20.0f;
    const float step = rate / 3600.0f * WDT_S;
    while (t < peak_c) {
        heatwork_accumulate(s, t - dt_c, true, WDT_S, true);
        t += step;
    }
}

static void whold(heatwork_state_t *s, float temp_c, float minutes, float dt_c)
{
    for (float m = 0.0f; m < minutes * 60.0f - 0.5f; m += WDT_S)
        heatwork_accumulate(s, temp_c - dt_c, true, WDT_S, true);
}

// The next real cone above idx, skipping the half cones.
static int guard_of(int idx)
{
    int g = idx + 1;
    while (g < cone_table_count() && (strcmp(cone_table_get(g)->cone_label, "05HALF") == 0 ||
                                      strcmp(cone_table_get(g)->cone_label, "5HALF") == 0))
        g++;
    return g;
}

static int guide_of(int idx)
{
    int g = idx - 1;
    while (g >= 0 && (strcmp(cone_table_get(g)->cone_label, "05HALF") == 0 ||
                      strcmp(cone_table_get(g)->cone_label, "5HALF") == 0))
        g--;
    return g;
}

// Compare the prediction from the dT = 0 state with exact re-integration of the shifted schedule.
static double sens_err(const heatwork_state_t *base, const heatwork_state_t *ex, int c, double dt, double *dt_back)
{
    if (base->f[c] < 1e-6 || ex->f[c] < 1e-6) return -1.0;
    const double e = HEATWORK_KINETICS[c].e_j_mol;
    const double pred = witness_f_at_offset(base->f[c], base->s[c], e, dt);
    if (dt_back) *dt_back = witness_offset_for_f(base->f[c], base->s[c], e, ex->f[c]);
    return fabs(log(pred / ex->f[c]));
}

typedef void (*sched_fn)(heatwork_state_t *s, float tp, float dt);

static void sched_drop_hold(heatwork_state_t *s, float tp, float dt)
{
    wramp(s, tp, 60.0f, dt);
    whold(s, tp, 10.0f, dt);
    whold(s, tp - 80.0f, 60.0f, dt);
}

static void sched_slow_cool(heatwork_state_t *s, float tp, float dt)
{
    wramp(s, tp, 60.0f, dt);
    for (float t = tp; t > tp - 150.0f; t -= 100.0f / 3600.0f * WDT_S)
        heatwork_accumulate(s, t - dt, true, WDT_S, true);
}

static void sched_two_step(heatwork_state_t *s, float tp, float dt)
{
    wramp(s, tp - 60.0f, 60.0f, dt);
    whold(s, tp - 60.0f, 30.0f, dt);
    for (float t = tp - 60.0f; t < tp; t += 150.0f / 3600.0f * WDT_S)
        heatwork_accumulate(s, t - dt, true, WDT_S, true);
    whold(s, tp, 30.0f, dt);
}

static void test_sensitivity(void)
{
    static const char *const labels[] = {"010", "04", "6", "10"};
    static const float rates[] = {15.0f, 60.0f, 150.0f};
    static const float holds[] = {0.0f, 15.0f, 30.0f, 60.0f};
    static const float dts[] = {-20.0f, -10.0f, 10.0f, 20.0f, 30.0f, 50.0f};
    double worst30 = 0.0, worst50 = 0.0, worst_dt = 0.0;
    int cases = 0;
    // Effective-isothermal mapping (plan sec 3.1): bound 0.05 for |dT| <= 30 C, 0.01 at 50 C.
    for (size_t li = 0; li < 4; li++) {
        const int fc = widx(labels[li]);
        for (size_t ri = 0; ri < 3; ri++) {
            const float tp = chart_temp(fc, rates[ri]);
            if (tp < 0.0f) continue;
            for (size_t hi = 0; hi < 4; hi++) {
                heatwork_state_t base;
                heatwork_reset(&base);
                wramp(&base, tp, rates[ri], 0.0f);
                whold(&base, tp, holds[hi], 0.0f);
                for (size_t di = 0; di < 6; di++) {
                    const float dt = dts[di];
                    heatwork_state_t ex;
                    heatwork_reset(&ex);
                    wramp(&ex, tp, rates[ri], dt);
                    whold(&ex, tp, holds[hi], dt);
                    for (int c = guide_of(fc); c <= guard_of(fc); c++) {
                        if (strstr(cone_table_get(c)->cone_label, "HALF")) continue;
                        double back = 0.0;
                        const double err = sens_err(&base, &ex, c, dt, &back);
                        if (err < 0.0) continue;
                        const double lim = fabs(dt) <= 30.0 ? 0.05 : 0.01;
                        if (fabs(dt) <= 30.0 ? err > worst30 : err > worst50) {
                            if (fabs(dt) <= 30.0) worst30 = err; else worst50 = err;
                        }
                        const double be = fabs(back - dt);
                        if (be > worst_dt) worst_dt = be;
                        TEST_CHECK(err <= lim, "S_c: |ln err| of F_c(dT) <= 0.05 (|dT| <= 30) / 0.01 (50)");
                        TEST_CHECK(be <= 0.2, "offset inverse round trip within 0.2 C of the true dT");
                        cases++;
                    }
                }
            }
        }
    }
    printf("   sensitivity: %d cases, worst |ln err| %.4f at |dT|<=30, %.4f at 50 C; inverse dT error <= %.3f C\n",
           cases, worst30, worst50, worst_dt);
    TEST_CHECK(cases > 100, "sensitivity cases ran");

    // Other schedules: drop-and-hold, slow cool, two-step (50 C, bound 0.01).
    static const sched_fn scheds[] = {sched_drop_hold, sched_slow_cool, sched_two_step};
    double worst_s = 0.0;
    for (size_t li = 0; li < 4; li++) {
        const int fc = widx(labels[li]);
        const float tp = chart_temp(fc, 60.0f);
        for (size_t si = 0; si < 3; si++) {
            for (size_t di = 0; di < 6; di++) {
                heatwork_state_t base, ex;
                heatwork_reset(&base);
                heatwork_reset(&ex);
                scheds[si](&base, tp, 0.0f);
                scheds[si](&ex, tp, dts[di]);
                for (int c = guide_of(fc); c <= guard_of(fc); c++) {
                    if (strstr(cone_table_get(c)->cone_label, "HALF")) continue;
                    const double err = sens_err(&base, &ex, c, dts[di], NULL);
                    if (err < 0.0) continue;
                    if (err > worst_s) worst_s = err;
                    TEST_CHECK(err <= (fabs(dts[di]) <= 30.0 ? 0.05 : 0.01), "S_c: other schedules within bound");
                }
            }
        }
    }
    printf("   sensitivity: drop-and-hold / slow-cool / two-step worst |ln err| %.4f\n", worst_s);

    // Mapping edge cases.
    {
        const double e = HEATWORK_KINETICS[widx("6")].e_j_mol;
        TEST_CHECK(witness_f_at_offset(0.8, 0.0, e, 10.0) == 0.0 && witness_f_at_offset(0.0, 1.0, e, 10.0) == 0.0,
                   "no S or no F gives 0");
        TEST_CHECK_NEAR(witness_f_at_offset(0.8, 1.0, e, 0.0), 0.8, 1e-12, "dT 0 leaves F");
        TEST_CHECK(isnan(witness_offset_for_f(0.0, 1.0, e, 1.0)), "inverse of F 0 is NaN");
    }
    heatwork_state_t z;
    heatwork_reset(&z);
    int allz = 1;
    for (int i = 0; i < HEATWORK_KINETICS_COUNT; i++) if (z.s[i] != 0.0) allz = 0;
    TEST_CHECK(allz, "heatwork_reset zeroes S_c");
    heatwork_accumulate(&z, 900.0f, true, 10.0f, true);
    TEST_CHECK(z.s[widx("010")] > 0.0, "S_c accumulates with F_c");
}

static void test_states(void)
{
    TEST_CHECK(witness_state_from_f(0.0) == WITNESS_UPRIGHT && witness_state_from_f(0.499) == WITNESS_UPRIGHT,
               "F < 0.50 Upright");
    TEST_CHECK(witness_state_from_f(0.50) == WITNESS_STARTING && witness_state_from_f(0.699) == WITNESS_STARTING,
               "0.50 <= F < 0.70 Starting");
    TEST_CHECK(witness_state_from_f(0.70) == WITNESS_HALF && witness_state_from_f(0.999) == WITNESS_HALF,
               "0.70 <= F < 1.00 Half");
    TEST_CHECK(witness_state_from_f(1.0) == WITNESS_DOWN && witness_state_from_f(5.0) == WITNESS_DOWN, "F >= 1 Down");
    TEST_CHECK(witness_state_from_f(NAN) == WITNESS_UPRIGHT && witness_state_from_f(-1.0) == WITNESS_UPRIGHT,
               "NaN/negative Upright");
    TEST_CHECK(witness_bend_from_f(0.3) == 0, "Upright bend 0");
    TEST_CHECK(witness_bend_from_f(0.50) == 0 && witness_bend_from_f(0.60) == 500 && witness_bend_from_f(0.70) == 0,
               "Starting bend 1000*(F-0.5)/0.2, Half starts at 0");
    TEST_CHECK(witness_bend_from_f(0.85) == 500 && witness_bend_from_f(0.97) == 900, "Half bend 1000*(F-0.7)/0.3");
    TEST_CHECK(witness_bend_from_f(1.0) == 0 && witness_bend_from_f(1.25) == 250 && witness_bend_from_f(2.5) == 1000 &&
                   witness_bend_from_f(1e9) == 1000,
               "Down bend 1000*min(1, F-1)");

    // Monotone clamp: a hotter cone is never more bent than a cooler one.
    {
        const double f[3] = {0.60, 1.20, 2.00}; // crossed fits
        witness_state_t st[3];
        int bend[3];
        witness_set_states(f, st, bend);
        TEST_CHECK(st[0] == WITNESS_STARTING && st[1] == WITNESS_STARTING && st[2] == WITNESS_STARTING,
                   "clamp: hotter cones capped at the cooler cone's state");
        TEST_CHECK(bend[0] == 500 && bend[1] == 500 && bend[2] == 500, "clamp: bend follows the clamped F");
        const double g[3] = {1.5, 0.9, 0.2};
        witness_set_states(g, st, bend);
        TEST_CHECK(st[0] == WITNESS_DOWN && st[1] == WITNESS_HALF && st[2] == WITNESS_UPRIGHT && bend[0] == 500,
                   "clamp leaves an ordered set alone");
    }

    // Chart-point moments: firing cones 018 to 13, guide Down, guard not Down.
    {
        const int lo = widx("018"), hi = widx("13");
        int checked = 0, guide_bad = 0, firing_bad = 0, guard_down = 0, guard_half = 0;
        for (int i = 0; i < HEATWORK_CHART_POINT_COUNT; i++) {
            const int fc = HEATWORK_CHART_POINTS[i].cone_index;
            if (fc < lo || fc > hi) continue;
            heatwork_state_t s;
            heatwork_reset(&s);
            wramp(&s, HEATWORK_CHART_POINTS[i].temp_c, HEATWORK_CHART_POINTS[i].rate_c_hr, 0.0f);
            const double f[3] = {s.f[guide_of(fc)], s.f[fc], s.f[guard_of(fc)]};
            witness_state_t st[3];
            witness_set_states(f, st, NULL);
            checked++;
            if (st[0] != WITNESS_DOWN) guide_bad++;
            if (st[1] < WITNESS_HALF) firing_bad++; // within fit error of F = 1
            if (st[2] == WITNESS_DOWN) guard_down++;
            if (st[2] == WITNESS_HALF) {
                guard_half++;
                printf("   GUARD_HALF_NOTE: firing cone %s at %.0f C/hr: guard reads Half (F %.3f)\n",
                       cone_table_get(fc)->cone_label, HEATWORK_CHART_POINTS[i].rate_c_hr, f[2]);
            }
            if (st[0] != WITNESS_DOWN || st[2] == WITNESS_DOWN)
                printf("   states miss: cone %s %.0f C/hr guide F %.3f firing F %.3f guard F %.3f\n",
                       cone_table_get(fc)->cone_label, HEATWORK_CHART_POINTS[i].rate_c_hr, f[0], f[1], f[2]);
        }
        TEST_CHECK(checked > 30, "chart-point moments checked");
        TEST_CHECK(guide_bad == 0, "chart point: guide cone Down");
        TEST_CHECK(firing_bad == 0, "chart point: firing cone Half or Down (F ~ 1 within fit error)");
        TEST_CHECK(guard_down == 0, "chart point: guard cone not Down");
        printf("   states: %d chart moments, %d guards read Half\n", checked, guard_half);
    }
}

static void test_hot_start(void)
{
    TEST_CHECK_NEAR(WITNESS_HOT_START_C, 400.0, 0.0, "hot-start threshold is 400 C");
    TEST_CHECK(!witness_reading_is_hot_start(400.0f) && witness_reading_is_hot_start(400.5f) &&
                   !witness_reading_is_hot_start(25.0f) && !witness_reading_is_hot_start(NAN),
               "hot start: first reading strictly above the threshold");
    // Missed history ambient -> WITNESS_HOT_START_C at 15 C/hr is under 0.02 F for cones 019 to 14.
    // Integrated here directly from HEATWORK_KINETICS with no 400 C floor (the estimator skips
    // samples under HEATWORK_MIN_TEMP_C, which would make this vacuous at the default threshold).
    heatwork_state_t s;
    heatwork_reset(&s);
    for (float t = 20.0f; t < WITNESS_HOT_START_C; t += 15.0f / 3600.0f * WDT_S) {
        const double tk = (double)t + HEATWORK_C_TO_K;
        for (int i = 0; i < HEATWORK_KINETICS_COUNT; i++)
            s.f[i] += exp(HEATWORK_KINETICS[i].ln_a_per_hr - HEATWORK_KINETICS[i].e_j_mol / (HEATWORK_R_J_MOL_K * tk)) *
                      (WDT_S / 3600.0);
    }
    double worst = 0.0;
    for (int i = widx("019"); i <= widx("14"); i++)
        if (s.f[i] > worst) worst = s.f[i];
    printf("   hot start: worst missed F (cones 019 to 14) at %.0f C = %.3g\n", (double)WITNESS_HOT_START_C, worst);
    TEST_CHECK(worst < 0.02, "missed history to the hot-start threshold < 0.02 F for cones 019 to 14");
    TEST_CHECK(s.f[widx("018")] < 0.02, "cone 018 missed history < 0.02 F");
}

static void test_hold_rate_record(void)
{
    // Record, not pass/fail: model minutes from the guard's chart-point F to Down at the firing
    // cone's 60 C/hr chart temperature. Orton's rule of thumb: 1-2 h to deform the next cone.
    for (int fc = widx("010"); fc <= widx("10"); fc++) {
        if (strstr(cone_table_get(fc)->cone_label, "HALF")) continue;
        const int g = guard_of(fc);
        const float tp = chart_temp(fc, 60.0f);
        if (tp < 0.0f) continue;
        heatwork_state_t s;
        heatwork_reset(&s);
        wramp(&s, tp, 60.0f, 0.0f);
        const double f0 = s.f[g];
        double mins = 0.0;
        while (s.f[g] < 1.0 && mins < 24.0 * 60.0) {
            heatwork_accumulate(&s, tp, true, WDT_S, true);
            mins += WDT_S / 60.0;
        }
        printf("   hold-rate record: firing cone %-4s guard %-4s chart-point F %.3f -> Down in %.1f min at %.0f C\n",
               cone_table_get(fc)->cone_label, cone_table_get(g)->cone_label, f0, mins, tp);
        TEST_CHECK(mins > 0.0 && mins < 24.0 * 60.0, "hold-rate record finite");
    }
}

void run_test_witness_cone(void)
{
    TEST_SECTION("witness_cone");
    TEST_CHECK(witness_firing_cone_valid(widx("018")) && witness_firing_cone_valid(widx("13")) &&
                   witness_firing_cone_valid(widx("6")) && !witness_firing_cone_valid(widx("019")) &&
                   !witness_firing_cone_valid(widx("14")) && !witness_firing_cone_valid(-1),
               "valid firing cones 018 to 13");
    test_sensitivity();
    test_states();
    test_hot_start();
    test_hold_rate_record();
}
