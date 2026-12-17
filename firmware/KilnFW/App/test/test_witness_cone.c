// WP1a/WP1b tests (docs/WITNESS_CONE_PLAN.md sec 9.1): sensitivity S_c, states, hot-start threshold,
// hold-rate record, forecast, cone set, inference. Pins are computed by re-integration of the model, not by the code under test.
//
// Sensitivity: |ln err| of F_c(dT) (effective-isothermal mapping, witness_f_at_offset) against exact
// re-integration, 780 cases (firing cones 010/04/6/10 and their guide/guard, ramps 15/60/150 C/hr,
// holds 0/15/30/60 min, dT -20..+50) plus drop-and-hold, slow-cool and two-step schedules. Bounds:
// 0.01 for every dT (measured worst 0.0054); the inverse witness_offset_for_f round-trips dT within 0.2 C.
//
// WP1b (forecast, cone set, inference): the lengthening and shortening pins are hand values from
// independent 1 s re-integration of the model (lengthening: plan sec 9.1; shortening: 60 C/hr to
// 1215 C, observed at the end of the ramp, cone 6 set 5/6/7: dT(F5=1) 27.30, dT(F6=1) -6.15,
// dT(F7=0.5) -4.59 C, so the interval is [-6.09, -4.65] and the firing cone needs 1.54 min of hold).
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
#include "../drivers/control/witness_tc.h"
#include "heatwork_chart_points.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/http/profiles_http_internal.h"
_Static_assert(WITNESS_DWELL_MAX_MIN == PROFILE_DWELL_MIN_MAX, "witness dwell max follows the profile limit");
#include <time.h>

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
    double worst = 0.0, worst_dt = 0.0;
    int cases = 0;
    // Effective-isothermal mapping (plan sec 3.1): one bound, 0.01, for every dT.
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
                        if (err > worst) worst = err;
                        const double be = fabs(back - dt);
                        if (be > worst_dt) worst_dt = be;
                        TEST_CHECK(err <= 0.01, "S_c: |ln err| of F_c(dT) <= 0.01");
                        TEST_CHECK(be <= 0.2, "offset inverse round trip within 0.2 C of the true dT");
                        cases++;
                    }
                }
            }
        }
    }
    printf("   sensitivity: %d cases, worst |ln err| %.4f; inverse dT error <= %.3f C\n", cases, worst, worst_dt);
    TEST_CHECK(cases > 100, "sensitivity cases ran");

    // Other schedules: drop-and-hold, slow cool, two-step (same 0.01 bound).
    static const sched_fn scheds[] = {sched_drop_hold, sched_slow_cool, sched_two_step};
    double worst_s = 0.0;
    int other_cases = 0;
    for (size_t li = 0; li < 4; li++) {
        const int fc = widx(labels[li]);
        const float tp = chart_temp(fc, 60.0f);
        if (tp < 0.0f) continue;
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
                    TEST_CHECK(err <= 0.01, "S_c: other schedules within 0.01");
                    other_cases++;
                }
            }
        }
    }
    TEST_CHECK(other_cases > 30, "other-schedule sensitivity cases ran");
    printf("   sensitivity: drop-and-hold / slow-cool / two-step worst |ln err| %.4f\n", worst_s);

    // Mapping edge cases.
    {
        const double e = HEATWORK_KINETICS[widx("6")].e_j_mol;
        TEST_CHECK(witness_f_at_offset(0.8, 0.0, e, 10.0) == 0.0 && witness_f_at_offset(0.0, 1.0, e, 10.0) == 0.0,
                   "no S or no F gives 0");
        TEST_CHECK_NEAR(witness_f_at_offset(0.8, 1.0, e, 0.0), 0.8, 1e-12, "dT 0 leaves F");
        TEST_CHECK(isnan(witness_offset_for_f(0.0, 1.0, e, 1.0)), "inverse of F 0 is NaN");
        // Edges of the closed form: T_e = 50000 K here, so F(dT -> infinity) = F*exp(E/(R*T_e)) = 2.06 F.
        const double te = 5.0e4, s_te = 3.0e5 * 1.0 / (HEATWORK_R_J_MOL_K * te * te);
        TEST_CHECK(witness_f_at_offset(1.0, s_te, 3.0e5, te) == 0.0 && witness_f_at_offset(1.0, s_te, 3.0e5, te + 10.0) == 0.0,
                   "dT >= T_e gives F 0");
        TEST_CHECK(witness_f_at_offset(1.0, s_te, 3.0e5, te - 1000.0) > 0.0, "dT under T_e gives F > 0");
        const double fmax = 1.0 * exp(3.0e5 / (HEATWORK_R_J_MOL_K * te));
        TEST_CHECK(isnan(witness_offset_for_f(1.0, s_te, 3.0e5, fmax * 1.01)), "f_th above F*exp(E/(R*T_e)) has no offset");
        TEST_CHECK(isfinite(witness_offset_for_f(1.0, s_te, 3.0e5, fmax * 0.99)), "f_th just under it has an offset");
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

// ---- WP1b: forecast, cone set, inference ----

// Reference: whole schedule re-integrated in 1 s steps through heatwork_accumulate at temperature - dt_c.
// Ramp temperatures are a + i*step in double (no float drift); every segment rate must be > 0.
static void ref_run(heatwork_state_t *s, const witness_seg_t *seg, int n, float start_c, double dt_c)
{
    double t = start_c;
    for (int i = 0; i < n; i++) {
        const double step = seg[i].rate_c_hr / 3600.0, to = seg[i].target_c, a = t;
        const double dir = to >= a ? 1.0 : -1.0;
        for (long k = 0; dir * (a + dir * (double)k * step) < dir * to; k++)
            heatwork_accumulate(s, (float)(a + dir * (double)k * step - dt_c), true, 1.0f, true);
        t = to;
        for (float m = 0.0f; m < seg[i].hold_min * 60.0f - 0.5f; m += 1.0f)
            heatwork_accumulate(s, (float)(t - dt_c), true, 1.0f, true);
    }
}

static double rel_err(double a, double ref) { return fabs(a - ref) / ref; }

static double fc(int c, double dt, const witness_fc_in_t *in) { return witness_forecast_f(c, 0.0, 0.0, dt, in); }

// Seconds along the reference (1 s steps from the state at t_c, then sg's ramp and hold) until F of cone c
// reaches f_th; -1 if not within max_s.
static double ref_time_to(heatwork_state_t s, int c, double f_th, double t_c, const witness_seg_t *sg, double max_s)
{
    double t = t_c, sec = 0.0;
    const double step = sg->rate_c_hr / 3600.0;
    while (s.f[c] < f_th && sec < max_s) {
        if (t < sg->target_c) {
            heatwork_accumulate(&s, (float)t, true, 1.0f, true);
            t += step;
        } else {
            heatwork_accumulate(&s, sg->target_c, true, 1.0f, true);
        }
        sec += 1.0;
    }
    return s.f[c] >= f_th ? sec : -1.0;
}

static void test_forecast(void)
{
    static const char *const labels[] = {"6", "010", "04"};
    static const double dts[] = {0.0, 14.3, -9.0};
    const witness_seg_t sched[2] = {{1000.0f, 60.0f, 60.0f}, {1200.0f, 100.0f, 20.0f}};
    TEST_CHECK(witness_peak_index(sched, 2) == 1, "peak index: highest target");
    const witness_seg_t tie[3] = {{1200.0f, 60.0f, 0.0f}, {900.0f, 60.0f, 0.0f}, {1200.0f, 60.0f, 5.0f}};
    TEST_CHECK(witness_peak_index(tie, 3) == 2 && witness_peak_index(tie, 0) == -1, "peak index: later on a tie, -1 empty");
    double worst = 0.0;
    int cases = 0;
    for (size_t li = 0; li < 3; li++) {
        const int c = widx(labels[li]);
        for (size_t di = 0; di < 3; di++) {
            witness_fc_in_t in = {.seg = sched, .n = 2, .start_c = 20.0f, .peak_idx = 1, .peak_hold_min = 20.0f};
            heatwork_state_t ref;
            heatwork_reset(&ref);
            ref_run(&ref, sched, 2, 20.0f, dts[di]);
            const double e = rel_err(fc(c, dts[di], &in), ref.f[c]);
            if (e > worst) worst = e;
            TEST_CHECK(e < 0.005, "forecast from ambient equals 1 s re-integration within 0.5 %");
            cases++;

            // From a mid-ramp state (F, S at dT 0): the F_c(dT) mapping adds its own (<= 0.0054 ln) error.
            heatwork_state_t mid;
            heatwork_reset(&mid);
            ref_run(&mid, sched, 1, 20.0f, 0.0);
            for (float t = 1000.0f; t < 1100.0f; t += 100.0f / 3600.0f) heatwork_accumulate(&mid, t, true, 1.0f, true);
            const witness_seg_t rest[1] = {{1200.0f, 100.0f, 20.0f}};
            witness_fc_in_t in2 = {.seg = rest, .n = 1, .start_c = 1100.0f, .peak_idx = 0, .peak_hold_min = 20.0f};
            const double em = rel_err(witness_forecast_f(c, mid.f[c], mid.s[c], dts[di], &in2), ref.f[c]);
            if (em > worst) worst = em;
            TEST_CHECK(em < 0.015, "forecast from a mid-ramp state within 1.5 % of the full re-integration");
            cases++;
        }
    }
    printf("   forecast: %d cases, worst relative error %.4f\n", cases, worst);

    const int c6 = widx("6");
    witness_fc_in_t base = {.seg = sched, .n = 2, .start_c = 20.0f, .peak_idx = 1, .peak_hold_min = 20.0f};
    const double f0 = fc(c6, 0.0, &base);
    // Free cool (falling rate 0) takes zero time.
    const witness_seg_t zt[4] = {{1000.0f, 60.0f, 60.0f}, {1200.0f, 100.0f, 20.0f}, {500.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 0.0f}};
    witness_fc_in_t inz = base;
    inz.seg = zt;
    inz.n = 4;
    TEST_CHECK_NEAR(fc(c6, 0.0, &inz), f0, 1e-12, "free-cool (falling rate 0) segments count as no time");

    // Rising rate 0 = no ramp-rate limit: climbs at fast_rate_c_hr, 60 C/hr when that is unset or invalid.
    {
        const witness_seg_t r0[2] = {{1000.0f, 0.0f, 0.0f}, {1200.0f, 60.0f, 10.0f}};
        const witness_seg_t r60[2] = {{1000.0f, 60.0f, 0.0f}, {1200.0f, 60.0f, 10.0f}};
        const witness_seg_t r200[2] = {{1000.0f, 200.0f, 0.0f}, {1200.0f, 60.0f, 10.0f}};
        witness_fc_in_t i0 = {.seg = r0, .n = 2, .start_c = 20.0f, .peak_idx = 1, .peak_hold_min = 10.0f};
        witness_fc_in_t i60 = {.seg = r60, .n = 2, .start_c = 20.0f, .peak_idx = 1, .peak_hold_min = 10.0f};
        witness_fc_in_t i200 = {.seg = r200, .n = 2, .start_c = 20.0f, .peak_idx = 1, .peak_hold_min = 10.0f};
        TEST_CHECK_NEAR(fc(c6, 0.0, &i0), fc(c6, 0.0, &i60), 1e-12, "rising rate 0, no fast rate: 60 C/hr");
        i0.fast_rate_c_hr = NAN;
        TEST_CHECK_NEAR(fc(c6, 0.0, &i0), fc(c6, 0.0, &i60), 1e-12, "non-finite fast rate: 60 C/hr");
        i0.fast_rate_c_hr = 200.0f;
        TEST_CHECK_NEAR(fc(c6, 0.0, &i0), fc(c6, 0.0, &i200), 1e-12, "rising rate 0 climbs at the caller's fast rate");
        heatwork_state_t ref;
        heatwork_reset(&ref);
        ref_run(&ref, r200, 2, 20.0f, 0.0);
        TEST_CHECK(rel_err(fc(c6, 0.0, &i0), ref.f[c6]) < 0.005, "fast-rate ramp matches 1 s re-integration");
        TEST_CHECK(fc(c6, 0.0, &i0) < fc(c6, 0.0, &i60), "a faster climb gives less heat work");
        const witness_seg_t fall0[3] = {{1000.0f, 60.0f, 0.0f}, {600.0f, 0.0f, 0.0f}, {1000.0f, 0.0f, 5.0f}};
        const witness_seg_t fall1[3] = {{1000.0f, 60.0f, 0.0f}, {600.0f, 0.0f, 0.0f}, {1000.0f, 120.0f, 5.0f}};
        witness_fc_in_t ifl = {.seg = fall0, .n = 3, .start_c = 20.0f, .peak_idx = -1, .fast_rate_c_hr = 120.0f};
        witness_fc_in_t ifl1 = ifl;
        ifl1.seg = fall1;
        TEST_CHECK_NEAR(fc(c6, 0.0, &ifl), fc(c6, 0.0, &ifl1), 1e-12, "free cool, then a rising rate 0 climb at the fast rate");
    }

    // Trim slew INSIDE the peak hold (the dwell timer runs during it, sec 4.8): a 12 C slew at 60 C/hr takes 12 of
    // the 30 hold minutes, the other 18 are held at the goal. Equals the explicit ramp, slew, shorter hold.
    const witness_seg_t peak1[1] = {{1200.0f, 60.0f, 0.0f}};
    witness_fc_in_t it = {.seg = peak1, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 30.0f,
                          .trim_now_c = 0.0f, .trim_final_c = 12.0f, .trim_slew_c_hr = 60.0f};
    {
        const witness_seg_t expl[2] = {{1200.0f, 60.0f, 0.0f}, {1212.0f, 60.0f, 18.0f}};
        witness_fc_in_t ie = {.seg = expl, .n = 2, .start_c = 20.0f, .peak_idx = -1};
        TEST_CHECK_NEAR(fc(c6, 5.0, &it), fc(c6, 5.0, &ie), 1e-12, "trim slew runs inside the hold: 30 min = 12 slewing + 18 at the goal");
        const witness_seg_t outside[2] = {{1200.0f, 60.0f, 0.0f}, {1212.0f, 60.0f, 30.0f}};
        witness_fc_in_t io = {.seg = outside, .n = 2, .start_c = 20.0f, .peak_idx = -1};
        TEST_CHECK(fc(c6, 5.0, &it) < fc(c6, 5.0, &io) - 1e-6, "the slew is not added on top of the hold");
        it.peak_hold_min = 6.0f; // hold ends mid-slew
        const witness_seg_t part[2] = {{1200.0f, 60.0f, 0.0f}, {1206.0f, 60.0f, 0.0f}};
        witness_fc_in_t ip = {.seg = part, .n = 2, .start_c = 20.0f, .peak_idx = -1};
        TEST_CHECK_NEAR(fc(c6, 5.0, &it), fc(c6, 5.0, &ip), 1e-12, "hold shorter than the slew ends mid-slew at 1206 C");
        it.peak_hold_min = 30.0f;
        it.trim_slew_c_hr = 0.0f; // steps in at once: no slew time, the whole hold at the goal
        heatwork_state_t r;
        heatwork_reset(&r);
        const witness_seg_t up[1] = {{1200.0f, 60.0f, 0.0f}};
        ref_run(&r, up, 1, 20.0f, 5.0);
        for (int i = 0; i < 30 * 60; i++) heatwork_accumulate(&r, 1212.0f - 5.0f, true, 1.0f, true);
        TEST_CHECK(rel_err(fc(c6, 5.0, &it), r.f[c6]) < 0.005, "an instant trim holds the whole hold at the goal");
        it.trim_slew_c_hr = 60.0f;
    }

    {   // Decision 69 (MED-2a): an odd zone's trim grows in the ramp at the odd slew (2x, <= 240 C/h), so the own setpoint climbs at the ramp rate plus the slew
        witness_fc_in_t od = it;
        od.odd_traj = true;
        od.peak_hold_min = 30.0f;
        const double d = 1200.0 - 20.0, gain = 12.0; // 120 C/h over 19.7 h would be 2360 C: the goal (12 C) bounds it
        const witness_seg_t grown[1] = {{1212.0f, (float)(60.0 * (d + gain) / d), 30.0f}};
        witness_fc_in_t ig = {.seg = grown, .n = 1, .start_c = 20.0f, .peak_idx = -1};
        TEST_CHECK_NEAR(fc(c6, 5.0, &od), fc(c6, 5.0, &ig), 1e-9, "d69: the odd zone's trim is fully grown by the time the ramp arrives (the ramp climbs a little faster to the higher goal)");
        TEST_CHECK(fc(c6, 5.0, &od) > fc(c6, 5.0, &it) + 1e-6, "d69: an odd zone forecasts more F than the same trim slewing from the hold at the finish rate");
        witness_fc_in_t fin = it;
        fin.trim_now_c = 12.0f;
        witness_fc_in_t fino = fin;
        fino.odd_traj = true;
        TEST_CHECK_NEAR(fc(c6, 5.0, &fin), fc(c6, 5.0, &fino), 1e-12, "d69: nothing left to grow: odd_traj changes nothing");
        witness_fc_in_t neg = it;
        neg.trim_final_c = -12.0f;
        witness_fc_in_t nego = neg;
        nego.odd_traj = true;
        TEST_CHECK(fc(c6, 5.0, &nego) < fc(c6, 5.0, &neg) - 1e-12 && fc(c6, 5.0, &nego) > fc(c6, 5.0, &neg) * 0.8, "d69 LOW-1: a lowering trim does not grow in the ramp (only the slew in the hold is faster)");
        TEST_CHECK(witness_tc_odd_slew_c_hr(60.0f) == 120.0f && witness_tc_odd_slew_c_hr(200.0f) == 240.0f && witness_tc_odd_slew_c_hr(300.0f) == 300.0f &&
                   witness_tc_odd_slew_c_hr(0.0f) == 0.0f, "d69 LOW-4: the odd slew is 2x, at most 240 C/h, never below the finish rate");
    }

    // Dwelling in the peak. Stalled 10 C under the target: held at what it reaches.
    witness_fc_in_t id = {.seg = peak1, .n = 1, .start_c = 1190.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 30.0f,
                          .stalled_peak = true};
    heatwork_state_t hr;
    heatwork_reset(&hr);
    for (int i = 0; i < 30 * 60; i++) heatwork_accumulate(&hr, 1190.0f, true, 1.0f, true);
    TEST_CHECK(rel_err(fc(c6, 0.0, &id), hr.f[c6]) < 0.001, "stalled dwell holds at the reached temperature");
    {   // WP2e C5: without the stalled input the same zone is forecast at the planned setpoint (1200 C, 10 C hotter)
        witness_fc_in_t in2 = id;
        in2.stalled_peak = false;
        heatwork_state_t h2;
        heatwork_reset(&h2);
        for (int i = 0; i < 30 * 60; i++) heatwork_accumulate(&h2, 1200.0f, true, 1.0f, true);
        TEST_CHECK(rel_err(fc(c6, 0.0, &in2), h2.f[c6]) < 0.001, "C5: not stalled: a dwelling zone below target is forecast at the target");
        TEST_CHECK(fc(c6, 0.0, &in2) > fc(c6, 0.0, &id) * 1.15, "C5: the planned setpoint forecasts clearly more F than the stalled one");
    }
    // Overshooting zone (1210 C, target 1200 C) with the trim slewing at 60 C/hr: the slew starts at 1200 C
    // (a jump down, zero time, not a ramp), takes 10 min to 1210, then holds 20 min.
    id.start_c = 1210.0f;
    id.trim_final_c = 10.0f;
    id.trim_slew_c_hr = 60.0f;
    {
        const witness_seg_t ex[2] = {{1200.0f, 60.0f, 0.0f}, {1210.0f, 60.0f, 20.0f}};
        witness_fc_in_t ie = {.seg = ex, .n = 2, .start_c = 1200.0f, .peak_idx = -1};
        TEST_CHECK_NEAR(fc(c6, 0.0, &id), fc(c6, 0.0, &ie), 1e-12,
                        "overshooting dwelling zone: slew starts at goal - trim step, the gap is a jump");
    }
    // Stalled under the target with a trim to slew in: the slew starts at the zone temperature.
    id.start_c = 1190.0f;
    {
        const witness_seg_t ex[2] = {{1190.0f, 60.0f, 0.0f}, {1200.0f, 60.0f, 20.0f}};
        witness_fc_in_t ie = {.seg = ex, .n = 2, .start_c = 1190.0f, .peak_idx = -1};
        TEST_CHECK_NEAR(fc(c6, 0.0, &id), fc(c6, 0.0, &ie), 1e-12, "stalled dwelling zone slews from where it is to what it reaches");
    }
    // Above the target with no trim: held at the target.
    id.start_c = 1210.0f;
    id.trim_final_c = 0.0f;
    heatwork_reset(&hr);
    for (int i = 0; i < 30 * 60; i++) heatwork_accumulate(&hr, 1200.0f, true, 1.0f, true);
    TEST_CHECK(rel_err(fc(c6, 0.0, &id), hr.f[c6]) < 0.001, "dwell above the target holds at the target");
    id.peak_idx = 1;
    TEST_CHECK(isnan(fc(c6, 0.0, &id)), "dwelling_peak with peak_idx != 0 is bad input");

    // f_now > 0 with no sensitivity: kept at dT 0, unknown otherwise.
    {
        witness_fc_in_t in0 = {.seg = peak1, .n = 1, .start_c = 1200.0f, .peak_idx = 0, .peak_hold_min = 0.0f};
        TEST_CHECK_NEAR(witness_forecast_f(c6, 0.7, 0.0, 0.0, &in0), 0.7, 1e-12, "F kept at dT 0 even with S = 0");
        TEST_CHECK(isnan(witness_forecast_f(c6, 0.7, 0.0, 5.0, &in0)), "F at an offset without S is NaN");
    }

    // Hold minutes to Half / Down: exact (linear in the hold at the goal), 0 when already there, INFINITY when cold.
    witness_fc_in_t ih = {.seg = peak1, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 0.0f};
    const double dn = witness_hold_min_to_f(c6, 0.0, 0.0, 0.0, &ih, WITNESS_F_DOWN);
    const double hf = witness_hold_min_to_f(c6, 0.0, 0.0, 0.0, &ih, WITNESS_F_HALF);
    ih.peak_hold_min = (float)dn;
    TEST_CHECK(dn > 0.0 && isfinite(dn) && hf >= 0.0 && hf < dn, "hold to Half < hold to Down, both finite");
    TEST_CHECK_NEAR(fc(c6, 0.0, &ih), 1.0, 1e-3, "forecast at the hold minutes is F = 1");
    TEST_CHECK(witness_hold_min_to_f(c6, 5.0, 1.0, 0.0, &ih, 1.0) == 0.0, "already down: 0 min");
    const witness_seg_t cold[1] = {{350.0f, 60.0f, 0.0f}};
    witness_fc_in_t ic = {.seg = cold, .n = 1, .start_c = 20.0f, .peak_idx = 0};
    TEST_CHECK(isinf(witness_hold_min_to_f(c6, 0.0, 0.0, 0.0, &ic, 1.0)), "no heat work at the hold temperature: INFINITY");
    TEST_CHECK(isnan(witness_forecast_f(-1, 0.0, 0.0, 0.0, &ic)) && isnan(witness_forecast_f(c6, 0.0, 0.0, 0.0, NULL)),
               "bad input is NaN");
    // With a slew inside the hold F is not linear in the hold: a target reached mid-slew and one after it.
    {
        witness_fc_in_t is = {.seg = peak1, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 0.0f,
                              .trim_final_c = 12.0f, .trim_slew_c_hr = 60.0f}; // the slew takes 12 min
        const double a = fc(c6, 0.0, &is);
        is.peak_hold_min = 6.0f;
        const double mid_f = fc(c6, 0.0, &is);
        is.peak_hold_min = 30.0f;
        const double late_f = fc(c6, 0.0, &is);
        TEST_CHECK_NEAR(witness_hold_min_to_f(c6, 0.0, 0.0, 0.0, &is, mid_f), 6.0, 0.01, "hold to an F reached mid-slew");
        TEST_CHECK_NEAR(witness_hold_min_to_f(c6, 0.0, 0.0, 0.0, &is, late_f), 30.0, 0.01, "hold to an F reached after the slew");
        TEST_CHECK(witness_hold_min_to_f(c6, 0.0, 0.0, 0.0, &is, a) == 0.0, "hold to the F already there is 0");
    }

    // Time from now to Half / Down along the schedule (half_in / down_in), against 1 s re-integration.
    {
        heatwork_state_t st;
        heatwork_reset(&st);
        const witness_seg_t ramp1000[1] = {{1000.0f, 60.0f, 0.0f}};
        ref_run(&st, ramp1000, 1, 20.0f, 0.0); // now: at 1000 C
        const witness_seg_t go[1] = {{1250.0f, 60.0f, 10.0f}};
        witness_fc_in_t ig = {.seg = go, .n = 1, .start_c = 1000.0f, .peak_idx = 0, .peak_hold_min = 10.0f};
        const double want_d = ref_time_to(st, c6, 1.0, 1000.0, &go[0], 40000.0);
        const double want_h = ref_time_to(st, c6, 0.7, 1000.0, &go[0], 40000.0);
        const double got_d = witness_down_in(c6, st.f[c6], st.s[c6], 0.0, &ig);
        const double got_h = witness_half_in(c6, st.f[c6], st.s[c6], 0.0, &ig);
        printf("   time to Half/Down mid-ramp: %.0f/%.0f s (reference %.0f/%.0f)\n", got_h, got_d, want_h, want_d);
        TEST_CHECK(want_d > 0.0 && fabs(got_d - want_d) < 30.0 && fabs(got_h - want_h) < 30.0, "mid-ramp crossing within 30 s of re-integration");
        TEST_CHECK(got_h < got_d, "Half before Down");
        // Crossing inside the hold: 1210 C, 2 h hold.
        heatwork_state_t s2;
        heatwork_reset(&s2);
        const witness_seg_t r1100[1] = {{1100.0f, 60.0f, 0.0f}};
        ref_run(&s2, r1100, 1, 20.0f, 0.0);
        const witness_seg_t hold1150[1] = {{1210.0f, 60.0f, 120.0f}};
        witness_fc_in_t ihd = {.seg = hold1150, .n = 1, .start_c = 1100.0f, .peak_idx = 0, .peak_hold_min = 120.0f};
        const double want = ref_time_to(s2, c6, 1.0, 1100.0, &hold1150[0], 30000.0);
        const double got = witness_down_in(c6, s2.f[c6], s2.s[c6], 0.0, &ihd);
        printf("   time to Down inside a hold: %.0f s (reference %.0f)\n", got, want);
        TEST_CHECK(want > 6600.0 + 60.0 && fabs(got - want) < 0.005 * want, "crossing inside the hold within 0.5 % of re-integration");
        // Already there, never reached, bad input.
        TEST_CHECK(witness_down_in(c6, 1.5, 1.0, 0.0, &ihd) == 0.0 && witness_half_in(c6, 1.5, 1.0, 0.0, &ihd) == 0.0, "already there: 0 s");
        const witness_seg_t lowp[1] = {{900.0f, 60.0f, 60.0f}};
        witness_fc_in_t il = {.seg = lowp, .n = 1, .start_c = 900.0f, .peak_idx = 0, .peak_hold_min = 60.0f};
        TEST_CHECK(witness_down_in(c6, 0.1, 1.0, 0.0, &il) == -1.0, "not reached before the schedule ends: -1");
        TEST_CHECK(isnan(witness_down_in(-1, 0.0, 0.0, 0.0, &il)) && isnan(witness_down_in(c6, 0.0, 0.0, 0.0, NULL)), "bad input: NaN");
        const double behind = witness_down_in(c6, st.f[c6], st.s[c6], 14.3, &ig);
        TEST_CHECK(behind > got_d || behind == -1.0, "cones behind the estimate reach Down later (or not at all)");
    }

    // Step budget: a ramp is stepped by temperature (<= 2 C, <= 60 s) and capped per segment.
    {
        const witness_seg_t slow[1] = {{1200.0f, 0.01f, 0.0f}};
        witness_fc_in_t isl = {.seg = slow, .n = 1, .start_c = 20.0f, .peak_idx = 0};
        const long steps = witness_forecast_step_count(&isl);
        TEST_CHECK(steps > 0 && steps <= 2000, "0.01 C/hr ramp: at most 2000 steps, never unbounded");
        TEST_CHECK(isfinite(fc(c6, 0.0, &isl)), "0.01 C/hr ramp still forecasts");
        // 15 C/hr from 20 to 1222 C is 4808 one-minute steps: capped to 2000, still within 0.5 % of 1 s re-integration.
        {
            const witness_seg_t slow15[1] = {{1222.0f, 15.0f, 0.0f}};
            witness_fc_in_t i15 = {.seg = slow15, .n = 1, .start_c = 20.0f, .peak_idx = 0};
            heatwork_state_t r15;
            heatwork_reset(&r15);
            ref_run(&r15, slow15, 1, 20.0f, 0.0);
            TEST_CHECK(witness_forecast_step_count(&i15) == 2000, "15 C/hr to 1222 C hits the 2000 step cap");
            TEST_CHECK(rel_err(fc(c6, 0.0, &i15), r15.f[c6]) < 0.005, "capped 15 C/hr forecast within 0.5 % of re-integration");
        }
        long counts[4];
        static const float rates[4] = {15.0f, 60.0f, 150.0f, 1000.0f};
        for (int i = 0; i < 4; i++) {
            const witness_seg_t sg[1] = {{1222.0f, rates[i], 0.0f}};
            witness_fc_in_t in = {.seg = sg, .n = 1, .start_c = 20.0f, .peak_idx = 0};
            counts[i] = witness_forecast_step_count(&in);
        }
        printf("   step count to 1222 C: 15 C/hr %ld, 60 C/hr %ld, 150 C/hr %ld, 1000 C/hr %ld steps per cone\n", counts[0], counts[1],
               counts[2], counts[3]);
    }
}

static void cone_label_enc(int cone, char *buf, size_t n)
{
    if (cone == -128) snprintf(buf, n, "Unrated");
    else if (cone < 0) snprintf(buf, n, "0%d", -cone);
    else snprintf(buf, n, "%d", cone);
}

// Parses the shipped builtin catalogue (profiles_builtin_table.inc) as text: code, rated cone, segments, and
// prints one BUILTIN_ROW line per entry (the source of docs/WITNESS_CONE_BUILTINS.md).
static void test_builtin_table(void)
{
    char *path = test_resolve_from_here(__FILE__, "../drivers/persist/profiles_builtin_table.inc");
    char *text = path ? test_read_whole_file(path) : NULL;
    free(path);
    TEST_CHECK(text != NULL, "builtin catalogue source found");
    if (!text) return;
    int entries = 0, ok_sets = 0, rated_match = 0, rated = 0;
    const clock_t t0 = clock();
    char *p = text;
    while ((p = strstr(p, ".code = \"")) != NULL) {
        char *end = strstr(p + 8, ".code = \"");
        char code[32] = {0};
        sscanf(p, ".code = \"%31[^\"]\"", code);
        witness_seg_t seg[16];
        int n = 0, cone = -128;
        char *cp = strstr(p, ".cone = ");
        if (cp && (!end || cp < end) && strncmp(cp + 8, "PROFILES_BUILTIN_CONE_UNRATED", 29) != 0) cone = atoi(cp + 8);
        char *sp = p;
        while ((sp = strstr(sp, ".target_c = ")) != NULL && (!end || sp < end) && n < 16) {
            float tc = 0.0f, rate = 0.0f;
            unsigned dwell = 0;
            if (sscanf(sp, ".target_c = %ff, .ramp_c_per_hr = %ff, .dwell_min = %u", &tc, &rate, &dwell) == 3) {
                seg[n].target_c = tc;
                seg[n].rate_c_hr = rate;
                seg[n].hold_min = (float)dwell;
                n++;
            }
            sp += 10;
        }
        entries++;
        const int pk = witness_peak_index(seg, n);
        witness_cone_set_t cs;
        const bool el = n > 0 && witness_select_cone_set(seg, n, 0.0f, &cs);
        char rb[16];
        cone_label_enc(cone, rb, sizeof rb);
        const char *comp = el ? cone_table_get(cs.firing)->cone_label : "ineligible";
        if (el) ok_sets++;
        if (el && cone != -128) {
            rated++;
            if (strcmp(rb, comp) == 0) rated_match++;
        }
        printf("   BUILTIN_ROW|%s|%s|%s|%.0f|%.0f|%.0f\n", code, rb, comp, pk >= 0 ? (double)seg[pk].target_c : 0.0,
               pk >= 0 ? (double)seg[pk].rate_c_hr : 0.0, pk >= 0 ? (double)seg[pk].hold_min : 0.0);
        if (!end) break;
        p = end;
    }
    const double ms = 1000.0 * (double)(clock() - t0) / CLOCKS_PER_SEC;
    printf("   builtin catalogue: %d entries, %d eligible sets, %d/%d rated cones equal the computed firing cone; %.2f ms per cone-set selection\n",
           entries, ok_sets, rated_match, rated, entries ? ms / entries : 0.0);
    TEST_CHECK(entries >= 25, "builtin catalogue parsed (>= 25 entries)");
    TEST_CHECK(ok_sets > 0, "some builtin has an eligible cone set");
    free(text);
}

static void test_cone_set(void)
{
    const int lo = widx("018"), hi = widx("13"), c6 = widx("6");
    int checked = 0, miss = 0;
    for (int i = 0; i < HEATWORK_CHART_POINT_COUNT; i++) {
        const int fcone = HEATWORK_CHART_POINTS[i].cone_index;
        if (fcone < lo || fcone > hi) continue;
        if (strstr(cone_table_get(fcone)->cone_label, "HALF")) continue; // decision 45: a half cone is never the firing cone (below)
        const float rate = HEATWORK_CHART_POINTS[i].rate_c_hr;
        const witness_seg_t sg[1] = {{HEATWORK_CHART_POINTS[i].temp_c, rate, 0.0f}};
        witness_cone_set_t cs;
        const bool ok = witness_select_cone_set(sg, 1, 0.0f, &cs);
        checked++;
        if (!ok || cs.firing != fcone || cs.guide != witness_neighbour_cone(fcone, -1) || cs.guard != witness_neighbour_cone(fcone, 1)) {
            miss++;
            printf("   cone-set miss: chart cone %s at %.0f C/hr -> firing %d\n", cone_table_get(fcone)->cone_label, rate, ok ? cs.firing : -1);
        }
    }
    TEST_CHECK(checked > 30, "cone-set chart points checked (15, 60 and 150 C/hr)");
    TEST_CHECK(miss == 0, "0 min hold: firing cone is the chart-closest cone at the peak rate (15, 60, 150 C/hr)");

    // Decision 45 (owner 2026-12-14): a half cone is never the firing cone. At each half cone's own chart temperature
    // the half cone's F is within 0.883..1.043 of 1 and would be the forecast-closest by |ln F| in every case below;
    // the whole cone nearest 1 must be chosen instead. Hand values: 5HALF at 60 C/hr (F 0.999, a hair under the
    // chart point): cone 5 (F 2.03, the whole cone nearest 1 by |ln F|, cone 6 is at 0.4); 5HALF at 15 C/hr: cone 5.
    {
        int halfs = 0, bad = 0;
        for (int i = 0; i < HEATWORK_CHART_POINT_COUNT; i++) {
            const int hc = HEATWORK_CHART_POINTS[i].cone_index;
            if (!strstr(cone_table_get(hc)->cone_label, "HALF")) continue;
            const witness_seg_t sg[1] = {{HEATWORK_CHART_POINTS[i].temp_c, HEATWORK_CHART_POINTS[i].rate_c_hr, 0.0f}};
            const witness_fc_in_t fin = {.seg = sg, .n = 1, .start_c = 20.0f, .peak_idx = 0};
            const double fh = witness_forecast_f(hc, 0.0, 0.0, 0.0, &fin);
            double fbest = 1e9;
            for (int c = 0; c < HEATWORK_KINETICS_COUNT; c++)
                if (!strstr(cone_table_get(c)->cone_label, "HALF")) {
                    const double f = witness_forecast_f(c, 0.0, 0.0, 0.0, &fin);
                    if (fabs(log(f)) < fabs(log(fbest))) fbest = f;
                }
            if (!(fabs(log(fh)) < fabs(log(fbest)))) continue; // the half cone is not the closest here
            witness_cone_set_t hs;
            const bool ok = witness_select_cone_set(sg, 1, 0.0f, &hs);
            halfs++;
            if (ok && (strstr(cone_table_get(hs.firing)->cone_label, "HALF") || strstr(cone_table_get(hs.guard)->cone_label, "HALF") ||
                       strstr(cone_table_get(hs.guide)->cone_label, "HALF")))
                bad++;
        }
        TEST_CHECK(halfs >= 5 && bad == 0, "half cone is the closest forecast match: a whole cone is chosen (never a half firing cone)");
        const witness_seg_t h60[1] = {{chart_temp(widx("5HALF"), 60.0f), 60.0f, 0.0f}};
        witness_cone_set_t hs;
        TEST_CHECK(witness_select_cone_set(h60, 1, 0.0f, &hs) && hs.firing == widx("5") && hs.guard == widx("6") && hs.guide == widx("4"),
                   "5HALF chart temperature at 60 C/hr: firing cone 5 (not 5HALF), guide 4, guard 6");
    }
    // A long hold picks a hotter cone; the chart cone for the peak temperature stays the same.
    const float t6 = chart_temp(c6, 60.0f);
    const witness_seg_t lng[2] = {{t6, 60.0f, 120.0f}, {t6 - 100.0f, 0.0f, 0.0f}};
    witness_cone_set_t cs;
    TEST_CHECK(witness_select_cone_set(lng, 1, 0.0f, &cs) && cs.firing > c6, "120 min hold at the cone 6 chart temperature picks a hotter cone");
    TEST_CHECK(witness_select_cone_set(lng, 2, 0.0f, &cs) && cs.firing > c6, "a free cool after the peak does not change it");
    const witness_seg_t two[2] = {{900.0f, 60.0f, 30.0f}, {t6, 60.0f, 0.0f}};
    TEST_CHECK(witness_select_cone_set(two, 2, 0.0f, &cs) && cs.firing == c6 && cs.guide == widx("5") && cs.guard == widx("7"),
               "cone 6: guide 5 (5HALF skipped), guard 7");

    // Ineligible: far below, empty, and above the chart range (the fits extrapolate: cone 10 would read closest
    // at 1500 C, F 2932; the |ln F| <= ln 4 rule refuses it). 1340 C is cone 13 and still eligible.
    const witness_seg_t low[1] = {{500.0f, 60.0f, 0.0f}}, high[1] = {{1500.0f, 60.0f, 0.0f}}, c13[1] = {{1340.0f, 60.0f, 0.0f}};
    TEST_CHECK(!witness_select_cone_set(low, 1, 0.0f, &cs) && cs.firing == -1, "peak far below cone 018: ineligible");
    TEST_CHECK(!witness_select_cone_set(high, 1, 0.0f, &cs) && cs.guard == -1, "peak 1500 C: ineligible (cone_range)");
    TEST_CHECK(witness_select_cone_set(c13, 1, 0.0f, &cs) && cs.firing == widx("13") && cs.guard == widx("14"),
               "peak 1340 C: cone 13 set, still eligible");
    TEST_CHECK(!witness_select_cone_set(low, 0, 0.0f, &cs) && !witness_select_cone_set(NULL, 1, 0.0f, &cs), "empty schedule: ineligible");

    // Guard is always the next-hotter cone, also for firing cones 1 and 2 (owner 2026-12-13).
    TEST_CHECK(witness_neighbour_cone(widx("1"), 1) == widx("2") && witness_neighbour_cone(widx("2"), 1) == widx("3") &&
                   witness_neighbour_cone(widx("1"), -1) == widx("01"),
               "neighbours of cones 1 and 2");
    // 05HALF sits between 06 and 05; 5HALF between 5 and 6.
    TEST_CHECK(witness_neighbour_cone(widx("06"), 1) == widx("05") && witness_neighbour_cone(widx("05"), -1) == widx("06") &&
                   witness_neighbour_cone(widx("5"), 1) == widx("6") && witness_neighbour_cone(widx("6"), -1) == widx("5") &&
                   witness_neighbour_cone(0, -1) == -1 && witness_neighbour_cone(cone_table_count() - 1, 1) == -1 &&
                   witness_neighbour_cone(3, 0) == -1,
               "half cones skipped as neighbours, ends -1");

    // |ln F| ties go to the cooler cone; non-positive F skipped.
    const double tie1[3] = {0.5, 2.0, 4.0}, tie2[2] = {2.0, 0.5}, near1[2] = {0.5, 0.9}, none[2] = {0.0, -1.0};
    TEST_CHECK(witness_pick_closest(tie1, 3) == 0 && witness_pick_closest(tie2, 2) == 0 && witness_pick_closest(near1, 2) == 1 &&
                   witness_pick_closest(none, 2) == -1,
               "pick closest to F = 1 by |ln F|, tie to the cooler cone");
    const double tie3[3] = {0.5, 2.0, 1.0}, tie4[2] = {0.5, 2.0};
    TEST_CHECK(witness_pick_closest(tie3, 3) == 2 && witness_pick_closest(tie4, 2) == 0, "tie pick");
    // Each clause of the eligibility rule on its own (synthetic F).
    TEST_CHECK(witness_cone_set_eligible(3.0, 1.1, 0.5), "eligible: bracketed and near 1");
    TEST_CHECK(!witness_cone_set_eligible(40.0, 5.0, 0.5), "only the ln 4 clause refuses: F_firing 5, bracket holds");
    TEST_CHECK(!witness_cone_set_eligible(0.8, 1.1, 0.5), "only the bracket refuses (guide not down), F_firing within ln 4");
    TEST_CHECK(!witness_cone_set_eligible(3.0, 1.1, 1.2), "only the bracket refuses (guard down), F_firing within ln 4");
    TEST_CHECK(witness_cone_set_eligible(3.0, 4.0, 0.5) && witness_cone_set_eligible(3.0, 0.25, 0.1) && !witness_cone_set_eligible(3.0, 0.2, 0.1),
               "ln 4 boundary both sides");
    printf("   cone set: %d chart points checked\n", checked);
    test_builtin_table();
}

// A cone fit whose F at offset x equals f_th, with effective temperature te_k (so the dT boundary for
// f_th is exactly x): F(x) = f*exp(-(E/R)*(1/(te-x) - 1/te)), S = E*f/(R*te^2).
static witness_cone_fit_t fit_at(int cone, double te_k, double x, double f_th)
{
    const double e = HEATWORK_KINETICS[cone].e_j_mol;
    const double g = exp(-(e / HEATWORK_R_J_MOL_K) * (1.0 / (te_k - x) - 1.0 / te_k));
    witness_cone_fit_t o = {cone, f_th / g, 0.0};
    o.s = e * o.f / (HEATWORK_R_J_MOL_K * te_k * te_k);
    return o;
}

// Independent 1 s re-integration (WP2e pins): minutes of hold at 1222 C - dt after the 60 C/hr ramp (also at dt) until
// the cone's F reaches `f_target`; -1 if not within 3 h.
static double ref_hold_min_to_f(int cone, double dt, double f_target)
{
    heatwork_state_t r;
    heatwork_reset(&r);
    const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
    ref_run(&r, ramp, 1, 20.0f, dt);
    for (int k = 0; k < 3 * 3600; k++) {
        if (r.f[cone] >= f_target) return k / 60.0;
        heatwork_accumulate(&r, (float)(1222.0 - dt), true, 1.0f, true);
    }
    return -1.0;
}

// Independent guard limit (decision 44): 1 s steps of a 60 C/hr ramp from 20 C at dT 0 until the firing cone's F
// reaches 1 (the model chart point); the guard cone's F there + 0.10.
static double ref_guard_limit(int firing, int guard)
{
    heatwork_state_t r;
    heatwork_reset(&r);
    const double step = 60.0 / 3600.0;
    for (long k = 0; k < 4000000L; k++) {
        if (r.f[firing] >= 1.0) return r.f[guard] + 0.10;
        heatwork_accumulate(&r, (float)(20.0 + (double)k * step), true, 1.0f, true);
    }
    return -1.0;
}

// Minutes of extra hold after `pre_min` min of hold (ramp at dT, hold at 1222 - dT) until F of cone reaches f_target.
static double ref_hold_after(int cone, double dt, double pre_min, double f_target)
{
    heatwork_state_t r;
    heatwork_reset(&r);
    const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
    ref_run(&r, ramp, 1, 20.0f, dt);
    for (int k = 0; k < (int)(pre_min * 60.0 + 0.5); k++) heatwork_accumulate(&r, (float)(1222.0 - dt), true, 1.0f, true);
    for (int k = 0; k < 3 * 3600; k++) {
        if (r.f[cone] >= f_target) return k / 60.0;
        heatwork_accumulate(&r, (float)(1222.0 - dt), true, 1.0f, true);
    }
    return -1.0;
}

static witness_cone_fit_t fit_none(int cone) { witness_cone_fit_t o = {cone, 0.0, 0.0}; return o; }

static void test_inference(void)
{
    const int c5 = widx("5"), c6 = widx("6"), c7 = widx("7");
    const witness_state_t gdu[3] = {WITNESS_DOWN, WITNESS_HALF, WITNESS_UPRIGHT};
    witness_inference_t o;

    // Synthetic: guide Down boundary at gX (dT <= gX), guard Upright boundary at uX (dT > uX).
    witness_cone_fit_t f3[3] = {fit_at(c5, 1500.0, 10.0, 1.0), fit_none(c6), fit_at(c7, 1500.0, 2.0, 0.5)};
    witness_infer(f3, gdu, 5.0, 5.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_lo - 0.5) < 1e-6 && fabs(o.dt_hi - 11.5) < 1e-6,
               "interval is [uX - 1.5, gX + 1.5] (widened 1.5 C each side)");
    // Decision 46 (owner 2026-12-14): the offset in use is the interval MIDPOINT, d0 inside or not: (0.5 + 11.5) / 2 = 6.
    TEST_CHECK(o.action == WITNESS_ACT_LENGTHEN && fabs(o.dt_new - 6.0) < 1e-6, "d0 5 inside [0.5, 11.5]: the midpoint 6 (no d0-kept rule)");
    witness_infer(f3, gdu, 6.0, 6.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_NONE && o.dt_new == 6.0, "d0 at the midpoint: no change");
    witness_infer(f3, gdu, 0.4, 0.4, &o);
    TEST_CHECK(o.action == WITNESS_ACT_LENGTHEN && fabs(o.dt_new - 6.0) < 1e-6, "interval above d0: lengthen to the midpoint 6");
    witness_infer(f3, gdu, 20.0, 20.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_SHORTEN && fabs(o.dt_new - 6.0) < 1e-6, "interval below d0: shorten to the midpoint 6");
    witness_infer(f3, gdu, 11.5 + 1e-3, 0.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_SHORTEN, "just above the interval shortens");
    witness_infer(f3, gdu, 0.5 - 1e-3, 0.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_LENGTHEN, "just below the interval lengthens");

    // Learning target against L_z0: inside gives L_z0, otherwise the midpoint.
    witness_infer(f3, gdu, 20.0, 5.0, &o);
    TEST_CHECK(fabs(o.learn_target - 6.0) < 1e-12, "learning target: the midpoint 6 even with L_z0 5 inside the interval (decision 48)");
    witness_infer(f3, gdu, 5.0, -8.0, &o);
    TEST_CHECK(fabs(o.learn_target - 6.0) < 1e-6, "learning target: midpoint of a two-sided interval outside L_z0");

    // Intervals 3 C apart meet (exactly 3.0 too), 3.5 C apart are a contradiction.
    f3[2] = fit_at(c7, 1500.0, 12.9, 0.5);
    witness_infer(f3, gdu, 5.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && o.dt_lo <= o.dt_hi, "intervals just under 3 C apart meet");
    f3[2] = fit_at(c7, 1500.0, 13.0, 0.5);
    witness_infer(f3, gdu, 5.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_lo - o.dt_hi) < 1e-6, "intervals exactly 3.0 C apart meet at a point");
    f3[2] = fit_at(c7, 1500.0, 13.01, 0.5);
    witness_infer(f3, gdu, 5.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_CONTRADICTION, "intervals 3.01 C apart contradict");
    f3[2] = fit_at(c7, 1500.0, 13.5, 0.5);
    witness_infer(f3, gdu, 5.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_CONTRADICTION, "intervals 3.5 C apart contradict");

    // Half-open intervals: the finite end.
    f3[0] = fit_none(c5);
    f3[2] = fit_at(c7, 1500.0, 2.0, 0.5);
    witness_infer(f3, gdu, -4.0, -8.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_LENGTHEN && fabs(o.dt_new - 0.5) < 1e-6 && isinf(o.dt_hi) && o.dt_hi > 0.0,
               "guard Upright only: lengthen to the finite end");
    TEST_CHECK(fabs(o.learn_target - 0.5) < 1e-6, "learning target: finite end of a half-open interval");
    f3[0] = fit_at(c5, 1500.0, 10.0, 1.0);
    f3[2] = fit_none(c7);
    witness_infer(f3, gdu, 30.0, 40.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_SHORTEN && fabs(o.dt_new - 11.5) < 1e-6 && isinf(o.dt_lo) && o.dt_lo < 0.0,
               "guide Down only: shorten to the upper end");
    TEST_CHECK(fabs(o.learn_target - 11.5) < 1e-6, "learning target: upper end when only open below");
    witness_infer(f3, gdu, 0.0, 0.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_NONE, "open below, d0 inside: no change");
    f3[0] = fit_none(c5);
    witness_infer(f3, gdu, 3.0, 4.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && o.action == WITNESS_ACT_NONE && o.dt_new == 3.0 && o.learn_target == 4.0,
               "no cone constrains (all F < 1e-6): no change, target L_z0");

    // Order and plausibility.
    const witness_state_t bad[3] = {WITNESS_STARTING, WITNESS_DOWN, WITNESS_UPRIGHT};
    witness_infer(f3, bad, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_ORDER, "hotter cone more bent than the cooler: order");
    f3[0] = fit_at(c5, 1500.0, 60.0, 1.0);
    f3[2] = fit_at(c7, 1500.0, 55.0, 0.5);
    witness_infer(f3, gdu, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_IMPLAUSIBLE && fabs(o.dt_new - 57.5) < 1e-6, "|dT| > 50 C: implausible (midpoint of [53.5, 61.5])");
    f3[0] = fit_at(c5, 1500.0, -55.0, 1.0);
    f3[2] = fit_at(c7, 1500.0, -60.0, 0.5);
    witness_infer(f3, gdu, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_IMPLAUSIBLE && fabs(o.dt_new + 57.5) < 1e-6, "|dT| > 50 C the other way: implausible (midpoint of [-61.5, -53.5])");
    f3[0] = fit_at(c5, 1500.0, 49.0, 1.0);
    f3[2] = fit_at(c7, 1500.0, 48.0, 0.5);
    witness_infer(f3, gdu, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && o.action == WITNESS_ACT_LENGTHEN, "under 50 C is plausible");
    witness_infer(NULL, gdu, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_BAD_INPUT, "NULL fit is bad input");

    // Lengthening pin (plan sec 9.1; hand values from 1 s re-integration of the model): 60 C/hr from 20 C
    // to 1222 C, observed at the end of the ramp, set 5/6/7 reads Down/Starting/Upright, no learned offset.
    {
        heatwork_state_t b;
        heatwork_reset(&b);
        const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
        ref_run(&b, ramp, 1, 20.0f, 0.0);
        TEST_CHECK_NEAR(b.f[c5], 4.907, 0.05, "pin: F(5) 4.907");
        TEST_CHECK_NEAR(b.f[c6], 1.034, 0.01, "pin: F(6) 1.034");
        TEST_CHECK_NEAR(b.f[c7], 0.552, 0.01, "pin: F(7) 0.552");
        const witness_cone_fit_t fit[3] = {{c5, b.f[c5], b.s[c5]}, {c6, b.f[c6], b.s[c6]}, {c7, b.f[c7], b.s[c7]}};
        const witness_state_t st[3] = {WITNESS_DOWN, WITNESS_STARTING, WITNESS_UPRIGHT};
        witness_infer(fit, st, 0.0, 0.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_OK && o.action == WITNESS_ACT_LENGTHEN, "lengthening pin: lengthen");
        TEST_CHECK_NEAR(o.dt_lo, 8.5, 0.3, "lengthening pin: interval low end 8.5 C");
        TEST_CHECK_NEAR(o.dt_hi, 20.1, 0.3, "lengthening pin: interval high end 20.1 C");
        // Decision 46 (2026-12-14): the interval MIDPOINT again (14.3 C, the pre-WP2e value; exactly (lo + hi) / 2 of the
        // computed interval). The values below are 1 s re-integrations at that dT (ref_hold_min_to_f, ref_hold_after).
        TEST_CHECK(fabs(o.dt_new - 0.5 * (o.dt_lo + o.dt_hi)) < 1e-9, "lengthening pin: dT is the midpoint");
        TEST_CHECK_NEAR(o.dt_new, 14.3, 0.3, "lengthening pin: dT 14.3 C");
        witness_fc_in_t in = {.seg = ramp, .n = 1, .start_c = 20.0f, .peak_idx = 0};
        const double r_need = witness_hold_min_to_f(c6, 0.0, 0.0, o.dt_new, &in, WITNESS_F_DOWN);
        const double r_ref = ref_hold_min_to_f(c6, o.dt_new, WITNESS_F_DOWN);
        TEST_CHECK_NEAR(r_ref, 17.35, 0.1, "lengthening pin: 1 s re-integration at the midpoint dT gives r_need 17.35 min");
        TEST_CHECK_NEAR(r_need, r_ref, 0.3, "lengthening pin: r_need matches the 1 s re-integration");
        TEST_CHECK(ceil(r_need) == 18.0, "lengthening pin: the 0 min hold would become dwell_min 18");
        // Decision 44 (2026-12-14): the guard cap is the guard's F at the firing cone's chart point + 0.10 (cone 7 at
        // cone 6's 60 C/hr chart point 0.533, limit 0.633 by 1 s re-integration), not F = 1: 37.93 -> 25.4 min at
        // the midpoint dT, 20.0 -> 3.67 min at the bare TC.
        const double glim = ref_guard_limit(c6, c7);
        TEST_CHECK_NEAR(glim, 0.633, 0.002, "lengthening pin: guard limit 0.633 (chart-point guard F 0.533 + 0.10)");
        TEST_CHECK_NEAR(witness_guard_limit_f(c6, c7), glim, 0.002, "lengthening pin: witness_guard_limit_f matches the 1 s reference");
        TEST_CHECK_NEAR(witness_hold_min_to_f(c7, 0.0, 0.0, o.dt_new, &in, glim), ref_hold_after(c7, o.dt_new, 0, glim), 0.5,
                        "lengthening pin: guard cap at the set's dT matches the 1 s re-integration");
        TEST_CHECK_NEAR(ref_hold_after(c7, o.dt_new, 0, glim), 25.4, 0.2, "lengthening pin: 1 s re-integration gives the 25.4 min guard cap");
        TEST_CHECK_NEAR(witness_hold_min_to_f(c7, 0.0, 0.0, 0.0, &in, glim), 3.67, 0.3,
                        "lengthening pin: the same guard at the bare TC 3.7 min");
        TEST_CHECK_NEAR(ref_hold_after(c7, 0.0, 0, glim), 3.67, 0.1, "lengthening pin: 1 s re-integration bare cap 3.67 min");
        in.peak_hold_min = 17.0f;
        TEST_CHECK(witness_forecast_f(c6, 0.0, 0.0, o.dt_new, &in) < 1.0, "lengthening pin: 17 min is not enough");
        in.peak_hold_min = 18.0f;
        TEST_CHECK(witness_forecast_f(c6, 0.0, 0.0, o.dt_new, &in) >= 1.0, "lengthening pin: 18 min is");

        // 0 min hold variant. Derivation: the observation moment is the end of the 60 C/hr ramp whatever the
        // scheduled hold, so F5/F6/F7 (4.907, 1.034, 0.552), the widened interval [8.5, 20.1], dT 8.5 C (lower
        // end) and r_need 8.8 min are the same as above; only r_now differs (0 instead of 10), so the correction
        // is +8.8 min, dwell_min ceil(0 + 8.78) = 9 (a hold from 0 to 9). Time to Down from the observation
        // (state = the end of the ramp, cones 8.5 C behind): 8.78 min = 527 s into the hold, so a scheduled
        // hold of 0 or 5 min never reaches it (-1) and one of 10 min does.
        const witness_seg_t at_peak0[1] = {{1222.0f, 60.0f, 0.0f}};
        witness_fc_in_t ia = {.seg = at_peak0, .n = 1, .start_c = 1222.0f, .peak_idx = 0, .peak_hold_min = 0.0f};
        TEST_CHECK(witness_down_in(c6, b.f[c6], b.s[c6], o.dt_new, &ia) == -1.0, "0 min variant: not down with the 0 min hold");
        ia.peak_hold_min = 5.0f;
        TEST_CHECK(witness_down_in(c6, b.f[c6], b.s[c6], o.dt_new, &ia) == -1.0, "0 min variant: not down within 5 min");
        ia.peak_hold_min = 10.0f;
        TEST_CHECK(witness_down_in(c6, b.f[c6], b.s[c6], o.dt_new, &ia) == -1.0, "0 min variant: not down within a 10 min hold");
        ia.peak_hold_min = 20.0f;
        TEST_CHECK_NEAR(witness_down_in(c6, b.f[c6], b.s[c6], o.dt_new, &ia), 1041.0, 25.0, "0 min variant: down 17.35 min into a 20 min hold");
        TEST_CHECK_NEAR(witness_hold_min_to_f(c6, b.f[c6], b.s[c6], o.dt_new, &ia, WITNESS_F_DOWN), r_ref,
                        0.3, "0 min variant: r_need from the observation state is the same 17.35 min");
    }

    // WP2e C4: an all-Upright observation gives only a lower bound: look again, no correction, no learning.
    {
        heatwork_state_t b;
        heatwork_reset(&b);
        const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
        ref_run(&b, ramp, 1, 20.0f, 0.0);
        const witness_cone_fit_t fit[3] = {{c5, b.f[c5], b.s[c5]}, {c6, b.f[c6], b.s[c6]}, {c7, b.f[c7], b.s[c7]}};
        const witness_state_t up[3] = {WITNESS_UPRIGHT, WITNESS_UPRIGHT, WITNESS_UPRIGHT};
        witness_infer(fit, up, 0.0, 3.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_OK && o.look_again && isfinite(o.dt_lo) && o.dt_lo > 0.0 && o.dt_hi == INFINITY,
                   "C4: all Upright: half-open interval with only a lower bound, look_again");
        TEST_CHECK(o.action == WITNESS_ACT_NONE && o.dt_new == 0.0 && isnan(o.learn_target),
                   "C4: all Upright: no correction (offset in use stays d0), learning target NaN (no learning)");
        TEST_CHECK(isnan(o.learn_target), "M2: look_again: learn_target is NaN (witness_learn_step then changes nothing)");
        witness_infer(fit, up, o.dt_lo + 5.0, 3.0, &o);
        TEST_CHECK(o.look_again && o.action == WITNESS_ACT_NONE, "C4: d0 inside the half-open interval: look again too");
        const witness_state_t gdu2[3] = {WITNESS_DOWN, WITNESS_STARTING, WITNESS_UPRIGHT};
        witness_infer(fit, gdu2, 0.0, 0.0, &o);
        TEST_CHECK(!o.look_again && o.action == WITNESS_ACT_LENGTHEN, "C4: control: one bent cone is a normal lengthening");
        const witness_state_t dd[3] = {WITNESS_DOWN, WITNESS_DOWN, WITNESS_DOWN};
        witness_infer(fit, dd, 0.0, 0.0, &o);
        TEST_CHECK(!o.look_again, "C4: control: all Down is not look_again");
    }

    // Shortening pin: 60 C/hr to 1215 C (cone 6 estimate Half, F 0.786), set reads Down/Down/Upright.
    // Independent re-integration: dT(F5 = 1) 27.30, dT(F6 = 1) -6.15, dT(F7 = 0.5) -4.59.
    {
        heatwork_state_t b;
        heatwork_reset(&b);
        const witness_seg_t ramp[1] = {{1215.0f, 60.0f, 30.0f}};
        const witness_seg_t to_peak[1] = {{1215.0f, 60.0f, 0.0f}};
        ref_run(&b, to_peak, 1, 20.0f, 0.0);
        TEST_CHECK(witness_state_from_f(b.f[c6]) == WITNESS_HALF, "shortening pin: the estimate reads Half");
        const witness_cone_fit_t fit[3] = {{c5, b.f[c5], b.s[c5]}, {c6, b.f[c6], b.s[c6]}, {c7, b.f[c7], b.s[c7]}};
        const witness_state_t st[3] = {WITNESS_DOWN, WITNESS_DOWN, WITNESS_UPRIGHT};
        witness_infer(fit, st, 0.0, 0.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_OK && o.action == WITNESS_ACT_SHORTEN, "shortening pin: shorten");
        TEST_CHECK_NEAR(o.dt_lo, -6.09, 0.2, "shortening pin: interval low end -6.09 C");
        TEST_CHECK_NEAR(o.dt_hi, -4.65, 0.2, "shortening pin: interval high end -4.65 C");
        TEST_CHECK(fabs(o.dt_new - 0.5 * (o.dt_lo + o.dt_hi)) < 1e-9, "shortening pin: dT is the midpoint");
        TEST_CHECK_NEAR(o.dt_new, -5.37, 0.2, "shortening pin: dT -5.37 C");
        witness_fc_in_t in = {.seg = ramp, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 30.0f};
        const double r_need = witness_hold_min_to_f(c6, 0.0, 0.0, o.dt_new, &in, WITNESS_F_DOWN);
        {
            // 1 s re-integration: the ramp read at dT (cones ahead by 5.37 C), then the hold at 1215 + 5.37 until F6 = 1.
            heatwork_state_t r;
            heatwork_reset(&r);
            ref_run(&r, to_peak, 1, 20.0f, o.dt_new);
            double ref = -1.0;
            for (int k = 0; k < 3600; k++) {
                if (r.f[c6] >= 1.0) { ref = k / 60.0; break; }
                heatwork_accumulate(&r, (float)(1215.0 - o.dt_new), true, 1.0f, true);
            }
            TEST_CHECK_NEAR(ref, 0.79, 0.1, "shortening pin: 1 s re-integration at the midpoint dT gives r_need 0.79 min");
            TEST_CHECK_NEAR(r_need, ref, 0.2, "shortening pin: r_need matches the 1 s re-integration");
        }
        TEST_CHECK(r_need < 30.0, "shortening pin: well under the scheduled hold");
    }
}

// ---- WP2a: refusals, hold solve, diff check (plan sec 4.2, 4.4, 4.5, 9.1) ----
//
// Fixture: 60 C/hr from 20 C to 1222 C, observed at the end of the ramp (F5 4.907, F6 1.033, F7 0.551) with the
// firing cone 6 / guard 7 at dwell elapsed 0. From the WP1b lengthening pin: dT 14.3 C gives r_need 17.5 min and
// a guard cap of 54.5 min at the set's dT, 20.0 min at the bare TC. The pins at other dT (r_need / own cap / bare
// cap in min: dT 25: 39.9 / 97.5 / 20.0; dT 40: 92.5 / 201.3 / 20.0) are from an independent scratch run of
// witness_hold_min_to_f, the closed form the WP1b pin already checks against 1 s re-integration (tolerance 1 min).

typedef struct {
    int c6, c7;
    heatwork_state_t b0, b8, bfar; // end of the ramp; the same ramp read 12 C behind (b8: a bare guard capping at 13.2 min); 30 C behind (bfar)
    witness_seg_t seg[1];
    witness_fc_in_t fc;
    double glim; // witness_guard_limit_f(6, 7)
} wp2a_fix_t;

static void fix_init(wp2a_fix_t *x)
{
    x->c6 = widx("6");
    x->c7 = widx("7");
    heatwork_reset(&x->b0);
    const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
    ref_run(&x->b0, ramp, 1, 20.0f, 0.0);
    heatwork_reset(&x->b8);
    ref_run(&x->b8, ramp, 1, 20.0f, 12.0);
    heatwork_reset(&x->bfar);
    ref_run(&x->bfar, ramp, 1, 20.0f, 30.0);
    x->seg[0] = (witness_seg_t){1222.0f, 60.0f, 10.0f};
    x->glim = witness_guard_limit_f(x->c6, x->c7);
    x->fc = (witness_fc_in_t){.seg = x->seg, .n = 1, .start_c = 1222.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 10.0f};
}

static witness_zone_in_t set_zone(const wp2a_fix_t *x, int zone, bool observed, double dt)
{
    witness_zone_in_t z;
    memset(&z, 0, sizeof(z));
    z.zone = zone;
    z.has_set = true;
    z.observed = observed;
    z.relay_driving = true;
    z.zone_ok = true;
    z.f_fire = x->b0.f[x->c6];
    z.s_fire = x->b0.s[x->c6];
    z.f_guard = x->b0.f[x->c7];
    z.s_guard = x->b0.s[x->c7];
    z.dt_in_use = dt;
    z.fc = &x->fc;
    return z;
}

static witness_solve_in_t solve_in(const wp2a_fix_t *x, const witness_zone_in_t *z, int n, int old)
{
    witness_solve_in_t s;
    memset(&s, 0, sizeof(s));
    s.zones = z;
    s.n_zones = n;
    s.fire_cone = x->c6;
    s.guard_cone = x->c7;
    s.dwell_min_old = old;
    s.headroom_min = 120;
    s.dwelling = true; // segment 0 is the peak (seg_idx == witness_seg == 0), elapsed 0 s
    return s;
}

static void test_refusals(void)
{
    witness_ref_set_t s[3];
    memset(s, 0, sizeof(s));
    s[0] = (witness_ref_set_t){.in_request = true, .zone_ok = true, .zone_temp_c = 1200.0f, .inf = WITNESS_INF_OK};
    witness_ref_in_t in = {.running = true, .seg_idx = 2, .witness_seg = 2, .peak_seg_now = 2, .peak_target_c = 1222.0f, .sets = s, .n_sets = 1};
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "refusals: a clean request passes");
    in.running = false;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NOT_RUNNING, "refusal not_running");
    in.n_sets = 0;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NOT_RUNNING, "refusal order: not_running before no_set");
    in.running = true;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NO_SET, "refusal no_set");
    in.n_sets = 1;
    in.peak_seg_now = 3;
    in.seg_idx = 5;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_PEAK_CHANGED, "refusal peak_changed (outranks past_peak)");
    in.peak_seg_now = 2;
    in.seg_idx = 3;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_PAST_PEAK, "refusal past_peak: segment index > witness_seg");
    in.seg_idx = 2;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "refusal past_peak: the peak segment itself is allowed");
    in.seg_idx = 0;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "refusal past_peak: before the peak is allowed");
    s[0].zone_ok = false;
    s[0].inf = WITNESS_INF_ORDER;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_ZONE_INVALID, "refusal zone_invalid (outranks order)");
    s[0].zone_ok = true;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_ORDER, "refusal order");
    s[1] = (witness_ref_set_t){.in_request = true, .zone_ok = true, .zone_temp_c = 1200.0f, .inf = WITNESS_INF_IMPLAUSIBLE};
    in.n_sets = 2;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_ORDER, "refusal order: order outranks implausible of another set");
    s[0].inf = WITNESS_INF_CONTRADICTION;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_CONTRADICTION, "refusal contradiction (outranks implausible)");
    s[0].inf = WITNESS_INF_BAD_INPUT;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_BAD_INPUT, "refusal: bad inference input fails closed with its own code (bad_input)");
    s[0].inf = WITNESS_INF_OK;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_IMPLAUSIBLE, "refusal implausible");
    s[1].inf = WITNESS_INF_OK;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "refusals: two clean sets pass");
    // the 100 C gate: exactly 100 below is allowed, more is too_early
    s[1].zone_temp_c = 1122.0f;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "100 C gate: exactly 100 C below the peak target is allowed");
    s[1].zone_temp_c = 1121.9f;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_TOO_EARLY, "100 C gate: more than 100 C below is too_early");
    s[1].in_request = false;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "100 C gate: only the observed sets are gated");
    s[1].in_request = true;
    s[1].zone_temp_c = NAN;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_TOO_EARLY, "100 C gate: a NaN zone temperature is too_early");
    s[1].in_request = false;
    s[1].pinned = true;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_PINNED_UNOBSERVED, "refusal pinned_unobserved");
    s[1].observed_before = true;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "pinned set observed earlier: no refusal");
    s[1].observed_before = false;
    s[1].in_request = true;
    s[1].zone_temp_c = 1200.0f;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_NONE, "pinned set in this request: no refusal");
    s[1].in_request = false;
    s[1].zone_ok = false;
    TEST_CHECK(witness_refusal_eval(&in) == WITNESS_REF_ZONE_INVALID, "pinned set with a faulted zone: zone_invalid");
    TEST_CHECK(strcmp(witness_refusal_code(WITNESS_REF_PEAK_CHANGED), "peak_changed") == 0 &&
                   strcmp(witness_refusal_code(WITNESS_REF_PINNED_UNOBSERVED), "pinned_unobserved") == 0 &&
                   strcmp(witness_refusal_code(WITNESS_REF_NONE), "") == 0,
               "refusal codes");
    TEST_CHECK(witness_refusal_http(WITNESS_REF_BAD_INPUT) == 400 && strcmp(witness_refusal_code(WITNESS_REF_BAD_INPUT), "bad_input") == 0 &&
                   witness_refusal_http(WITNESS_REF_NOT_RUNNING) == 409 && witness_refusal_http(WITNESS_REF_TOO_EARLY) == 409 &&
                   witness_refusal_http(WITNESS_REF_ORDER) == 400 && witness_refusal_http(WITNESS_REF_CONTRADICTION) == 400 &&
                   witness_refusal_http(WITNESS_REF_IMPLAUSIBLE) == 400 && witness_refusal_http(WITNESS_REF_NONE) == 0,
               "refusal HTTP statuses");
}

// Minutes of hold at `hold_c` after a ramp read at dT `ramp_dt` until the guard cone's F reaches `f_target`
// (1 s re-integration): the cap of a zone whose guard state came from that ramp and whose offset applies to the hold only.
static double ref_cap_after_ramp(int cone, double ramp_dt, double hold_c, double f_target)
{
    heatwork_state_t r;
    heatwork_reset(&r);
    const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
    ref_run(&r, ramp, 1, 20.0f, ramp_dt);
    for (int k = 0; k < 3 * 3600; k++) {
        if (r.f[cone] >= f_target) return k / 60.0;
        heatwork_accumulate(&r, (float)hold_c, true, 1.0f, true);
    }
    return -1.0;
}

// Decision 61 reference: the guard cap of a zone whose guard state came from a ramp read at offset dt: the ramp (and the state at
// the start of the hold) at dt, the peak dwell at 1222 - dt * WITNESS_GUARD_LAG_DECAY when dt > 0 (negative offsets unchanged), 1 s steps.
static double ref_gcap(int cone, double dt, double f_target)
{
    return ref_cap_after_ramp(cone, dt, 1222.0 - (dt > 0.0 ? dt * WITNESS_GUARD_LAG_DECAY : dt), f_target);
}

// Decisions 46-51 (owner 2026-12-14).
static void test_wp2g(void)
{
    const int c5 = widx("5"), c6 = widx("6"), c7 = widx("7");
    const witness_state_t gdu[3] = {WITNESS_DOWN, WITNESS_HALF, WITNESS_UPRIGHT};
    witness_inference_t o;
    witness_cone_fit_t f[3];

    // Decision 46: one firing's observations intersect. Hand intervals (gX + 1.5 upper, uX - 1.5 lower):
    // obs 1 [0.5, 11.5], obs 2 [3.5, 15.5], obs 3 [2.5, 10.5].
    f[0] = fit_at(c5, 1500.0, 14.0, 1.0); f[1] = fit_none(c6); f[2] = fit_at(c7, 1500.0, 5.0, 0.5);
    const double plo[1] = {0.5}, phi[1] = {11.5};
    witness_infer_firing(f, gdu, plo, phi, 1, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_lo - 3.5) < 1e-6 && fabs(o.dt_hi - 11.5) < 1e-6 && fabs(o.dt_new - 7.5) < 1e-6 &&
                   o.action == WITNESS_ACT_LENGTHEN,
               "firing intersection of 2 observations [0.5,11.5] and [3.5,15.5]: [3.5, 11.5], midpoint 7.5");
    TEST_CHECK(fabs(o.learn_target - 7.5) < 1e-6, "firing intersection: learning target is the intersection midpoint");
    f[0] = fit_at(c5, 1500.0, 9.0, 1.0); f[2] = fit_at(c7, 1500.0, 4.0, 0.5);
    const double plo2[2] = {0.5, 3.5}, phi2[2] = {11.5, 15.5};
    witness_infer_firing(f, gdu, plo2, phi2, 2, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_lo - 3.5) < 1e-6 && fabs(o.dt_hi - 10.5) < 1e-6 && fabs(o.dt_new - 7.0) < 1e-6,
               "firing intersection of 3 observations: [3.5, 10.5], midpoint 7");
    f[0] = fit_at(c5, 1500.0, 20.0, 1.0); f[2] = fit_at(c7, 1500.0, 15.0, 0.5); // [13.5, 21.5]: disjoint from [0.5, 11.5]
    witness_infer_firing(f, gdu, plo, phi, 1, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && o.replaced_prev && fabs(o.dt_lo - 13.5) < 1e-6 && fabs(o.dt_hi - 21.5) < 1e-6 &&
                   fabs(o.dt_new - 17.5) < 1e-6 && fabs(o.dt_cap - 13.5) < 1e-6 && fabs(o.learn_target - 17.5) < 1e-6,
               "firing intersection empty (decision 55): the latest look replaces the earlier ones, status OK");
    witness_infer_firing(f, gdu, plo, phi, 0, 5.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_new - 17.5) < 1e-6, "firing with no earlier observation = single interval midpoint 17.5");
    {   // touching once widened (3 C apart) still meets
        const double tlo[1] = {0.5}, thi[1] = {11.5};
        f[0] = fit_at(c5, 1500.0, 20.0, 1.0); f[2] = fit_at(c7, 1500.0, 13.0, 0.5); // [11.5, 21.5]
        witness_infer_firing(f, gdu, tlo, thi, 1, 0.0, 0.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_OK && fabs(o.dt_new - 11.5) < 1e-6, "firing intersection touching at one point: that point");
    }

    // Decision 50 (P1): an all-Upright interval wholly beyond 50 C is implausible, not look-again.
    {
        const witness_state_t up[3] = {WITNESS_UPRIGHT, WITNESS_UPRIGHT, WITNESS_UPRIGHT};
        witness_cone_fit_t g[3] = {fit_at(c5, 1500.0, 60.0, 0.5), fit_none(c6), fit_none(c7)};
        witness_infer(g, up, 0.0, 0.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_IMPLAUSIBLE && !o.look_again, "P1: all Upright with lower bound 58.5 C: implausible");
        TEST_CHECK(isnan(o.learn_target) && o.action == WITNESS_ACT_LENGTHEN && fabs(o.dt_new - o.dt_lo) < 1e-9, "P1: the refusal learns nothing (NaN) and keeps LENGTHEN, dt_new = lo");
        g[0] = fit_at(c5, 1500.0, 40.0, 0.5);
        witness_infer(g, up, 0.0, 0.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_OK && o.look_again, "P1: all Upright with lower bound 38.5 C: still look again");
        g[0] = fit_at(c5, 1500.0, 51.5, 0.5); // lower bound exactly 50.0 is not beyond it
        witness_infer(g, up, 0.0, 0.0, &o);
        TEST_CHECK(o.status == WITNESS_INF_OK && o.look_again, "P1: lower bound 50 C is not beyond the limit");
    }

    // Decision 47: median cap dT of a setless zone over 1, 2, 3 observed sets (hand values).
    {
        witness_zone_in_t z[5];
        memset(z, 0, sizeof(z));
        for (int i = 0; i < 5; i++) { z[i].zone = i; z[i].zone_ok = true; }
        z[0].has_set = z[0].observed = true; z[0].dt_in_use = 8.0;
        z[1].has_set = z[1].observed = true; z[1].dt_in_use = 20.0;
        z[2].has_set = z[2].observed = true; z[2].dt_in_use = 11.0;
        const witness_zone_in_t one[2] = {z[0], z[4]};
        TEST_CHECK(witness_zone_cap_dt(one, 2, 1) == 8.0, "median of one observed set: its value 8");
        const witness_zone_in_t two[3] = {z[0], z[1], z[4]};
        TEST_CHECK(fabs(witness_zone_cap_dt(two, 3, 2) - 14.0) < 1e-12, "median of two observed sets (8, 20): 14");
        const witness_zone_in_t three[4] = {z[0], z[1], z[2], z[4]};
        TEST_CHECK(witness_zone_cap_dt(three, 4, 3) == 11.0, "median of three observed sets (8, 20, 11): 11");
        witness_zone_in_t un = z[3];
        un.has_set = true; un.observed = false; un.l_z = -4.0; un.dt_in_use = 99.0;
        const witness_zone_in_t mix[4] = {z[0], z[1], un, z[4]};
        TEST_CHECK(fabs(witness_zone_cap_dt(mix, 4, 3) - 14.0) < 1e-12, "an unobserved set does not count toward the median");
        TEST_CHECK(witness_zone_cap_dt(mix, 4, 2) == -4.0, "an unobserved set itself keeps min(L_z, 0)");
        TEST_CHECK(witness_zone_cap_dt(mix, 4, 0) == 8.0, "an observed set keeps its own dT");
    }

    // Decision 49: a re-observation withdraws witness-added minutes down to max(scheduled hold, cap).
    {
        wp2a_fix_t x;
        fix_init(&x);
        witness_hold_out_t ho;
        witness_zone_in_t z[2];
        witness_solve_in_t s;
        // Zone 0 observed at dT 25 (own guard cap 53.0 min, r_need 39.9). Hold 10 scheduled + 30 added = dwell 40,
        // but the guard cap of zone 1 (setless, guard read 12 C ahead, median offset 25 -> 13 C behind) now binds.
        heatwork_state_t ah;
        heatwork_reset(&ah);
        const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
        ref_run(&ah, ramp, 1, 20.0f, -12.0);
        z[0] = set_zone(&x, 0, true, 25.0);
        z[1] = set_zone(&x, 1, false, 0.0);
        z[1].has_set = false;
        z[1].f_guard = ah.f[x.c7];
        z[1].s_guard = ah.s[x.c7];
        const double capref = ref_cap_after_ramp(x.c7, 13.0, 1222.0 - 25.0 * WITNESS_GUARD_LAG_DECAY, x.glim); // decision 61: 19.2 (was 37.5)
        TEST_CHECK(capref > 13.0 && capref < 39.0, "withdraw fixture: the cap (between the scheduled 10 and the dwell 40)");
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 10; // 30 min added so far (headroom is not consulted: a shortening never refunds it)
        s.headroom_min = 0;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.changed && ho.action == WITNESS_ACT_SHORTEN && ho.limited_by == WITNESS_LIM_GUARD_CAP &&
                       ho.new_dwell_min >= (int)floor(capref) - 1 && ho.new_dwell_min <= (int)floor(capref) + 1,
                   "withdraw: 40 min dwell (10 scheduled + 30 added) goes back to the cap");
        // A cap below the scheduled hold stops at the scheduled hold.
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 10;
        z[1].f_guard = x.bfar.f[x.c7]; z[1].s_guard = x.bfar.s[x.c7]; // far behind: no tight cap; use ahead variant below
        heatwork_state_t hot;
        heatwork_reset(&hot);
        ref_run(&hot, ramp, 1, 20.0f, -40.0); // 40 C ahead: even with the 25 C median it is 15 C ahead: cap < 10 min
        z[1].f_guard = hot.f[x.c7]; z[1].s_guard = hot.s[x.c7];
        TEST_CHECK(ref_cap_after_ramp(x.c7, -15.0, 1222.0 - 25.0 * WITNESS_GUARD_LAG_DECAY, x.glim) < 10.0, "withdraw fixture: the cap is below the scheduled hold of 10");
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.changed && ho.new_dwell_min == 10 && ho.action == WITNESS_ACT_SHORTEN,
                   "withdraw: floors at the scheduled hold (10), never below");
        // Nothing added (scheduled hold = dwell): the cap never cuts the scheduled hold.
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 40;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 40 && !ho.changed, "no added minutes: nothing to withdraw, hold stays");
        // Fail closed: a zero-initialised (unset) scheduled hold never withdraws; nor a negative one.
        s = solve_in(&x, z, 2, 40);
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 40 && !ho.changed, "scheduled_dwell_min unset (0): no withdrawal");
        s.scheduled_dwell_min = -5;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 40 && !ho.changed, "scheduled_dwell_min negative: no withdrawal");
        // Decision 68 (w0): with has_scheduled_dwell, 0 min is a real schedule and the added minutes are withdrawn.
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 0;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 40 && !ho.changed, "68 w0: scheduled 0 without has_scheduled_dwell: no withdrawal (0 = unset)");
        s.has_scheduled_dwell = true;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.changed && ho.action == WITNESS_ACT_SHORTEN && ho.new_dwell_min < 10 && ho.limited_by == WITNESS_LIM_GUARD_CAP,
                   "68 w0: scheduled 0 with has_scheduled_dwell: withdrawn to the cap (below 10), the floor is 0");
        s.scheduled_dwell_min = -5;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 40 && !ho.changed, "68 w0: a negative scheduled hold never withdraws");

        // Reviewer case: scheduled 10 + 30 added = 40. First withdrawal to the cap (loose fixture), then a second
        // observation with a tight cap from that dwell: floors at 10, never below, with headroom 0 and 90 alike.
        z[1].f_guard = ah.f[x.c7]; z[1].s_guard = ah.s[x.c7];
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 10;
        s.headroom_min = 90;
        witness_hold_solve(&s, &ho);
        const int first = ho.new_dwell_min;
        TEST_CHECK(first < 40 && first > 10, "reviewer case: first withdrawal lands between scheduled and dwell");
        z[1].f_guard = hot.f[x.c7]; z[1].s_guard = hot.s[x.c7];
        s = solve_in(&x, z, 2, first);
        s.scheduled_dwell_min = 10;
        s.headroom_min = 0;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 10, "reviewer case: the second, tight-cap observation floors at the scheduled 10 min");
        // Decision 49 is cap-driven, whatever r_need says: dwell 40, cap tight, r_need small (zone 0 ahead at dT 14.3).
        z[0] = set_zone(&x, 0, true, 14.3);
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 0;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.r_need < 40.0 && ho.r_cap < 10.0 && ho.new_dwell_min == 20, "control: without a scheduled hold the shortening is the normal half-limited 20");
        s.scheduled_dwell_min = 10;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.new_dwell_min == 10 && ho.limited_by == WITNESS_LIM_GUARD_CAP,
                   "withdraw: r_now 40, r_cap < 10, r_need small: the cap ceiling beats the half-hold limit (10)");
        // observe_all hold: an unobserved placed set holds shortening, but added minutes over the cap still come off.
        z[1].has_set = true;
        z[1].observed = false;
        s = solve_in(&x, z, 2, 40);
        s.scheduled_dwell_min = 10;
        witness_hold_solve(&s, &ho);
        TEST_CHECK(ho.note == WITNESS_NOTE_OBSERVE_ALL && ho.new_dwell_min == 10, "withdraw: observe_all does not keep added minutes over the cap");
    }
}

// Decisions 52-56 (owner 2026-12-14, third round). Pins are 1 s re-integrations (ref_hold_after / ref_cap_after_ramp).
static void test_wp2h(void)
{
    wp2a_fix_t x;
    fix_init(&x);
    witness_hold_out_t o;
    witness_solve_in_t s;
    witness_zone_in_t z[2];
    const int c5 = widx("5"), c6 = x.c6, c7 = x.c7;

    // ---- 52: the cautious cap. dT in use 25 (midpoint): r_need 39.9; the cautious edge 14.3 caps the guard at 25.4 min (1 s
    // re-integration at 14.3), the midpoint's own cap is 53.0. The need keeps the midpoint.
    // Decision 61 moves the pins: the dwell part of the forecast uses 0.40 of the offset: caps 28.97 (dT 25, was 53.0) and 18.27
    // (dT 14.3, was 25.4) at the owner's 0.40 (decision 63; 27.1 and 17.58 at 1/3); r_need keeps the full offset (39.9).
    const double cap_mid = ref_gcap(c7, 25.0, x.glim), cap_low = ref_gcap(c7, 14.3, x.glim);
    TEST_CHECK(cap_mid > 28.8 && cap_mid < 29.1 && cap_low > 18.1 && cap_low < 18.4 && ref_hold_after(c7, 25.0, 0, x.glim) > 50.0,
               "52 fixture: 1 s re-integration caps 28.97 (dT 25, decayed; 53.0 undecayed) and 18.27 (dT 14.3)");
    z[0] = set_zone(&x, 0, true, 25.0);
    s = solve_in(&x, z, 1, 10);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == (int)floor(cap_mid) && o.limited_by == WITNESS_LIM_GUARD_CAP && o.r_need > 39.0, "52 control: no cautious offset: 10 -> floor(27.1) = 27 (r_need 39.9, the midpoint's own cap)");
    z[0].has_dt_cap = true;
    z[0].dt_cap = 14.3;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == (int)floor(cap_low) && o.limited_by == WITNESS_LIM_GUARD_CAP, "52: the cautious edge caps the lengthening (floor of 18.27 = 18)");
    TEST_CHECK(fabs(o.r_cap - cap_low) < 0.5 && fabs(o.r_need - ref_hold_min_to_f(c6, 25.0, WITNESS_F_DOWN)) < 0.5,
               "52: r_cap from the cautious offset, r_need still from the midpoint");
    z[0].dt_cap = 40.0; // above the offset in use: never loosens
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == (int)floor(cap_mid) && fabs(o.r_cap - cap_mid) < 0.5, "52: a cautious offset above dt_in_use is ignored");
    TEST_CHECK(witness_zone_cap_dt(z, 1, 0) == 25.0 && witness_zone_cap_dt_cautious(z, 1, 0) == 25.0, "52: dt_cap above dt_in_use changes neither cap offset");
    z[0].dt_cap = 14.3;
    TEST_CHECK(witness_zone_cap_dt(z, 1, 0) == 25.0 && witness_zone_cap_dt_cautious(z, 1, 0) == 14.3,
               "52: only the cautious accessor (the hold solve) sees dt_cap; witness_zone_cap_dt keeps the midpoint");
    {   // a setless zone's median uses the cautious offsets in the hold solve: (3, 5) -> 4, midpoints (8, 20) -> 14
        witness_zone_in_t m[3];
        memset(m, 0, sizeof(m));
        for (int i = 0; i < 3; i++) { m[i].zone = i; m[i].zone_ok = true; }
        m[0].has_set = m[0].observed = true; m[0].dt_in_use = 8.0; m[0].has_dt_cap = true; m[0].dt_cap = 3.0;
        m[1].has_set = m[1].observed = true; m[1].dt_in_use = 20.0; m[1].has_dt_cap = true; m[1].dt_cap = 5.0;
        TEST_CHECK(fabs(witness_zone_cap_dt_cautious(m, 3, 2) - 4.0) < 1e-12 && fabs(witness_zone_cap_dt(m, 3, 2) - 14.0) < 1e-12,
                   "52: setless median: cautious (3, 5) = 4, midpoint (8, 20) = 14");
    }
    {   // witness_infer(_firing) reports dt_cap = min(dt_new, finite lower edge)
        const witness_state_t gdu[3] = {WITNESS_DOWN, WITNESS_HALF, WITNESS_UPRIGHT};
        witness_inference_t oi;
        witness_cone_fit_t f[3] = {fit_at(c5, 1500.0, 14.0, 1.0), fit_none(c6), fit_at(c7, 1500.0, 5.0, 0.5)};
        const double plo[1] = {0.5}, phi[1] = {11.5};
        witness_infer_firing(f, gdu, plo, phi, 1, 0.0, 0.0, &oi); // intersection [3.5, 11.5], midpoint 7.5
        TEST_CHECK(fabs(oi.dt_new - 7.5) < 1e-6 && fabs(oi.dt_cap - 3.5) < 1e-6, "52: dt_cap is the lower edge 3.5 of the intersection (midpoint 7.5)");
        const witness_state_t half_open[3] = {WITNESS_DOWN, WITNESS_HALF, WITNESS_HALF};
        witness_cone_fit_t g[3] = {fit_at(c5, 1500.0, 14.0, 1.0), fit_none(c6), fit_none(c7)};
        witness_infer(g, half_open, 0.0, 0.0, &oi);
        TEST_CHECK(oi.status == WITNESS_INF_OK && !isfinite(oi.dt_lo) && oi.dt_cap == oi.dt_new, "52: no finite lower edge: dt_cap = dt_new");
    }

    // ---- 53 / 59: one correction adds at most 45 min (owner 2026-12-14, was 30); a shortening keeps 60.
    // The guard is roomy here (F 0 at the start): the fixture's own dT 40 cap is 44.6 min (decisions 61, 63; 40.1 at 1/3), below the 45 min add limit.
    z[0] = set_zone(&x, 0, true, 40.0); // r_need 92.5
    {
        witness_zone_in_t zc = z[0];
        TEST_CHECK(ref_gcap(c7, 40.0, x.glim) > 44.5 && ref_gcap(c7, 40.0, x.glim) < 44.7, "53 fixture: the dT 40 guard cap is 44.6 min decayed (118.8 undecayed)");
        s = solve_in(&x, &zc, 1, 10);
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.new_dwell_min == 44 && o.limited_by == WITNESS_LIM_GUARD_CAP, "53 control: with the fixture guard the dT 40 hold stops at the decayed cap (floor 44.6 = 44)");
    }
    const witness_seg_t cold_seg[1] = {{1150.0f, 60.0f, 10.0f}}; // a cold 1150 C hold: the guard cone is far from its limit
    const witness_fc_in_t cold = {.seg = cold_seg, .n = 1, .start_c = 1150.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 10.0f};
    z[0].f_guard = 0.0; z[0].s_guard = 1.0; z[0].fc = &cold;
    s = solve_in(&x, z, 1, 10);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.r_cap > 100.0 && o.r_need > 100.0 && o.new_dwell_min == 55 && o.added_min == 45 && o.limited_by == WITNESS_LIM_ADD_MAX, "59: a need past 100 min adds 45 (10 -> 55), not 60 and not 30");
    s = solve_in(&x, z, 1, 40);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 85 && o.limited_by == WITNESS_LIM_ADD_MAX, "59: a later correction adds 45 more (40 -> 85)");
    z[0] = set_zone(&x, 0, true, 14.3);
    s = solve_in(&x, z, 1, 100); // need 17.5: the shortening is bounded by half and by 60: 100 -> 50
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 50 && o.limited_by == WITNESS_LIM_HALF, "53: a shortening keeps its own bounds (half of 100)");
    s = solve_in(&x, z, 1, 400);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 340 && o.limited_by == WITNESS_LIM_CORR_60, "53: a shortening still removes up to 60 (400 -> 340)");

    // ---- 55: the latest look wins on an empty intersection (a misread, then the true reading).
    {
        const witness_state_t gdu[3] = {WITNESS_DOWN, WITNESS_HALF, WITNESS_UPRIGHT};
        witness_inference_t oi;
        witness_cone_fit_t mis[3] = {fit_at(c5, 1500.0, 9.0, 1.0), fit_none(c6), fit_at(c7, 1500.0, 4.0, 0.5)};   // misread: [2.5, 10.5]
        witness_cone_fit_t tru[3] = {fit_at(c5, 1500.0, 30.0, 1.0), fit_none(c6), fit_at(c7, 1500.0, 25.0, 0.5)}; // true: [23.5, 31.5]
        witness_infer_firing(mis, gdu, NULL, NULL, 0, 0.0, 0.0, &oi);
        TEST_CHECK(oi.status == WITNESS_INF_OK && !oi.replaced_prev && fabs(oi.dt_new - 6.5) < 1e-6, "55: the first look alone, midpoint 6.5");
        const double plo[1] = {oi.dt_lo}, phi[1] = {oi.dt_hi};
        witness_infer_firing(tru, gdu, plo, phi, 1, oi.dt_new, 0.0, &oi);
        TEST_CHECK(oi.status == WITNESS_INF_OK && oi.replaced_prev && fabs(oi.dt_new - 27.5) < 1e-6 && fabs(oi.dt_lo - 23.5) < 1e-6 &&
                       fabs(oi.dt_hi - 31.5) < 1e-6 && fabs(oi.dt_cap - 23.5) < 1e-6 && oi.action == WITNESS_ACT_LENGTHEN,
                   "55: the true reading replaces the misread one: [23.5, 31.5], midpoint 27.5, cautious 23.5");
        TEST_CHECK(fabs(oi.learn_target - 27.5) < 1e-6, "55: the learning target is the replacing look's midpoint");
        const double qlo[1] = {oi.dt_lo}, qhi[1] = {oi.dt_hi}; // the caller restarts its list from the replacing look
        witness_cone_fit_t t3[3] = {fit_at(c5, 1500.0, 33.0, 1.0), fit_none(c6), fit_at(c7, 1500.0, 26.0, 0.5)}; // [24.5, 34.5]
        witness_infer_firing(t3, gdu, qlo, qhi, 1, oi.dt_new, 0.0, &oi);
        TEST_CHECK(oi.status == WITNESS_INF_OK && !oi.replaced_prev && fabs(oi.dt_lo - 24.5) < 1e-6 && fabs(oi.dt_hi - 31.5) < 1e-6, "55: a consistent third look intersects with the replacing one");
        // A single contradictory look is still a contradiction (witness_infer).
        witness_cone_fit_t bad[3] = {fit_at(c5, 1500.0, 9.0, 1.0), fit_none(c6), fit_at(c7, 1500.0, 25.0, 0.5)};
        witness_infer(bad, gdu, 0.0, 0.0, &oi);
        TEST_CHECK(oi.status == WITNESS_INF_CONTRADICTION && !oi.replaced_prev, "55: one look that contradicts itself is still refused");
    }

    // ---- 56: a learned offset adjusts the planned hold before any look.
    {
        const double need143 = ref_hold_min_to_f(c6, 14.3, WITNESS_F_DOWN); // 17.5
        TEST_CHECK(need143 > 17.0 && need143 < 18.0, "56 fixture: 1 s re-integration r_need at dT 14.3 is 17.5");
        // Shortening: L 14.3 on the only set, hold 30 -> ceil(17.5) = 18 (single set: observe_all does not apply).
        z[0] = set_zone(&x, 0, false, 0.0);
        z[0].l_z = 14.3; z[0].has_learned = true;
        s = solve_in(&x, z, 1, 30);
        // Decision 62: without learned_start (zero-initialised) a request with no observed set has no driver: nothing changes.
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.ok && o.note == WITNESS_NOTE_NO_DRIVER && !o.changed && o.new_dwell_min == 30 && o.action == WITNESS_ACT_NONE,
                   "62: learned_start false (a look-again-only request): NO_DRIVER, nothing changes");
        s.learned_start = true;
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.ok && o.note == WITNESS_NOTE_NONE && o.changed && o.new_dwell_min == (int)ceil(need143) && fabs(o.r_need - need143) < 0.5,
                   "56: before any look L 14.3 shortens the 30 min hold to 18");
        // Without a learned offset nothing drives.
        z[0].l_z = 0.0; z[0].has_learned = false;
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.note == WITNESS_NOTE_NO_DRIVER && !o.changed && o.new_dwell_min == 30, "56 control: L = 0 and no look: no driver, hold unchanged");
        // L2: a learned offset of exactly 0 (has_learned) drives at the bare thermocouple; it is not "never learned".
        z[0].has_learned = true;
        s = solve_in(&x, z, 1, 30);
        s.learned_start = true;
        witness_hold_solve(&s, &o);
        const double need0 = ref_hold_min_to_f(c6, 0.0, WITNESS_F_DOWN);
        TEST_CHECK(o.note != WITNESS_NOTE_NO_DRIVER && o.r_need_zone == 0 && fabs(o.r_need - need0) < 0.5,
                   "56: a learned offset of 0 (has_learned) drives at dT 0");
        // Lengthening is bounded by the guard cap. Decision 60: the unobserved set caps at its learned offset L = 14.3 (was min(L, 0) = 0),
        // decayed over the dwell (decisions 61, 63): 18.27 min by 1 s re-integration, above the need 17.6 (the need binds, 17.6 rounds up to 18).
        const double cap_l = ref_gcap(c7, 14.3, x.glim);
        z[0].l_z = 14.3; z[0].has_learned = true;
        s = solve_in(&x, z, 1, 10);
        s.learned_start = true;
        witness_hold_solve(&s, &o);
        TEST_CHECK(cap_l > 18.1 && cap_l < 18.4 && o.changed && o.new_dwell_min == 18 && o.limited_by == WITNESS_LIM_NONE && fabs(o.r_cap - cap_l) < 0.1,
                   "60: lengthening 10 -> need 17.6 reaches the need 17.6 -> 18, under the learned set's cap L = 14.3 decayed (18.27)");
        {   // a learned lag of 30 caps the unobserved set at 30 (decayed), not at the bare TC (decision 60; was min(L, 0) = 0)
            z[0].l_z = 30.0;
            witness_hold_solve(&s, &o);
            TEST_CHECK(fabs(witness_zone_cap_dt(z, 1, 0) - 30.0) < 1e-12 && fabs(o.r_cap - ref_gcap(c7, 30.0, x.glim)) < 0.1,
                       "60: an unobserved learned set caps at L_z = 30 (34.05 min decayed), not at the bare TC");
            z[0].l_z = -10.0;
            TEST_CHECK(fabs(witness_zone_cap_dt(z, 1, 0) + 10.0) < 1e-12, "60: a negative learned offset caps at L_z (tightens)");
            z[0].l_z = 14.3;
        }
        // Bounded by 30 min: L 40 on a cold 1150 C hold with an empty guard (a roomy cap, well past r_now + 30).
        {
            const witness_seg_t cold_seg[1] = {{1150.0f, 60.0f, 10.0f}};
            const witness_fc_in_t cold = {.seg = cold_seg, .n = 1, .start_c = 1150.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 10.0f};
            z[0].l_z = 40.0;
            z[0].f_guard = 0.0;
            z[0].s_guard = 1.0;
            z[0].fc = &cold;
            witness_hold_solve(&s, &o);
            TEST_CHECK(o.r_need > 56.0 && o.r_cap > 56.0 && o.new_dwell_min == 55 && o.limited_by == WITNESS_LIM_ADD_MAX,
                       "56: bounded by the 45 min per-correction limit (10 -> 55), need and cap both past it");
            z[0].fc = &x.fc;
        }
        // After a look the learned offset no longer drives: only the observed set does.
        z[0].l_z = 14.3;
        z[0].f_guard = x.b0.f[c7];
        z[0].s_guard = x.b0.s[c7];
        z[1] = set_zone(&x, 1, true, 14.3);
        s = solve_in(&x, z, 2, 30);
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.r_need_zone == 1, "56: once a set is observed, the unobserved zone's L does not drive");
        // Two unobserved sets: shortening still waits for every set to be observed (observe_all).
        z[1] = set_zone(&x, 1, false, 0.0);
        z[1].l_z = 14.3; z[1].has_learned = true;
        s.learned_start = true;
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.note == WITNESS_NOTE_OBSERVE_ALL && !o.changed && o.new_dwell_min == 30, "56: several unobserved sets: the learned shortening is held (observe_all)");
    }
}

// Decisions 59-62 (owner 2026-12-14 fourth round, coordinator readings). Pins are 1 s re-integrations (ref_cap_after_ramp).
static void test_wp2i(void)
{
    wp2a_fix_t x;
    fix_init(&x);
    witness_hold_out_t o;
    witness_solve_in_t s;
    witness_zone_in_t z[2];
    const int c7 = x.c7;
    TEST_CHECK(fabs(WITNESS_GUARD_LAG_DECAY - 0.40) < 1e-15 && WITNESS_ADD_MAX_MIN == 45, "61/63/59: lambda 0.40 (owner) and the 45 min per-correction limit");

    // ---- 61: the decay applies only to the peak dwell and only when dT_cap > 0. A schedule from 20 C: 60 C/hr ramp to 1222 (full
    // dT), then the hold. Guard F = 0 at the start (s = 1), so the whole ramp is integrated at dT.
    {
        const witness_fc_in_t f20 = {.seg = x.seg, .n = 1, .start_c = 20.0f, .peak_idx = 0, .dwelling_peak = false, .peak_hold_min = 10.0f};
        const double dec = WITNESS_GUARD_LAG_DECAY;
        const double dts[3] = {25.0, 14.3, 40.0};
        for (int i = 0; i < 3; i++) {
            const double d = dts[i];
            const double ref_dec = ref_cap_after_ramp(c7, d, 1222.0 - d * dec, x.glim);   // ramp at dT, dwell at dT * dec
            const double ref_full = ref_cap_after_ramp(c7, d, 1222.0 - d, x.glim);        // no decay
            const double ref_ramp_too = ref_cap_after_ramp(c7, d * dec, 1222.0 - d * dec, x.glim); // decay wrongly on the ramp part too
            TEST_CHECK(ref_dec < ref_full - 5.0 && fabs(ref_dec - ref_ramp_too) > 1.0, "61 fixture: the three references differ (decayed dwell only / none / ramp too)");
            TEST_CHECK_NEAR(witness_hold_min_to_f_decayed(c7, 0.0, 1.0, d, &f20, x.glim, dec), ref_dec, 0.1, "61: dwell decayed, ramp part keeps the full dT_cap");
            TEST_CHECK_NEAR(witness_hold_min_to_f_decayed(c7, 0.0, 1.0, d, &f20, x.glim, 1.0), ref_full, 0.1, "61: scale 1 is the undecayed forecast");
            TEST_CHECK_NEAR(witness_hold_min_to_f(c7, 0.0, 1.0, d, &f20, x.glim), ref_full, 0.1, "61: witness_hold_min_to_f itself is never decayed");
        }
        // dT_cap <= 0: unchanged.
        const double neg = ref_cap_after_ramp(c7, -10.0, 1222.0 + 10.0, x.glim);
        TEST_CHECK_NEAR(witness_hold_min_to_f_decayed(c7, 0.0, 1.0, -10.0, &f20, x.glim, WITNESS_GUARD_LAG_DECAY), neg, 0.1, "61: a negative cap offset is not decayed");
        TEST_CHECK_NEAR(witness_hold_min_to_f_decayed(c7, 0.0, 1.0, 0.0, &f20, x.glim, WITNESS_GUARD_LAG_DECAY), ref_cap_after_ramp(c7, 0.0, 1222.0, x.glim), 0.1, "61: a zero cap offset is not decayed");
        // Through the solve: r_cap of an observed set (cautious offset 25) whose zone is still ramping to the peak.
        z[0] = set_zone(&x, 0, true, 25.0);
        z[0].f_fire = 0.0; z[0].s_fire = 1.0; z[0].f_guard = 0.0; z[0].s_guard = 1.0;
        z[0].fc = &f20;
        s = solve_in(&x, z, 1, 10);
        s.dwelling = false;
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.ok && fabs(o.r_cap - ref_cap_after_ramp(c7, 25.0, 1222.0 - 25.0 * dec, x.glim)) < 0.1,
                   "61: witness_hold_solve's r_cap uses the decayed dwell offset with the full ramp offset");
        // A trim slew inside the peak (dwell timer runs): the slew and the hold are the dwell portion. Goal 1222 + 10, slew 60 C/hr from
        // 1222: 10 min slew. Reference: ramp at dT, then 1 s steps of the slew at (T - dT * 0.40) and the hold at 1232 - dT * 0.40.
        {
            witness_fc_in_t ft = f20;
            ft.trim_now_c = 0.0f; ft.trim_final_c = 10.0f; ft.trim_slew_c_hr = 60.0f;
            heatwork_state_t r;
            heatwork_reset(&r);
            const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
            ref_run(&r, ramp, 1, 20.0f, 25.0);
            const double off = 25.0 * dec;
            for (int k = 0; k < 600; k++) heatwork_accumulate(&r, (float)(1222.0 + (k + 0.5) * (10.0 / 600.0) - off), true, 1.0f, true);
            double ref = -1.0;
            for (int k = 0; k < 6 * 3600; k++) {
                if (r.f[c7] >= x.glim) { ref = 10.0 + k / 60.0; break; }
                heatwork_accumulate(&r, (float)(1232.0 - off), true, 1.0f, true);
            }
            TEST_CHECK(ref > 0.0, "61 fixture: the slewing reference reaches the guard limit");
            TEST_CHECK_NEAR(witness_hold_min_to_f_decayed(c7, 0.0, 1.0, 25.0, &ft, x.glim, dec), ref, 0.2, "61: the trim slew belongs to the decayed dwell portion");
        }
    }

    // ---- 59: the owner's 45 min (see test_wp2h for the bounds); the enum keeps its value.
    TEST_CHECK((int)WITNESS_LIM_ADD_MAX == 7, "59: WITNESS_LIM_ADD_MAX keeps the numeric value of the old add_30");

    // ---- 60: before the first look, a zone without its own set follows the learned zones' caps, and an unobserved learned set caps at L_z.
    {
        const double cap14 = ref_gcap(c7, 14.3, x.glim), bare = ref_hold_after(c7, 0.0, 0, x.glim);
        TEST_CHECK(bare < 4.0 && cap14 > 18.1, "60 fixture: bare TC cap 3.67 min vs learned L 14.3 cap 18.27 min");
        z[0] = set_zone(&x, 0, false, 0.0);
        z[0].l_z = 14.3; z[0].has_learned = true;
        z[1] = set_zone(&x, 1, false, 0.0);
        z[1].has_set = false; // coneless relay zone
        s = solve_in(&x, z, 2, 10);
        s.learned_start = true;
        witness_hold_solve(&s, &o);
        TEST_CHECK(fabs(witness_zone_cap_dt(z, 2, 1) - 14.3) < 1e-12 && fabs(witness_zone_cap_dt_cautious(z, 2, 1) - 14.3) < 1e-12,
                   "60: a coneless zone follows the learned zone's cap offset before any look");
        TEST_CHECK(o.ok && o.note == WITNESS_NOTE_NONE && fabs(o.r_cap - cap14) < 0.1 && o.new_dwell_min == (int)floor(cap14),
                   "60: the coneless zone's guard cap is the learned zones' (18.27), not the bare thermocouple's 3.67 min");
        // Several learned zones: the median (even count: mean of the middle two).
        witness_zone_in_t m[4];
        memset(m, 0, sizeof(m));
        for (int i = 0; i < 4; i++) { m[i].zone = i; m[i].zone_ok = true; }
        m[0].has_set = true; m[0].has_learned = true; m[0].l_z = 10.0;
        m[1].has_set = true; m[1].has_learned = true; m[1].l_z = 30.0;
        m[2].has_set = true; m[2].has_learned = true; m[2].l_z = 50.0;
        TEST_CHECK(fabs(witness_zone_cap_dt(m, 4, 3) - 30.0) < 1e-12, "60: three learned zones: the median 30 caps the coneless zone");
        m[2].l_z = 20.0;
        m[1].l_z = 14.0;
        TEST_CHECK(fabs(witness_zone_cap_dt(m, 4, 3) - 14.0) < 1e-12, "60: median (10, 14, 20) = 14");
        m[2].has_learned = false; // a set that never learned offers no cap to follow
        TEST_CHECK(fabs(witness_zone_cap_dt(m, 4, 3) - 12.0) < 1e-12, "60: only learned sets count: (10, 14) = 12");
        m[0].zone_ok = false;
        TEST_CHECK(fabs(witness_zone_cap_dt(m, 4, 3) - 14.0) < 1e-12, "60: a faulted zone does not count");
        m[0].zone_ok = true; m[0].has_learned = false; m[1].has_learned = false;
        TEST_CHECK(witness_zone_cap_dt(m, 4, 3) == 0.0, "60: no learned zone and no look: the bare thermocouple");
        // Once any set is observed the observed sets' median rules again (47), the learned caps are ignored.
        m[0].has_learned = true; m[0].l_z = 40.0;
        m[1].has_set = true; m[1].observed = true; m[1].dt_in_use = 6.0;
        TEST_CHECK(fabs(witness_zone_cap_dt(m, 4, 3) - 6.0) < 1e-12, "60: with an observed set the coneless zone follows the observed median (47)");
        // Without a learned offset the unobserved cap stays min(l_z, 0).
        m[0].has_learned = false; m[0].l_z = 20.0;
        TEST_CHECK(witness_zone_cap_dt(m, 4, 0) == 0.0, "60: an unobserved set without a learned offset caps at the bare TC (min(l_z, 0))");
        m[0].l_z = -7.0;
        TEST_CHECK(witness_zone_cap_dt(m, 4, 0) == -7.0, "60: ... and a negative one tightens");
    }
}

static void test_hold_solve(void)
{
    wp2a_fix_t x;
    fix_init(&x);
    witness_hold_out_t o;
    witness_zone_in_t z[3];
    witness_solve_in_t s;

    TEST_CHECK_NEAR(witness_hold_min_to_f(x.c6, x.b0.f[x.c6], x.b0.s[x.c6], 25.0, &x.fc, 1.0), 39.9, 1.0, "fixture: r_need at dT 25 is 39.9 min");
    TEST_CHECK_NEAR(witness_hold_min_to_f(x.c7, x.b0.f[x.c7], x.b0.s[x.c7], 25.0, &x.fc, x.glim), 53.0, 1.0, "fixture: own guard cap at dT 25 is 53.0 min (limit 0.633)");
    TEST_CHECK_NEAR(witness_hold_min_to_f(x.c7, x.b8.f[x.c7], x.b8.s[x.c7], 0.0, &x.fc, x.glim), 13.2, 0.7, "fixture: bare guard of a ramp read 12 C behind caps at 13.2 min");
    {   // Decision 44a: fixed 60 C/hr reference, never above 1, equal to min(1, 1 s chart-point guard F + 0.10) for every valid firing cone.
        int n = 0, bad = 0;
        for (int c = 0; c < cone_table_count(); c++) {
            if (!witness_firing_cone_valid(c)) continue;
            const int g = witness_neighbour_cone(c, 1);
            const double l = witness_guard_limit_f(c, g), r = ref_guard_limit(c, g);
            n++;
            if (!(l <= 1.0) || !(fabs(l - (r < 1.0 ? r : 1.0)) < 0.004)) bad++;
        }
        TEST_CHECK(n >= 30 && bad == 0, "guard limit: every valid firing cone is min(1, chart-point guard F + 0.10) at the fixed 60 C/hr, never above 1");
        TEST_CHECK(fabs(witness_guard_limit_from_f(0.533) - 0.633) < 1e-12 && witness_guard_limit_from_f(0.95) == 1.0 &&
                       witness_guard_limit_from_f(1.2) == 1.0 && witness_guard_limit_from_f(0.9) == 1.0 && isnan(witness_guard_limit_from_f(NAN)),
                   "guard limit: chart-point F + 0.10, capped at 1 (0.533 -> 0.633, 0.95 -> 1, 1.2 -> 1)");
        TEST_CHECK(witness_guard_limit_f(-1, 0) != witness_guard_limit_f(-1, 0), "guard limit: a bad cone gives NaN");
    }
    TEST_CHECK_NEAR(x.glim, ref_guard_limit(x.c6, x.c7), 0.003, "fixture: the guard limit is the 1 s chart-point reference (0.633)");
    TEST_CHECK_NEAR(ref_hold_after(x.c7, 25.0, 0, x.glim), 53.0, 0.1, "fixture: 1 s re-integration gives the dT 25 cap 53.0");
    TEST_CHECK_NEAR(ref_hold_after(x.c7, 0.0, 0, x.glim), 3.67, 0.1, "fixture: 1 s re-integration gives the bare cap 3.67 (old limit 1: 20.05)");

    // Lengthening pin: 10 min hold, dT 14.3 -> dwell_min 18, nothing binding.
    z[0] = set_zone(&x, 0, true, 14.3);
    s = solve_in(&x, z, 1, 10);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && o.changed && o.action == WITNESS_ACT_LENGTHEN, "lengthening pin: changed, lengthen");
    TEST_CHECK_NEAR(o.r_need, 17.5, 0.5, "lengthening pin: r_need 17.5");
    // Decision 61: the guard cap at dT 14.3 is 18.27 at 0.40 (1 s re-integration, ref_gcap; 17.58 at 1/3, 25.7 undecayed): it no longer
    // binds against the need 17.6, so the hold goes to ceil(17.6) = 18, limited by the need.
    TEST_CHECK_NEAR(o.r_cap, ref_gcap(x.c7, 14.3, x.glim), 0.05, "lengthening pin: guard cap 18.27 (decayed)");
    TEST_CHECK(o.new_dwell_min == 18 && o.added_min == 8 && o.limited_by == WITNESS_LIM_NONE, "lengthening pin: dwell_min 18, +8, limited by the need (cap 18.27)");
    TEST_CHECK(o.r_need_zone == 0 && o.r_cap_zone == 0 && o.note == WITNESS_NOTE_NONE, "lengthening pin: zones named, no note");
    s = solve_in(&x, z, 1, 18);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && !o.changed && o.new_dwell_min == 18 && o.action == WITNESS_ACT_NONE, "repeat after the correction is a no-op");
    s = solve_in(&x, z, 1, 17); // need rounds up to 18, +1
    witness_hold_solve(&s, &o);
    TEST_CHECK(!o.changed && o.new_dwell_min == 17, "deadband: +1 min is no change");
    s = solve_in(&x, z, 1, 16); // 18, +2
    witness_hold_solve(&s, &o);
    TEST_CHECK(!o.changed && o.new_dwell_min == 16, "deadband: +2 min (to 18) is no change");
    s = solve_in(&x, z, 1, 15); // 18, +3
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.new_dwell_min == 18, "deadband: +3 min is a change");

    // Decisions 53, 59: 45 min added per correction (a cold 1150 C hold, dT 40, a roomy guard): 10 -> 55.
    z[0] = set_zone(&x, 0, true, 40.0);
    const witness_seg_t cold_seg[1] = {{1150.0f, 60.0f, 10.0f}};
    const witness_fc_in_t cold = {.seg = cold_seg, .n = 1, .start_c = 1150.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 10.0f};
    z[0].f_guard = 0.0; z[0].s_guard = 1.0; z[0].fc = &cold;
    s = solve_in(&x, z, 1, 10);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.new_dwell_min == 55 && o.limited_by == WITNESS_LIM_ADD_MAX && o.added_min == 45, "bounds: 45 min added per correction (10 -> 55, decision 59)");
    s.dwell_min_old = 30;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 75 && o.limited_by == WITNESS_LIM_ADD_MAX, "bounds: 30 -> 75 (need 92.5)");
    s = solve_in(&x, z, 1, 10);
    s.headroom_min = 20;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 30 && o.limited_by == WITNESS_LIM_FIRING_120, "bounds: headroom 20 limits to +20");
    s.headroom_min = 45;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 55 && o.limited_by == WITNESS_LIM_ADD_MAX, "bounds: headroom 45 ties the 45 min cap");
    s.headroom_min = 44;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 54 && o.limited_by == WITNESS_LIM_FIRING_120, "bounds: headroom 44 is below the 45 min cap");
    s.headroom_min = 0;
    witness_hold_solve(&s, &o);
    TEST_CHECK(!o.changed && o.new_dwell_min == 10 && o.limited_by == WITNESS_LIM_FIRING_120, "bounds: no headroom, no lengthening");
    s.headroom_min = -5;
    witness_hold_solve(&s, &o);
    TEST_CHECK(!o.changed && o.new_dwell_min == 10, "bounds: negative headroom is none");

    // Rounding clamp: float noise in elapsed + (old - elapsed) + 60 never lands above old + 60 (the diff check
    // would refuse it). A cold schedule (peak 700 C) needs "forever", so every apply is 60-bound.
    {
        const witness_seg_t cold_seg[1] = {{700.0f, 60.0f, 10.0f}};
        witness_fc_in_t cold = {.seg = cold_seg, .n = 1, .start_c = 700.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 10.0f};
        witness_zone_in_t cz = set_zone(&x, 0, true, 14.3);
        cz.f_fire = 0.9;
        cz.s_fire = x.b0.s[x.c6];
        cz.fc = &cold;
        witness_solve_in_t cs = solve_in(&x, &cz, 1, 100);
        int bad = 0, cnt = 0;
        for (int sec = 1; sec < 6000; sec += 7) {
            cs.segment_elapsed_s = (float)sec;
            witness_hold_solve(&cs, &o);
            cnt++;
            if (!o.ok || o.new_dwell_min > 100 + WITNESS_ADD_MAX_MIN || o.new_dwell_min < 100) bad++;
        }
        TEST_CHECK(cnt > 800 && bad == 0, "bounds: 30 min holds after rounding for every elapsed time (clamp after the ceil)");
        cs = solve_in(&x, &cz, 1, 1420);
        witness_hold_solve(&cs, &o);
        TEST_CHECK(o.new_dwell_min == WITNESS_DWELL_MAX_MIN && o.limited_by == WITNESS_LIM_DWELL_MAX, "bounds: dwell_min never above 1440");
        // The firing headroom holds after rounding too (a +1 from the ceil would beat the 120 min limit).
        cs = solve_in(&x, &cz, 1, 100);
        cs.headroom_min = 20;
        int hbad = 0, hcnt = 0;
        for (int sec = 1; sec < 6000; sec += 7) {
            cs.segment_elapsed_s = (float)sec;
            witness_hold_solve(&cs, &o);
            hcnt++;
            if (!o.ok || o.new_dwell_min != 120 || o.added_min != 20 || o.limited_by != WITNESS_LIM_FIRING_120) hbad++;
        }
        TEST_CHECK(hcnt > 800 && hbad == 0, "bounds: headroom 20 holds after rounding for every elapsed time");
        // Non-finite elapsed time is refused; a hold already past its end is ok with no change.
        cs = solve_in(&x, &cz, 1, 100);
        cs.segment_elapsed_s = NAN;
        witness_hold_solve(&cs, &o);
        TEST_CHECK(!o.ok && !o.changed, "NaN elapsed: not ok");
        cs.segment_elapsed_s = INFINITY;
        witness_hold_solve(&cs, &o);
        TEST_CHECK(!o.ok && !o.changed, "infinite elapsed: not ok");
        cs.segment_elapsed_s = 6000.0f; // exactly the scheduled end
        witness_hold_solve(&cs, &o);
        TEST_CHECK(o.ok && !o.changed && o.new_dwell_min == 100, "elapsed == dwell_min: ok, no change");
        cs.segment_elapsed_s = 6600.0f; // past the scheduled end
        witness_hold_solve(&cs, &o);
        TEST_CHECK(o.ok && !o.changed && o.new_dwell_min == 100, "elapsed past dwell_min: ok, no change");
    }
    // WP2e B2: a 0 min peak hold observed in the final ramp (not yet dwelling) is correctable: the fixture's hand
    // values (dT 14.3 C: r_need 17.6 min, decayed cap 18.27; decisions 61, 63) give dwell_min 0 -> 18 (the need rounded up). Once dwelling at elapsed 0 with a 0 min
    // hold the scheduled end is reached: nothing to correct.
    z[0] = set_zone(&x, 0, true, 14.3);
    s = solve_in(&x, z, 1, 0);
    s.dwelling = false;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && o.changed && o.action == WITNESS_ACT_LENGTHEN && o.new_dwell_min == 18 && o.added_min == 18,
               "B2: a 0 min hold observed in the ramp lengthens to 18 (r_need 17.6 rounded up, cap 18.27)");
    TEST_CHECK_NEAR(o.r_need, 17.5, 0.5, "B2: r_need 17.5 min from the ramp");
    s.dwelling = true;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && !o.changed && o.new_dwell_min == 0, "B2: dwelling in the peak with a 0 min hold: scheduled end reached, no change");
    // Both halves of "dwelling in the peak": dwelling in an EARLIER segment (peak is segment 1) is no peak dwell,
    // so the 0 min hold is still correctable; and ramping in the peak segment (not dwelling) likewise (above).
    s.dwelling = true;
    s.seg_idx = 0;
    s.witness_seg = 1;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && !o.nothing_to_correct && o.changed && o.new_dwell_min == 18 && o.r_now == 0.0,
               "B2: dwelling in a segment BEFORE the peak is not a peak dwell: a 0 min peak hold still lengthens to 18");
    s.dwelling = true;
    s.seg_idx = 1;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && o.nothing_to_correct && !o.changed, "B2: dwelling in the peak segment itself: nothing to correct");

    // Guard cap from another zone (zone 1: no set, relay-driving). Decision 47 (2026-12-14): it is forecast at the MEDIAN
    // of the observed sets' offsets (zone 0's 25 C), not the bare TC. The guard read 12 C ahead of the TC reading
    // (ramp at dT -12) plus the 25 C median offset is a state 13 C behind the schedule holding at 1222 - 25 C: 1 s re-integration cap.
    z[0] = set_zone(&x, 0, true, 25.0);
    z[1] = set_zone(&x, 1, false, 0.0);
    z[1].has_set = false;
    {
        heatwork_state_t ah;
        heatwork_reset(&ah);
        const witness_seg_t ramp[1] = {{1222.0f, 60.0f, 0.0f}};
        ref_run(&ah, ramp, 1, 20.0f, -12.0);
        z[1].f_guard = ah.f[x.c7];
        z[1].s_guard = ah.s[x.c7];
        const double capref = ref_cap_after_ramp(x.c7, 13.0, 1222.0 - 25.0 * WITNESS_GUARD_LAG_DECAY, x.glim); // 20.5 decayed at 0.40 (19.2 at 1/3, 37.5 undecayed)
        s = solve_in(&x, z, 2, 9);
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.changed && o.limited_by == WITNESS_LIM_GUARD_CAP && o.r_cap_zone == 1 && o.new_dwell_min >= (int)floor(capref) - 1 &&
                       o.new_dwell_min <= (int)floor(capref) + 1 && o.new_dwell_min > 9,
                   "guard cap: a setless zone caps at the median offset (25 C, one observed set), not the bare TC");
        TEST_CHECK(o.r_need > o.r_cap && o.r_need_zone == 0, "guard cap: r_need exceeds the cap (both zones named)");
        // Mutation anchor: at the bare TC the same guard (12 C ahead) is capped far lower (decision 47 removed this).
        const double bare = ref_cap_after_ramp(x.c7, -12.0, 1222.0, x.glim);
        TEST_CHECK(bare < capref - 5.0, "guard cap: the bare-TC cap would be much tighter than the median-offset cap");
        // No observed set: bare TC again (zone 0 unobserved is a driver-less case, so give it an own observed twin: none).
        z[0].observed = false;
        z[0].l_z = 0.0;
        TEST_CHECK(witness_zone_cap_dt(z, 2, 1) == 0.0, "median cap dt: no observed set -> bare TC (0)");
        z[0].observed = true;
        s = solve_in(&x, z, 2, 14);
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.changed && o.new_dwell_min >= (int)floor(capref) - 1 && o.new_dwell_min <= (int)floor(capref) + 1,
                   "cap: the hold of 14 is below the cap (20.5) and still lengthens to it");
        s = solve_in(&x, z, 2, 30);
        witness_hold_solve(&s, &o);
        TEST_CHECK(o.new_dwell_min >= 30 && o.limited_by != WITNESS_LIM_ELAPSED, "cap never cuts the scheduled hold");
    }
    // observed zone alone: capped at its own dT decayed (28.97; 53.0 undecayed), not at the bare TC (3.7): need 39.9 -> 27
    s = solve_in(&x, z, 1, 10);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == (int)floor(ref_gcap(x.c7, 25.0, x.glim)) && o.limited_by == WITNESS_LIM_GUARD_CAP, "cap source: an observed zone is capped at its own dT (28.97, not the bare 3.7 min)");

    // Cap source of an unobserved set WITHOUT has_learned: min(L_z, 0) (decision 60 lets a learned set cap at L_z; not this zone).
    z[1] = set_zone(&x, 1, false, 0.0);
    z[1].f_guard = x.b8.f[x.c7];
    z[1].s_guard = x.b8.s[x.c7];
    z[1].l_z = 30.0;
    s = solve_in(&x, z, 2, 2);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.limited_by == WITNESS_LIM_GUARD_CAP && o.new_dwell_min == 13 && o.r_cap_zone == 1,
               "cap source: an unobserved set with L_z +30 is capped at the bare TC (floor 13.22 = 13 min)");
    z[1].l_z = -10.0;
    const double neg = witness_hold_min_to_f(x.c7, x.b8.f[x.c7], x.b8.s[x.c7], -10.0, &x.fc, x.glim);
    witness_hold_solve(&s, &o);
    TEST_CHECK(neg < 11.0 && o.r_cap_zone == 1 && fabs(o.r_cap - neg) < 1e-9, "cap source: a negative L_z tightens the cap");
    z[1].zone_ok = false;
    z[1].l_z = 0.0;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.r_cap_zone == 0, "a faulted zone no longer caps");

    // Multi-set drive: max over the driving sets, not the first.
    z[0] = set_zone(&x, 0, true, 14.3);
    z[1] = set_zone(&x, 1, true, 25.0);
    s = solve_in(&x, z, 2, 10);
    witness_hold_solve(&s, &o);
    // Zone 1 (dT 25) needs 39.9 min but zone 0's own guard (dT 14.3) caps at 18.27 at 0.40 (17.58 at 1/3; 25.73 undecayed) at the 0.633 limit: floor 18.
    TEST_CHECK(o.new_dwell_min == 18 && o.r_need_zone == 1 && o.limited_by == WITNESS_LIM_GUARD_CAP && o.r_cap_zone == 0,
               "multi-set: drives from the set needing the most (zone 1, need 40), capped by zone 0's guard at 18");
    z[0].pinned = true;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 18 && o.r_need_zone == 0, "multi-set: pinned zone 0 alone drives (need 17.6 -> 18, under its cap 18.27, not 40)");
    z[0].pinned = false;
    z[1].pinned = true;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 18 && o.r_need_zone == 1, "multi-set: pinned zone 1 alone drives (need 40, capped at 18 by zone 0's guard)");
    z[1].pinned = false;
    z[1].observed = false;
    z[1].f_guard = x.bfar.f[x.c7]; // its bare guard (dT min(L_z, 0) = 0) must not cap here: read 30 C behind
    z[1].s_guard = x.bfar.s[x.c7];
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 18 && o.r_need_zone == 0, "multi-set: an unobserved set does not drive");
    z[1].observed = true;
    z[1].zone_ok = false;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 18 && o.r_need_zone == 0, "multi-set: a faulted set stops driving");
    z[0].observed = false;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && !o.changed && o.note == WITNESS_NOTE_NO_DRIVER && o.new_dwell_min == 10, "no driving set: no change");

    // Shortening (hold 40, need 17.5, dT 14.3): at most half the remaining hold: 20.
    z[0] = set_zone(&x, 0, true, 14.3);
    s = solve_in(&x, z, 1, 40);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.action == WITNESS_ACT_SHORTEN && o.new_dwell_min == 20 && o.limited_by == WITNESS_LIM_HALF && o.added_min == 0,
               "shorten: half of the remaining hold (40 -> 20), limited_by half");
    // Decision 68 (M3): a lower bound (lb_only) never authorises a shortening: treated as unobserved, the hold is kept.
    z[0].lb_only = true;
    witness_hold_solve(&s, &o);
    TEST_CHECK(!(o.changed && o.action == WITNESS_ACT_SHORTEN) && o.new_dwell_min == 40, "68 M3: a lone lb_only ahead set does not shorten the hold");
    z[0].lb_only = false;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.action == WITNESS_ACT_SHORTEN, "68 M3 contrast: without lb_only the same set shortens");
    s.dwell_min_old = 30;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 18 && o.limited_by == WITNESS_LIM_NONE, "shorten: need above half (30 -> 18)");
    s.dwell_min_old = 200;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.new_dwell_min == 140 && o.limited_by == WITNESS_LIM_CORR_60, "shorten: 60 min per correction (200 -> 140)");
    // Dwell elapsed: 10 min into the peak hold of 40 (state 10 min later).
    {
        heatwork_state_t b10 = x.b0;
        for (int i = 0; i < 600; i++) heatwork_accumulate(&b10, 1222.0f, true, 1.0f, true);
        witness_zone_in_t zd = set_zone(&x, 0, true, 14.3);
        zd.f_fire = b10.f[x.c6];
        zd.s_fire = b10.s[x.c6];
        zd.f_guard = b10.f[x.c7];
        zd.s_guard = b10.s[x.c7];
        witness_solve_in_t sd = solve_in(&x, &zd, 1, 40);
        sd.segment_elapsed_s = 600.0f;
        witness_hold_solve(&sd, &o);
        TEST_CHECK_NEAR(o.elapsed_min, 10.0, 1e-6, "elapsed: 600 s while dwelling in the peak is 10 min");
        TEST_CHECK(o.r_now == 30.0 && o.new_dwell_min == 25 && o.limited_by == WITNESS_LIM_HALF,
                   "elapsed: 10 min in, 30 left, half 15 -> dwell_min 25");
        sd.dwelling = false; // ramping: the counter runs too but the dwell has not started
        witness_hold_solve(&sd, &o);
        TEST_CHECK(o.elapsed_min == 0.0 && o.r_now == 40.0 && o.new_dwell_min == 20, "elapsed: 0 while ramping (hold 40, half 20)");
        TEST_CHECK(witness_dwell_elapsed_min(2, 2, false, 600.0f) == 0.0 && witness_dwell_elapsed_min(2, 2, true, 600.0f) == 10.0 &&
                       witness_dwell_elapsed_min(1, 2, true, 600.0f) == 0.0 && witness_dwell_elapsed_min(2, 2, true, 0.0f) == 0.0,
                   "elapsed: only while dwelling in the peak segment");
        sd.dwelling = true;
        sd.seg_idx = 0;
        sd.witness_seg = 3; // before the peak: the counter belongs to another segment
        witness_hold_solve(&sd, &o);
        TEST_CHECK(o.elapsed_min == 0.0, "elapsed: before the peak segment is 0");
    }
    // Several sets, none pinned, a placed one never observed: held with observe_all.
    z[0] = set_zone(&x, 0, true, 14.3);
    z[1] = set_zone(&x, 1, false, 0.0);
    z[1].f_guard = x.bfar.f[x.c7]; // the bare guard must not cap the shortening fixtures
    z[1].s_guard = x.bfar.s[x.c7];
    s = solve_in(&x, z, 2, 40);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.ok && !o.changed && o.note == WITNESS_NOTE_OBSERVE_ALL && o.new_dwell_min == 40, "multi-set shorten: an unobserved placed set holds the hold (observe_all)");
    z[0].pinned = true;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.new_dwell_min == 20 && o.note == WITNESS_NOTE_NONE, "multi-set shorten: a pinned set shortens alone");
    z[0].pinned = false;
    z[1].observed = true;
    z[1].dt_in_use = 14.3;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.new_dwell_min == 20, "multi-set shorten: all observed shortens");
    z[1].observed = false;
    z[1].zone_ok = false;
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.new_dwell_min == 20 && o.note == WITNESS_NOTE_NONE, "multi-set shorten: a faulted placed set does not block");
    z[1] = set_zone(&x, 1, false, 0.0);
    z[1].f_guard = x.bfar.f[x.c7];
    z[1].s_guard = x.bfar.s[x.c7];
    s = solve_in(&x, z, 2, 10);
    witness_hold_solve(&s, &o);
    TEST_CHECK(o.changed && o.new_dwell_min == 18, "lengthening with an unobserved set still applies");
    s = solve_in(&x, z, 1, 40);
    s.shorten_trim_first = true;
    witness_hold_solve(&s, &o);
    TEST_CHECK(!o.changed && o.note == WITNESS_NOTE_TRIM_FIRST && o.new_dwell_min == 40, "shorten held while trims reduce first");
    s = solve_in(&x, z, 0, 40);
    witness_hold_solve(&s, &o);
    TEST_CHECK(!o.ok && !o.changed, "bad input: not ok");
    witness_hold_solve(NULL, &o);
    TEST_CHECK(!o.ok, "NULL input: not ok");
}

static profile_t *mk_profile(void)
{
    profile_t *p = (profile_t *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    memcpy(p->name, "wp2a", 5);
    p->zone_mask = 3;
    p->segment_count = 3;
    p->segments[0] = (profile_segment_t){.target_c = 200.0f, .ramp_c_per_hr = 100.0f, .dwell_min = 5, .seg_kind = PROFILE_SEG_KIND_ZONE_RAMP};
    p->segments[1] = (profile_segment_t){.target_c = 1222.0f, .ramp_c_per_hr = 60.0f, .dwell_min = 30, .seg_kind = PROFILE_SEG_KIND_ZONE_RAMP};
    p->segments[2] = (profile_segment_t){.target_c = 100.0f, .ramp_c_per_hr = 0.0f, .dwell_min = 0, .seg_kind = PROFILE_SEG_KIND_ZONE_RAMP};
    p->on_off_rule_count = 1;
    p->on_off_rules[0].segment_index = 1;
    p->on_off_rules[0].zone_index = 2;
    p->on_off_rules[0].enable = 1;
    return p;
}

static void test_diff_check(void)
{
    profile_t *w = mk_profile(), *c = mk_profile();
    TEST_CHECK(w && c, "diff check: profiles allocated");
    if (!w || !c) { free(w); free(c); return; }
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: identical profiles pass");
    c->segments[1].dwell_min = 55;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: dwell +25 passes");
    c->segments[1].dwell_min = 90;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: dwell +60 (at the limit) passes");
    c->segments[1].dwell_min = 91;
    TEST_CHECK(!witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: dwell +61 refused");
    c->segments[1].dwell_min = 0;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: dwell -30 passes");
    w->segments[1].dwell_min = 61;
    TEST_CHECK(!witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: dwell -61 refused");
    w->segments[1].dwell_min = 60;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: dwell -60 (at the limit) passes");
    w->segments[1].dwell_min = 30;
    c->segments[1].dwell_min = 10;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 10.0), "diff check: new == elapsed (10.0) passes");
    TEST_CHECK(!witness_candidate_diff_ok(w, c, 1, 10.2), "diff check: new 10 < ceil(10.2) = 11 refused");
    c->segments[1].dwell_min = 11;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 10.2), "diff check: new 11 >= ceil(10.2) passes");
    w->segments[1].dwell_min = 1400;
    c->segments[1].dwell_min = 1440;
    TEST_CHECK(witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: 1440 passes");
    c->segments[1].dwell_min = 1441;
    TEST_CHECK(!witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: 1441 refused");
    w->segments[1].dwell_min = 30;
    c->segments[1].dwell_min = 30;

    // each other field changed one at a time (with a legal dwell change on the witness segment) is refused
    int rejected = 0, tried = 0;
#define MUT(expr)                                                  \
    do {                                                           \
        profile_t *p = mk_profile();                               \
        p->segments[1].dwell_min = 40;                             \
        expr;                                                      \
        tried++;                                                   \
        if (!witness_candidate_diff_ok(w, p, 1, 0.0)) rejected++;  \
        free(p);                                                   \
    } while (0)
    MUT(p->segments[1].target_c += 1.0f);
    MUT(p->segments[1].ramp_c_per_hr += 1.0f);
    MUT(p->segments[1].seg_kind = PROFILE_SEG_KIND_RELAY_IO);
    MUT(p->segments[1].io_target = 3);
    MUT(p->segments[1].io_state = 1);
    MUT(p->segments[1].io_blocking = 1);
    MUT(p->segments[1].io_leave_on_at_end = 1);
    MUT(p->segments[0].target_c += 1.0f);
    MUT(p->segments[0].ramp_c_per_hr += 1.0f);
    MUT(p->segments[0].dwell_min += 1);
    MUT(p->segments[0].seg_kind = PROFILE_SEG_KIND_RELAY_IO);
    MUT(p->segments[0].io_target = 3);
    MUT(p->segments[0].io_state = 1);
    MUT(p->segments[0].io_blocking = 1);
    MUT(p->segments[0].io_leave_on_at_end = 1);
    MUT(p->segments[2].dwell_min += 1);
    MUT(p->segments[2].target_c += 1.0f);
    MUT(p->segments[3].target_c = 5.0f);
    MUT(p->segments[11].dwell_min = 5);
    MUT(p->segment_count = 2);
    MUT(p->zone_mask = 1);
    MUT(p->name[0] = 'X');
    MUT(p->on_off_rule_count = 0);
    MUT(p->on_off_rules[0].segment_index = 0);
    MUT(p->on_off_rules[0].zone_index = 1);
    MUT(p->on_off_rules[0].enable = 0);
    MUT(p->on_off_rules[0].phase_mask = 1);
    MUT(p->on_off_rules[0].direction_mask = 1);
    MUT(p->on_off_rules[0].temp_source = 1);
    MUT(p->on_off_rules[0].temp_ref_zone = 1);
    MUT(p->on_off_rules[0].temp_cmp = 1);
    MUT(p->on_off_rules[0].temp_threshold_c = 5.0f);
    MUT(p->on_off_rules[0].time_start_s = 5);
    MUT(p->on_off_rules[0].time_stop_s = 5);
    MUT(p->on_off_rules[0].invert = 1);
    MUT(p->on_off_rules[7].enable = 1);
#undef MUT
    TEST_CHECK(tried == 36 && rejected == tried, "diff check: every other field changed one at a time is refused");
    {
        profile_t *p = mk_profile();
        p->segments[1].dwell_min = 40;
        TEST_CHECK(witness_candidate_diff_ok(w, p, 1, 0.0), "diff check: the legal dwell change alone passes (control for the mutations)");
        TEST_CHECK(!witness_candidate_diff_ok(w, p, 0, 0.0), "diff check: dwell change on a segment other than witness_seg refused");
        TEST_CHECK(!witness_candidate_diff_ok(w, p, 3, 0.0) && !witness_candidate_diff_ok(w, p, -1, 0.0), "diff check: witness_seg out of range refused");
        free(p);
    }
    w->segments[1].seg_kind = c->segments[1].seg_kind = PROFILE_SEG_KIND_RELAY_IO;
    TEST_CHECK(!witness_candidate_diff_ok(w, c, 1, 0.0), "diff check: witness_seg must be a ZONE_RAMP segment");
    TEST_CHECK(!witness_candidate_diff_ok(NULL, c, 1, 0.0) && !witness_candidate_diff_ok(w, c, 1, NAN), "diff check: NULL and NaN refused");
    free(w);
    free(c);
}

static void test_late_look(void)
{
    // owner 2026-12-15: hold-0 firings get one more look WITNESS_LATE_LOOK_LEAD_MIN (10) min before the peak; firings with a hold do not
    TEST_CHECK(witness_late_look_lead_min(0) == 10 && witness_late_look_lead_min(1) == 0 && witness_late_look_lead_min(30) == 0 &&
                   witness_late_look_lead_min(-1) == 0,
               "late look: lead 10 min for hold 0 only");
    TEST_CHECK(WITNESS_RAMP_LOOK_LEAD_MIN == 30, "ramp look: lead 30 min (the plan's ramp look, the sim's EV_RAMP 30)");
    // WP11 trigger: rate > 0 follows the live shared setpoint, rate 0 (step) the lagging zone's measured temperature at 60 C/h
    TEST_CHECK(witness_look_threshold_c(10, 1222.0, 100.0) == 1222.0 - 100.0 * 10.0 / 60.0, "look threshold: peak - rate * lead / 60");
    TEST_CHECK(witness_look_threshold_c(10, 1222.0, 0.0) == 1212.0 && witness_look_threshold_c(30, 1222.0, -5.0) == 1192.0,
               "look threshold: a step segment assumes 60 C/h");
    TEST_CHECK(!witness_look_reached(10, 1222.0, 100.0, 1205.0, NAN) && witness_look_reached(10, 1222.0, 100.0, 1206.0, NAN),
               "late look reached: setpoint >= peak - rate * 10 / 60 (1205.33)");
    TEST_CHECK(!witness_look_reached(10, 1222.0, 100.0, 1100.0, 1300.0), "rate > 0 ignores the measured temperature");
    TEST_CHECK(!witness_look_reached(10, 1222.0, 0.0, 1222.0, 1211.9) && witness_look_reached(10, 1222.0, 0.0, 0.0, 1212.0),
               "rate 0: the zone temperature >= peak - 60 * 10 / 60 reaches, the setpoint does not");
    TEST_CHECK(!witness_look_reached(10, 1222.0, 0.0, 1222.0, NAN), "rate 0: no valid zone temperature never reaches");
    TEST_CHECK(!witness_look_reached(0, 1222.0, 100.0, 1222.0, 1222.0) && !witness_look_reached(-5, 1222.0, 100.0, 1222.0, 1222.0) &&
                   !witness_look_reached(10, NAN, 100.0, 1222.0, 1222.0) && !witness_look_reached(10, 1222.0, INFINITY, 1222.0, 1222.0),
               "look reached: no lead, NaN peak or infinite rate never reaches");
    TEST_CHECK(witness_look_eta_min(10, 1222.0, 60.0, 1190.0, NAN) == (1212.0 - 1190.0) / 60.0 * 60.0 && witness_look_eta_min(10, 1222.0, 60.0, 1300.0, NAN) == 0.0,
               "eta: minutes at the segment rate, 0 once reached");
    TEST_CHECK(witness_look_eta_min(10, 1222.0, 0.0, 0.0, 1202.0) == 10.0 && isnan(witness_look_eta_min(10, 1222.0, 0.0, 0.0, NAN)) &&
                   isnan(witness_look_eta_min(0, 1222.0, 60.0, 1.0, 1.0)),
               "eta: a step peak uses 60 C/h on the zone temperature; unknown is NaN");
}

void run_test_witness_cone(void)
{
    TEST_SECTION("witness_cone");
    TEST_CHECK(witness_firing_cone_valid(widx("018")) && witness_firing_cone_valid(widx("13")) &&
                   witness_firing_cone_valid(widx("6")) && !witness_firing_cone_valid(widx("019")) &&
                   !witness_firing_cone_valid(widx("14")) && !witness_firing_cone_valid(-1) &&
                   !witness_firing_cone_valid(widx("5HALF")) && !witness_firing_cone_valid(widx("05HALF")),
               "valid firing cones 018 to 13");
    test_sensitivity();
    test_states();
    test_hot_start();
    test_hold_rate_record();
    test_forecast();
    test_cone_set();
    test_inference();
    test_refusals();
    test_hold_solve();
    test_wp2g();
    test_wp2h();
    test_wp2i();
    test_diff_check();
    test_late_look();
}
