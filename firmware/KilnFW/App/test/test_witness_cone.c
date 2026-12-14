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
static void ref_run(heatwork_state_t *s, const witness_seg_t *seg, int n, float start_c, double dt_c)
{
    float t = start_c;
    for (int i = 0; i < n; i++) {
        const float step = seg[i].rate_c_hr / 3600.0f;
        if (seg[i].rate_c_hr > 0.0f) {
            while (t < seg[i].target_c) {
                heatwork_accumulate(s, (float)(t - dt_c), true, 1.0f, true);
                t += step;
            }
            while (t > seg[i].target_c) {
                heatwork_accumulate(s, (float)(t - dt_c), true, 1.0f, true);
                t -= step;
            }
        }
        t = seg[i].target_c;
        for (float m = 0.0f; m < seg[i].hold_min * 60.0f - 0.5f; m += 1.0f)
            heatwork_accumulate(s, (float)(t - dt_c), true, 1.0f, true);
    }
}

static double rel_err(double a, double ref) { return fabs(a - ref) / ref; }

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
            const double fc = witness_forecast_f(c, 0.0, 0.0, dts[di], &in);
            const double e = rel_err(fc, ref.f[c]);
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
            const double fm = witness_forecast_f(c, mid.f[c], mid.s[c], dts[di], &in2);
            const double em = rel_err(fm, ref.f[c]);
            if (em > worst) worst = em;
            TEST_CHECK(em < 0.015, "forecast from a mid-ramp state within 1.5 % of the full re-integration");
            cases++;
        }
    }
    printf("   forecast: %d cases, worst relative error %.4f\n", cases, worst);

    const int c6 = widx("6");
    witness_fc_in_t base = {.seg = sched, .n = 2, .start_c = 20.0f, .peak_idx = 1, .peak_hold_min = 20.0f};
    const double f0 = witness_forecast_f(c6, 0.0, 0.0, 0.0, &base);
    // Zero-time segments: a trailing free cool and a non-ramp segment add nothing.
    const witness_seg_t zt[4] = {{1000.0f, 60.0f, 60.0f}, {1200.0f, 100.0f, 20.0f}, {500.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 0.0f}};
    witness_fc_in_t inz = base;
    inz.seg = zt;
    inz.n = 4;
    TEST_CHECK_NEAR(witness_forecast_f(c6, 0.0, 0.0, 0.0, &inz), f0, 1e-12, "free-cool / zero-time segments count as no time");

    // Trim slew stepped as a ramp at the trim rate: equals the explicit two-segment schedule.
    const witness_seg_t peak1[1] = {{1200.0f, 60.0f, 0.0f}};
    witness_fc_in_t it = {.seg = peak1, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 30.0f,
                          .trim_now_c = 0.0f, .trim_final_c = 12.0f, .trim_slew_c_hr = 60.0f};
    const witness_seg_t expl[2] = {{1200.0f, 60.0f, 0.0f}, {1212.0f, 60.0f, 30.0f}};
    witness_fc_in_t ie = {.seg = expl, .n = 2, .start_c = 20.0f, .peak_idx = -1};
    TEST_CHECK_NEAR(witness_forecast_f(c6, 0.0, 0.0, 5.0, &it), witness_forecast_f(c6, 0.0, 0.0, 5.0, &ie), 1e-12,
                    "trim slew equals the explicit ramp then hold");
    it.trim_slew_c_hr = 0.0f; // steps in at once: no slew time
    const witness_seg_t expz[2] = {{1200.0f, 60.0f, 0.0f}, {1212.0f, 0.0f, 30.0f}};
    witness_fc_in_t iz = {.seg = expz, .n = 2, .start_c = 20.0f, .peak_idx = -1};
    TEST_CHECK_NEAR(witness_forecast_f(c6, 0.0, 0.0, 5.0, &it), witness_forecast_f(c6, 0.0, 0.0, 5.0, &iz), 1e-12,
                    "an instant trim jumps with no slew time");

    // Dwelling in the peak while stalled 10 C under the target: held at what it reaches.
    witness_fc_in_t id = {.seg = peak1, .n = 1, .start_c = 1190.0f, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = 30.0f};
    heatwork_state_t hr;
    heatwork_reset(&hr);
    for (int i = 0; i < 30 * 60; i++) heatwork_accumulate(&hr, 1190.0f, true, 1.0f, true);
    TEST_CHECK(rel_err(witness_forecast_f(c6, 0.0, 0.0, 0.0, &id), hr.f[c6]) < 0.001, "stalled dwell holds at the reached temperature");
    id.start_c = 1210.0f; // above the target: held at the target
    heatwork_reset(&hr);
    for (int i = 0; i < 30 * 60; i++) heatwork_accumulate(&hr, 1200.0f, true, 1.0f, true);
    TEST_CHECK(rel_err(witness_forecast_f(c6, 0.0, 0.0, 0.0, &id), hr.f[c6]) < 0.001, "dwell above the target holds at the target");

    // Hold minutes to Half / Down: exact (linear in the hold), ordered, 0 when already there, INFINITY when cold.
    witness_fc_in_t ih = {.seg = peak1, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 0.0f};
    const double dn = witness_down_in(c6, 0.0, 0.0, 0.0, &ih), hf = witness_half_in(c6, 0.0, 0.0, 0.0, &ih);
    ih.peak_hold_min = (float)dn;
    TEST_CHECK(dn > 0.0 && isfinite(dn) && hf >= 0.0 && hf < dn, "half_in < down_in, both finite");
    TEST_CHECK_NEAR(witness_forecast_f(c6, 0.0, 0.0, 0.0, &ih), 1.0, 1e-5, "forecast at down_in minutes is F = 1");
    TEST_CHECK(witness_down_in(c6, 5.0, 1.0, 0.0, &ih) == 0.0, "already down: 0 min");
    const witness_seg_t cold[1] = {{350.0f, 60.0f, 0.0f}};
    witness_fc_in_t ic = {.seg = cold, .n = 1, .start_c = 20.0f, .peak_idx = 0};
    TEST_CHECK(isinf(witness_down_in(c6, 0.0, 0.0, 0.0, &ic)), "no heat work at the hold temperature: INFINITY");
    TEST_CHECK(isnan(witness_forecast_f(-1, 0.0, 0.0, 0.0, &ic)) && isnan(witness_forecast_f(c6, 0.0, 0.0, 0.0, NULL)),
               "bad input is NaN");
}

static void test_cone_set(void)
{
    const int lo = widx("018"), hi = widx("13"), c6 = widx("6");
    int checked = 0, miss = 0;
    for (int i = 0; i < HEATWORK_CHART_POINT_COUNT; i++) {
        const int fc = HEATWORK_CHART_POINTS[i].cone_index;
        if (fc < lo || fc > hi || HEATWORK_CHART_POINTS[i].rate_c_hr != 60.0f) continue;
        const witness_seg_t sg[1] = {{HEATWORK_CHART_POINTS[i].temp_c, 60.0f, 0.0f}};
        witness_cone_set_t cs;
        const bool ok = witness_select_cone_set(sg, 1, &cs);
        checked++;
        if (!ok || cs.firing != fc || cs.guide != witness_neighbour_cone(fc, -1) || cs.guard != witness_neighbour_cone(fc, 1)) {
            miss++;
            printf("   cone-set miss: chart cone %s -> firing %d\n", cone_table_get(fc)->cone_label, ok ? cs.firing : -1);
        }
    }
    TEST_CHECK(checked > 10, "cone-set chart points checked");
    TEST_CHECK(miss == 0, "0 min hold: firing cone is the chart-closest cone at the peak rate");

    // A long hold picks a hotter cone; the chart cone for the peak temperature stays the same.
    const float t6 = chart_temp(c6, 60.0f);
    const witness_seg_t lng[2] = {{t6, 60.0f, 120.0f}, {t6 - 100.0f, 0.0f, 0.0f}};
    witness_cone_set_t cs;
    TEST_CHECK(witness_select_cone_set(lng, 1, &cs) && cs.firing > c6, "120 min hold at the cone 6 chart temperature picks a hotter cone");
    TEST_CHECK(witness_select_cone_set(lng, 2, &cs) && cs.firing > c6, "a free cool after the peak does not change it");
    const witness_seg_t two[2] = {{900.0f, 60.0f, 30.0f}, {t6, 60.0f, 0.0f}};
    TEST_CHECK(witness_select_cone_set(two, 2, &cs) && cs.firing == c6 && cs.guide == widx("5") && cs.guard == widx("7"),
               "cone 6: guide 5 (5HALF skipped), guard 7");

    // Out of range is ineligible and clears the indices.
    const witness_seg_t low[1] = {{500.0f, 60.0f, 0.0f}}, high[1] = {{1390.0f, 60.0f, 0.0f}};
    TEST_CHECK(!witness_select_cone_set(low, 1, &cs) && cs.firing == -1, "peak far below cone 018: ineligible");
    TEST_CHECK(!witness_select_cone_set(high, 1, &cs) && cs.guard == -1, "peak above cone 13: ineligible");
    TEST_CHECK(!witness_select_cone_set(low, 0, &cs) && !witness_select_cone_set(NULL, 1, &cs), "empty schedule: ineligible");

    // Guard is always the next-hotter cone, also for firing cones 1 and 2 (owner 2026-12-13).
    TEST_CHECK(witness_neighbour_cone(widx("1"), 1) == widx("2") && witness_neighbour_cone(widx("2"), 1) == widx("3") &&
                   witness_neighbour_cone(widx("1"), -1) == widx("01"),
               "neighbours of cones 1 and 2");
    TEST_CHECK(witness_neighbour_cone(widx("05"), 1) == widx("04") && witness_neighbour_cone(0, -1) == -1 &&
                   witness_neighbour_cone(cone_table_count() - 1, 1) == -1 && witness_neighbour_cone(3, 0) == -1,
               "half cones skipped, ends -1");

    // |ln F| ties go to the cooler cone; non-positive F skipped.
    const double tie1[3] = {0.5, 2.0, 4.0}, tie2[2] = {2.0, 0.5}, near1[2] = {0.5, 0.9}, none[2] = {0.0, -1.0};
    TEST_CHECK(witness_pick_closest(tie1, 3) == 0 && witness_pick_closest(tie2, 2) == 0 && witness_pick_closest(near1, 2) == 1 &&
                   witness_pick_closest(none, 2) == -1,
               "pick closest to F = 1 by |ln F|, tie to the cooler cone");
    const double tie3[3] = {0.5, 2.0, 1.0}, tie4[2] = {0.5, 2.0};
    TEST_CHECK(witness_pick_closest(tie3, 3) == 2 && witness_pick_closest(tie4, 2) == 0, "tie pick");
    printf("   cone set: %d chart points checked\n", checked);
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
    TEST_CHECK(o.action == WITNESS_ACT_NONE && o.dt_new == 5.0, "d0 inside the interval: no change, offset in use stays d0");
    witness_infer(f3, gdu, 0.4, 0.4, &o);
    TEST_CHECK(o.action == WITNESS_ACT_LENGTHEN && fabs(o.dt_new - 6.0) < 1e-6, "interval wholly above d0: lengthen, midpoint");
    witness_infer(f3, gdu, 20.0, 20.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_SHORTEN && fabs(o.dt_new - 11.5) < 1e-6, "interval wholly below d0: shorten, upper end");
    witness_infer(f3, gdu, 11.5 + 1e-3, 0.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_SHORTEN, "just above the interval shortens");
    witness_infer(f3, gdu, 0.5 - 1e-3, 0.0, &o);
    TEST_CHECK(o.action == WITNESS_ACT_LENGTHEN, "just below the interval lengthens");

    // Learning target against L_z0: inside gives L_z0, otherwise the midpoint.
    witness_infer(f3, gdu, 20.0, 5.0, &o);
    TEST_CHECK(fabs(o.learn_target - 5.0) < 1e-12, "learning target: L_z0 inside the interval");
    witness_infer(f3, gdu, 5.0, -8.0, &o);
    TEST_CHECK(fabs(o.learn_target - 6.0) < 1e-6, "learning target: midpoint of a two-sided interval outside L_z0");

    // Intervals 3 C apart meet, 3.5 C apart are a contradiction.
    f3[2] = fit_at(c7, 1500.0, 12.9, 0.5);
    witness_infer(f3, gdu, 5.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_OK && o.dt_lo <= o.dt_hi, "intervals just under 3 C apart meet");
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
    TEST_CHECK(o.status == WITNESS_INF_IMPLAUSIBLE && fabs(o.dt_new - 57.5) < 1e-6, "|dT| > 50 C: implausible");
    f3[0] = fit_at(c5, 1500.0, -55.0, 1.0);
    f3[2] = fit_at(c7, 1500.0, -60.0, 0.5);
    witness_infer(f3, gdu, 0.0, 0.0, &o);
    TEST_CHECK(o.status == WITNESS_INF_IMPLAUSIBLE && fabs(o.dt_new + 53.5) < 1e-6, "|dT| > 50 C the other way: implausible");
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
        TEST_CHECK_NEAR(o.dt_lo, 8.5, 0.4, "lengthening pin: interval low end 8.5 C");
        TEST_CHECK_NEAR(o.dt_hi, 20.1, 0.4, "lengthening pin: interval high end 20.1 C");
        TEST_CHECK_NEAR(o.dt_new, 14.3, 0.3, "lengthening pin: dT 14.3 C");
        witness_fc_in_t in = {.seg = ramp, .n = 1, .start_c = 20.0f, .peak_idx = 0};
        const double r_need = witness_down_in(c6, 0.0, 0.0, o.dt_new, &in);
        TEST_CHECK_NEAR(r_need, 17.5, 0.5, "lengthening pin: r_need 17.5 min");
        TEST_CHECK(ceil(r_need) == 18.0, "lengthening pin: 10 min hold -> dwell_min 18");
        TEST_CHECK_NEAR(witness_down_in(c7, 0.0, 0.0, o.dt_new, &in), 54.5, 1.0, "lengthening pin: guard cap at the set's dT 54.5 min");
        TEST_CHECK_NEAR(witness_down_in(c7, 0.0, 0.0, 0.0, &in), 20.0, 0.5, "lengthening pin: the same guard at the bare TC 20.0 min");
        in.peak_hold_min = 10.0f;
        TEST_CHECK(witness_forecast_f(c6, 0.0, 0.0, o.dt_new, &in) < 1.0, "lengthening pin: 10 min is not enough");
        in.peak_hold_min = 18.0f;
        TEST_CHECK(witness_forecast_f(c6, 0.0, 0.0, o.dt_new, &in) >= 1.0, "lengthening pin: 18 min is");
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
        TEST_CHECK(o.dt_new == o.dt_hi, "shortening pin: dT is the upper end");
        witness_fc_in_t in = {.seg = ramp, .n = 1, .start_c = 20.0f, .peak_idx = 0, .peak_hold_min = 30.0f};
        const double r_need = witness_down_in(c6, 0.0, 0.0, o.dt_new, &in);
        TEST_CHECK_NEAR(r_need, 1.54, 0.2, "shortening pin: r_need 1.54 min of the 30 min hold");
        TEST_CHECK(r_need < 30.0, "shortening pin: well under the scheduled hold");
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
    test_forecast();
    test_cone_set();
    test_inference();
}
