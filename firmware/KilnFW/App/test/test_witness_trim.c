// WP2c tests (docs/WITNESS_CONE_PLAN.md sec 9.1, trim solve and diff-check trim items).
//
// Pins are derived independently of witness_trim.c: the model rate at 1222 C is measured by 1 s re-integration
// of heatwork_accumulate (linear in the hold), and a trim t changes it by the Arrhenius ratio
// exp((E/R)*(1/Tk - 1/(Tk+t))) (Tk = 1495.15 K, E from HEATWORK_KINETICS). A scenario "needing X C of trim" is built
// by choosing the starting F so that  F0 + ratio(X) * k * 600 s = 1  (cone 6, 10 min hold at 1222 C); the smallest
// 0.5 C grid trim at or above X is then the expected answer. Nothing below calls an internal of the solver to
// derive an expectation.
#include "test_common.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/witness_trim.h"
#include "../drivers/control/witness_record.h"
#include "../drivers/hw/MAX31856.h"
#include "../drivers/http/profiles_http_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(WITNESS_TRIM_ZONES >= MAX31856_CHANNEL_COUNT, "trim zones cover the hardware channels");

#define T_PEAK 1222.0f
#define T_K (1222.0 + 273.15)

static int widx_t(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++)
        if (strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    return -1;
}

// Model F gained by cone c in 600 s at 1222 C (1 s re-integration).
static double k600(int c)
{
    heatwork_state_t s;
    heatwork_reset(&s);
    for (int i = 0; i < 600; i++) heatwork_accumulate(&s, T_PEAK, true, 1.0f, true);
    return s.f[c];
}

static double arr_ratio(int c, double trim)
{
    return exp((HEATWORK_KINETICS[c].e_j_mol / HEATWORK_R_J_MOL_K) * (1.0 / T_K - 1.0 / (T_K + trim)));
}

// Starting F so that the cone needs exactly `need_c` C of total trim to reach F = 1 within the 10 min hold.
// Guard limit of the set 6 / 7 at 60 C/hr (decision 44): cone 7's F when cone 6 first reaches 1 on a 60 C/hr ramp
// from 20 C (1 s re-integration, independent of witness_cone.c) + 0.10 = 0.633.
static double ref_guard_limit_67(void)
{
    heatwork_state_t r;
    heatwork_reset(&r);
    const int a = widx_t("6"), b = widx_t("7");
    for (long k = 0; k < 4000000L; k++) {
        if (r.f[a] >= 1.0) return r.f[b] + 0.10;
        heatwork_accumulate(&r, (float)(20.0 + (double)k * (60.0 / 3600.0)), true, 1.0f, true);
    }
    return -1.0;
}
#define G_LIM (ref_guard_limit_67())
static double g_hold_min = 10.0; // peak hold of the fixtures (a shorter one keeps F0 positive for large trims)
static double f0_needing(int c, double need_c) { return 1.0 - arr_ratio(c, need_c) * k600(c) * g_hold_min / 10.0; }

typedef struct {
    int c6, c7;
    witness_seg_t seg[1];
    witness_fc_in_t fc[WITNESS_TRIM_ZONES];
    witness_zone_in_t z[WITNESS_TRIM_ZONES];
    witness_trim_zone_t tz[WITNESS_TRIM_ZONES];
    witness_trim_in_t in;
    witness_trim_out_t out;
} fx_t;

static void fx_init(fx_t *x, int n, double f0_fire)
{
    memset(x, 0, sizeof(*x));
    x->c6 = widx_t("6");
    x->c7 = widx_t("7");
    x->seg[0] = (witness_seg_t){T_PEAK, 60.0f, (float)g_hold_min};
    for (int i = 0; i < n; i++) {
        x->fc[i] = (witness_fc_in_t){.seg = x->seg, .n = 1, .start_c = T_PEAK, .peak_idx = 0, .dwelling_peak = true, .peak_hold_min = (float)g_hold_min};
        x->z[i].zone = i;
        x->z[i].has_set = true;
        x->z[i].observed = true;
        x->z[i].relay_driving = true;
        x->z[i].zone_ok = true;
        x->z[i].f_fire = f0_fire;
        x->z[i].s_fire = 1.0;
        x->z[i].f_guard = 0.0; // roomy: at the 0.633 limit a guard at 0 has room for 28 min of hold (was 0.2 at the old limit 1)
        x->z[i].s_guard = 1.0;
        x->z[i].fc = &x->fc[i];
        x->tz[i] = (witness_trim_zone_t){.eligible = true, .heating = true, .duty = 0.5f, .ff_k_dc = 0.0f,
                                         .max_temp_c = 1300.0f, .target_c = T_PEAK, .mean_c = T_PEAK};
        for (int j = 0; j < WITNESS_TRIM_ZONES; j++) x->in.coupling[i][j] = NAN;
    }
    x->in.solve = (witness_solve_in_t){.zones = x->z, .n_zones = n, .fire_cone = x->c6, .guard_cone = x->c7,
                                       .dwell_min_old = (int)g_hold_min, .seg_idx = 0, .witness_seg = 0, .dwelling = true,
                                       .segment_elapsed_s = 0.0f, .headroom_min = 120};
    x->in.trim_zone = x->tz;
}

static void fx_trim_now(fx_t *x, int i, float t)
{
    x->tz[i].trim_now_c = t;
    x->tz[i].trim_applied_c = t;
    x->fc[i].trim_now_c = t;
    x->fc[i].trim_final_c = t;
    x->fc[i].start_c = T_PEAK + t; // the zone is already at the trimmed setpoint
}

static void solve(fx_t *x) { witness_trim_solve(&x->in, &x->out); }

static void test_check_bounds(void)
{
    witness_trim_zone_t z = {.eligible = true, .heating = true, .duty = 0.5f, .max_temp_c = 1300.0f, .target_c = T_PEAK};
    // step 10 C per correction, resolution 0.5 C
    TEST_CHECK(witness_trim_check(&z, 10.0) == WITNESS_TRIM_OK, "trim: +10 C in one step allowed");
    TEST_CHECK(witness_trim_check(&z, 10.5) == WITNESS_TRIM_STEP, "trim: +10.5 C in one step refused");
    TEST_CHECK(witness_trim_check(&z, 15.0) == WITNESS_TRIM_STEP, "trim: +15 C in one step refused");
    TEST_CHECK(witness_trim_check(&z, -10.0) == WITNESS_TRIM_OK, "trim: -10 C in one step allowed");
    TEST_CHECK(witness_trim_check(&z, -10.5) == WITNESS_TRIM_STEP, "trim: -10.5 C in one step refused");
    TEST_CHECK(witness_trim_check(&z, 0.25) == WITNESS_TRIM_NOT_RES, "trim: 0.25 C off the 0.5 C grid refused");
    TEST_CHECK(witness_trim_check(&z, 0.5) == WITNESS_TRIM_OK, "trim: 0.5 C allowed");
    // |trim| <= 25 C
    z.trim_now_c = 20.0f;
    TEST_CHECK(witness_trim_check(&z, 25.0) == WITNESS_TRIM_OK, "trim: 25 C allowed");
    TEST_CHECK(witness_trim_check(&z, 25.5) == WITNESS_TRIM_MAX, "trim: 25.5 C refused");
    z.trim_now_c = -20.0f;
    TEST_CHECK(witness_trim_check(&z, -25.0) == WITNESS_TRIM_OK, "trim: -25 C allowed");
    TEST_CHECK(witness_trim_check(&z, -25.5) == WITNESS_TRIM_MAX, "trim: -25.5 C refused");
    z.trim_now_c = 0.0f;
    // ceiling less 10 C: target 1222, max 1240 -> trim <= 8
    z.max_temp_c = 1240.0f;
    TEST_CHECK(witness_trim_check(&z, 8.0) == WITNESS_TRIM_OK, "trim: exactly ceiling less 10 C allowed");
    TEST_CHECK(witness_trim_check(&z, 8.5) == WITNESS_TRIM_CEILING, "trim: 0.5 C above ceiling less 10 C refused");
    TEST_CHECK(witness_trim_check(&z, -10.0) == WITNESS_TRIM_OK, "trim: a negative trim is not bound by the ceiling");
    z.max_temp_c = 1300.0f;
    // duty 0.85
    z.duty = 0.849f;
    TEST_CHECK(witness_trim_check(&z, 2.0) == WITNESS_TRIM_OK, "trim: duty 0.849 allows a positive trim");
    z.duty = 0.85f;
    TEST_CHECK(witness_trim_check(&z, 2.0) == WITNESS_TRIM_FULL_POWER, "trim: duty 0.85 refuses a positive trim");
    z.duty = 0.95f;
    TEST_CHECK(witness_trim_check(&z, 2.0) == WITNESS_TRIM_FULL_POWER, "trim: duty 0.95 refuses a positive trim");
    TEST_CHECK(witness_trim_check(&z, -2.0) == WITNESS_TRIM_OK, "trim: full power still allows a negative trim");
    z.duty = NAN;
    TEST_CHECK(witness_trim_check(&z, 2.0) == WITNESS_TRIM_FULL_POWER, "trim: unknown duty refuses a positive trim (fail closed)");
    TEST_CHECK(witness_trim_check(&z, -2.0) == WITNESS_TRIM_OK, "trim: unknown duty still allows a negative trim");
    z.duty = 0.5f;
    // model duty: duty + trim/ff_k_dc <= 0.95: 0.5 + 18/40 = 0.95
    z.ff_k_dc = 40.0f;
    z.trim_now_c = 10.0f;
    TEST_CHECK(witness_trim_check(&z, 18.0) == WITNESS_TRIM_OK, "trim: model duty exactly 0.95 allowed");
    TEST_CHECK(witness_trim_check(&z, 18.5) == WITNESS_TRIM_MODEL_DUTY, "trim: model duty 0.9625 refused");
    z.ff_k_dc = 0.0f;
    TEST_CHECK(witness_trim_check(&z, 18.5) == WITNESS_TRIM_OK, "trim: ff_k_dc 0 disables the model-duty limit");
    z.trim_now_c = 0.0f;
    // finish-short latch: no raise; a reduction passes
    z.finish_short = true;
    TEST_CHECK(witness_trim_check(&z, 2.0) == WITNESS_TRIM_FINISH_SHORT, "trim: finish-short latch refuses a positive trim");
    z.trim_now_c = 5.0f;
    TEST_CHECK(witness_trim_check(&z, 3.0) == WITNESS_TRIM_OK, "trim: finish-short latch allows reducing a trim");
    TEST_CHECK(witness_trim_check(&z, 5.5) == WITNESS_TRIM_FINISH_SHORT, "trim: finish-short latch refuses raising a trim");
    z.finish_short = false;
    z.duty = 0.9f;
    TEST_CHECK(witness_trim_check(&z, 3.0) == WITNESS_TRIM_OK, "trim: full power allows reducing a positive trim");
    z.duty = 0.5f;
    z.trim_now_c = 0.0f;
    // raising a NEGATIVE trim is a raise too (M2)
    z.trim_now_c = -5.0f;
    z.duty = 0.85f;
    TEST_CHECK(witness_trim_check(&z, -3.0) == WITNESS_TRIM_FULL_POWER, "trim: raising a negative trim at duty 0.85 refused");
    TEST_CHECK(witness_trim_check(&z, -7.0) == WITNESS_TRIM_OK, "trim: lowering a negative trim at duty 0.85 allowed");
    z.duty = 0.5f;
    z.finish_short = true;
    TEST_CHECK(witness_trim_check(&z, -3.0) == WITNESS_TRIM_FINISH_SHORT, "trim: raising a negative trim under the finish-short latch refused");
    z.finish_short = false;
    z.ff_k_dc = 10.0f;
    z.trim_now_c = -8.0f; // the increase is 6 C: 0.5 + 6/10 = 1.1
    TEST_CHECK(witness_trim_check(&z, -2.0) == WITNESS_TRIM_MODEL_DUTY, "trim: model duty counts the actual increase of a negative trim");
    TEST_CHECK(witness_trim_check(&z, -4.0) == WITNESS_TRIM_OK, "trim: model duty 0.5 + 4/10 = 0.9 allowed");
    z.ff_k_dc = 0.0f;
    z.duty = -0.1f;
    TEST_CHECK(witness_trim_check(&z, -4.0) == WITNESS_TRIM_FULL_POWER, "trim: a negative duty refuses a raise");
    z.duty = 0.5f;
    z.trim_now_c = 0.0f;
    // eligibility
    z.eligible = false;
    TEST_CHECK(witness_trim_check(&z, 1.0) == WITNESS_TRIM_NOT_ELIGIBLE, "trim: a monitor-only/ineligible zone takes no trim");
    TEST_CHECK(witness_trim_check(&z, 0.0) == WITNESS_TRIM_OK, "trim: an unchanged zero trim passes on an ineligible zone");
    z.eligible = true;
    // non-finite fails closed
    TEST_CHECK(witness_trim_check(&z, NAN) == WITNESS_TRIM_BAD_INPUT && witness_trim_check(&z, INFINITY) == WITNESS_TRIM_BAD_INPUT &&
                   witness_trim_check(NULL, 1.0) == WITNESS_TRIM_BAD_INPUT,
               "trim: NaN/Inf/NULL fail closed");
    z.max_temp_c = NAN;
    TEST_CHECK(witness_trim_check(&z, 1.0) == WITNESS_TRIM_BAD_INPUT, "trim: NaN ceiling fails closed");
    z.max_temp_c = 1300.0f;
    z.target_c = NAN;
    TEST_CHECK(witness_trim_check(&z, 1.0) == WITNESS_TRIM_BAD_INPUT, "trim: NaN target fails closed");

    // range: each bound
    witness_trim_zone_t r = {.eligible = true, .duty = 0.5f, .max_temp_c = 1240.0f, .target_c = T_PEAK};
    double lo, hi;
    witness_trim_range(&r, &lo, &hi);
    TEST_CHECK(lo == -10.0 && hi == 8.0, "range: step -10, ceiling 8");
    r.max_temp_c = 1300.0f;
    r.trim_now_c = 20.0f;
    witness_trim_range(&r, &lo, &hi);
    TEST_CHECK(lo == 10.0 && hi == 25.0, "range: 20 -> [10, 25]");
    r.duty = 0.85f;
    witness_trim_range(&r, &lo, &hi);
    TEST_CHECK(hi == 20.0, "range: full power allows no raise");
    r.trim_now_c = NAN;
    witness_trim_range(&r, &lo, &hi);
    TEST_CHECK(lo == 0.0 && hi == 0.0, "range: bad input gives nothing");
}

static void test_gain_spread(void)
{
    TEST_CHECK_NEAR(witness_trim_coupling_gain(0.3, 0.5), 0.6, 1e-12, "gain: coupling/ff_k_dc");
    TEST_CHECK(witness_trim_coupling_gain(2.0, 1.0) == 1.0, "gain: clamped to 1");
    TEST_CHECK(witness_trim_coupling_gain(-1.0, 1.0) == 0.5, "gain: a negative coupling is unidentified (0.5)");
    TEST_CHECK(witness_trim_coupling_gain(0.0, 1.0) == 0.5, "gain: coupling 0 means not measured (0.5)");
    TEST_CHECK_NEAR(witness_trim_coupling_gain(1e-3, 1.0), 1e-3, 1e-12, "gain: a small identified coupling stays small");
    TEST_CHECK(witness_trim_coupling_gain(NAN, 1.0) == 0.5 && witness_trim_coupling_gain(0.3, 0.0) == 0.5 &&
                   witness_trim_coupling_gain(0.3, NAN) == 0.5,
               "gain: unidentified is 0.5");
    witness_trim_zone_t z[3];
    memset(z, 0, sizeof(z));
    const float means[3] = {1200.0f, 1210.0f, 1220.0f};
    for (int i = 0; i < 3; i++) { z[i].heating = true; z[i].mean_c = means[i]; }
    double t[3] = {5.0, 0.0, -5.0}; // 1205, 1210, 1215: spread 10
    TEST_CHECK_NEAR(witness_trim_spread(z, t, 3), 10.0, 1e-9, "spread: max - min of mean + dtrim");
    TEST_CHECK(witness_trim_spread_ok(z, t, 3, 15.0), "spread: exactly cross_zone_max_delta_c - 5 allowed");
    TEST_CHECK(!witness_trim_spread_ok(z, t, 3, 14.5), "spread: 0.5 C over refused");
    TEST_CHECK(witness_trim_spread_ok(z, t, 3, 0.0), "spread: cross_zone_max_delta_c 0 is off");
    z[2].trim_applied_c = -5.0f; // dtrim = new - applied: 1220 + 0
    t[2] = -5.0;
    TEST_CHECK_NEAR(witness_trim_spread(z, t, 3), 15.0, 1e-9, "spread: dtrim is against trim_applied");
    z[2].heating = false;
    TEST_CHECK_NEAR(witness_trim_spread(z, t, 3), 5.0, 1e-9, "spread: a non-heating zone is excluded");
    t[0] = NAN;
    TEST_CHECK(!witness_trim_spread_ok(z, t, 3, 50.0) && isnan(witness_trim_spread(z, t, 3)), "spread: non-finite fails closed");
}

static void test_solve_pins(void)
{
    fx_t x;
    const int c6 = widx_t("6");
    const int c7 = widx_t("7");
    printf("  trim pin: k600(6)=%.5f k600(7)=%.5f ratio6(6.25)=%.4f\n", k600(c6), k600(c7), arr_ratio(c6, 6.25));

    // Smallest trim: needs 6.25 C -> 6.5 on the 0.5 grid; the hold plan lengthens; the trim plan leaves the hold.
    fx_init(&x, 1, f0_needing(c6, 6.25));
    solve(&x);
    TEST_CHECK(x.out.ok, "pin: solve ok");
    TEST_CHECK(x.out.trim.valid && x.out.trim.trims_changed && x.out.trim.new_trim_c[0] == 6.5, "pin: smallest trim for a set needing 6.25 C is 6.5");
    TEST_CHECK(!x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 10, "pin: the Trim plan leaves the hold unchanged");
    TEST_CHECK(x.out.hold.valid && x.out.hold.hold.changed && x.out.hold.hold.action == WITNESS_ACT_LENGTHEN &&
                   x.out.hold.new_trim_c[0] == 0.0,
               "pin: the Hold plan lengthens and trims nothing");
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD, "pin: one driving set (spread 0) recommends Hold");
    fx_init(&x, 1, f0_needing(c6, 6.75));
    solve(&x);
    TEST_CHECK(x.out.trim.new_trim_c[0] == 7.0, "pin: needing 6.75 C -> 7.0");
    fx_init(&x, 1, f0_needing(c6, 0.25));
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 0.5, "pin: needing 0.25 C -> 0.5");

    // Bounds at the solve level. Needing 18.25 C: more than the 10 C step, so Trim alone fails; Trim + hold takes 10.
    fx_init(&x, 1, f0_needing(c6, 18.25));
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "step: a set needing 18.25 C has no Trim plan (10 C per correction)");
    TEST_CHECK(x.out.trim_hold.valid && x.out.trim_hold.new_trim_c[0] == 10.0 && x.out.trim_hold.hold.changed, "step: Trim + hold takes 10 C and lengthens");
    // 25 C limit: trim_now 20, needing 24.75 -> 25 valid; 25.25 -> none.
    g_hold_min = 3.0;
    fx_init(&x, 1, f0_needing(c6, 24.75));
    fx_trim_now(&x, 0, 20.0f);
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 25.0, "25 C limit: 20 -> 25 reaches a set needing 24.75 C");
    fx_init(&x, 1, f0_needing(c6, 25.25));
    fx_trim_now(&x, 0, 20.0f);
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "25 C limit: a set needing 25.25 C has no Trim plan");
    g_hold_min = 10.0;
    // ceiling less 10 C: need 6.25 -> trim 6.5 needs max_temp >= 1238.5
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].max_temp_c = 1238.5f;
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5, "ceiling: 6.5 C at exactly ceiling less 10 C");
    x.tz[0].max_temp_c = 1238.0f;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "ceiling: 0.5 C lower ceiling removes the Trim plan");
    TEST_CHECK(x.out.hold.valid, "ceiling: the Hold plan remains");
    // duty 0.85
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].duty = 0.849f;
    solve(&x);
    TEST_CHECK(x.out.trim.valid, "duty: 0.849 allows the Trim plan");
    x.tz[0].duty = 0.85f;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid && !x.out.trim_hold.valid && x.out.recommended == WITNESS_PLAN_HOLD, "duty: 0.85 leaves Hold only");
    // model duty: ff_k_dc 20: 0.5 + 6.5/20 = 0.825 ok; duty 0.7: 1.025 refused
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].ff_k_dc = 20.0f;
    solve(&x);
    TEST_CHECK(x.out.trim.valid, "model duty: 0.825 allowed");
    x.tz[0].duty = 0.7f;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "model duty: 1.025 refused");
    // finish-short and ineligible zones
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].finish_short = true;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid && x.out.recommended == WITNESS_PLAN_HOLD, "finish-short latch: no positive trim, Hold");
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].eligible = false;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid && x.out.recommended == WITNESS_PLAN_HOLD, "ineligible zone: no trim, Hold");

    // Two zones: zone 0 behind (needs 6.25 C), zone 1 ahead (already down). Unidentified coupling gain 0.5, so
    // zone 0's +6.5 C lifts zone 1 by 3.25 C. Zone 1's guard cone sits just under 1 without the lift and over it
    // with: its trim goes negative until e* = 2.05 C of total effect: v < 2.05 - 3.25 = -1.2 -> -1.5.
    fx_init(&x, 2, f0_needing(c6, 6.25));
    x.z[1].f_fire = 1.2;
    x.z[1].f_guard = G_LIM - arr_ratio(c7, 2.05) * k600(c7);
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == -1.5,
               "coupling: the neighbour rise 0.5*6.5 puts the guard cone over; its zone trims -1.5 C");
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_TRIM, "recommend: Trim when another set is already down");
    // coupling identified as 2.0/10 -> gain 0.2 -> rise 1.3 < 2.05: no negative trim needed
    x.in.coupling[1][0] = 2.0f;
    x.tz[0].ff_k_dc = 10.0f;
    x.tz[0].duty = 0.0f;
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == 0.0,
               "coupling: gain 0.2 (rise 1.3 C) needs no negative trim");
    x.tz[0].ff_k_dc = 0.0f;
    x.tz[0].duty = 0.5f;
    x.in.coupling[1][0] = NAN;
    // cross-zone spread: +6.5 and -1.5 -> 8 C apart; allowed while cross_zone_max_delta_c - 5 >= 8
    x.in.cross_zone_max_delta_c = 13.0f;
    solve(&x);
    TEST_CHECK(x.out.trim.valid, "spread: 8 C apart is inside cross_zone_max_delta_c 13 - 5");
    x.in.cross_zone_max_delta_c = 12.5f;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "spread: 8 C apart is outside cross_zone_max_delta_c 12.5 - 5");

    // Trim-before-shorten: the set is ahead (needs 2.25 C total, trim 5 applied). Shortening is held and the trim
    // reduces to 2.5 (needs >= 2.25); with trim 0 the hold shortens to the half-of-remaining rule.
    fx_init(&x, 1, f0_needing(c6, 2.25));
    fx_trim_now(&x, 0, 5.0f);
    solve(&x);
    TEST_CHECK(x.out.shorten_trim_first, "shorten: a set ahead beside a positive trim holds the shortening");
    TEST_CHECK(!x.out.hold.hold.changed && x.out.hold.hold.note == WITNESS_NOTE_TRIM_FIRST, "shorten: the Hold plan notes trim first and does not change");
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 2.5, "shorten: the trim reduces from 5 to the 2.5 C still needed");
    fx_init(&x, 1, f0_needing(c6, -1.25)); // fires with margin even at -1.25 C: the reduction stops at 0, not below
    fx_trim_now(&x, 0, 5.0f);
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 0.0, "shorten: a reduction stops at 0 C");
    fx_init(&x, 1, f0_needing(c6, 3.0));
    fx_trim_now(&x, 0, 20.0f);
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 10.0, "shorten: a reduction is at most 10 C (20 -> 10)");
    fx_init(&x, 1, 1.0 - 0.2 * k600(c6)); // needs 2 min of the 10 min hold, no trim: ahead
    solve(&x);
    TEST_CHECK(!x.out.shorten_trim_first && x.out.hold.hold.changed && x.out.hold.hold.action == WITNESS_ACT_SHORTEN &&
                   x.out.hold.hold.new_dwell_min == 5,
               "shorten: no trim, the hold shortens to half of 10 min");
    fx_init(&x, 1, f0_needing(c6, 3.25));
    fx_trim_now(&x, 0, 3.5f); // 0.25 C of slack: 3.0 is not enough, so the reduction cannot go lower
    solve(&x);
    TEST_CHECK(x.out.shorten_trim_first && !x.out.trim.valid, "shorten: a trim still needed is kept (no reduction plan)");

    // Recommendation: spread of the driving sets' offsets.
    fx_init(&x, 2, f0_needing(c6, 6.25));
    x.z[0].f_guard = x.z[1].f_guard = 0.0; // a roomy guard: the neighbour rise of two +10 C trims must not bind
    x.z[1].dt_in_use = 6.0;
    solve(&x);
    TEST_CHECK_NEAR(x.out.dt_spread_c, 6.0, 1e-12, "recommend: dT spread 6 C");
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_TRIM_HOLD && x.out.trim_hold.valid && x.out.trim_hold.new_trim_c[0] == 10.0,
               "recommend: spread 6 C >= 5 C, no other zone down: Trim + hold");
    x.z[1].dt_in_use = 4.0;
    solve(&x);
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD, "recommend: spread 4 C < 5 C: Hold");
    x.z[1].dt_in_use = 5.0;
    solve(&x);
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_TRIM_HOLD, "recommend: spread exactly 5 C: Trim + hold");
    x.z[1].dt_in_use = 6.0;
    x.tz[0].eligible = x.tz[1].eligible = false;
    solve(&x);
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD, "recommend: no trim allowed: Hold");

    // An unobserved set neither drives nor takes a trim.
    fx_init(&x, 2, f0_needing(c6, 6.25));
    x.z[1].f_fire = f0_needing(c6, 15.0); // far behind, but never observed
    x.z[1].observed = false;
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[1] == 0.0, "drive: an unobserved set neither drives nor takes a trim");

    // ---- fix round: guard cap on Trim + hold and Hold, existing trims, gaps ----
    {
        // cap_min: the guard cone reaches 1 after cap_min min of hold at an effective trim of e C.
#define FG_CAP(cap_min, e) (G_LIM - arr_ratio(c7, (e)) * k600(c7) * (cap_min) / 10.0)
        // H2: zone 1 (guard only through its set, not relay-driving, ineligible) can take 2.05 C of rise, not 5.
        fx_init(&x, 2, f0_needing(c6, 6.25));
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = FG_CAP(10.0, 2.05);
        x.z[1].relay_driving = false;
        x.tz[1].eligible = false;
        solve(&x);
        TEST_CHECK(!x.out.trim_hold.valid && !x.out.trim.valid && x.out.recommended != WITNESS_PLAN_TRIM_HOLD && x.out.recommended != WITNESS_PLAN_TRIM,
                   "guard: a +10 C trim whose neighbour rise (5 C) puts zone 1's guard over is not valid, even inside the deadband");
        // H2 lengthening: zone 1 (relay-driving, no set) caps at 12.5 min with the rise (about 15 without it).
        fx_init(&x, 2, f0_needing(c6, 18.25));
        x.z[1].has_set = false;
        x.z[1].observed = false;
        x.z[1].f_guard = FG_CAP(12.5, 5.0);
        x.tz[1].eligible = false;
        solve(&x);
        TEST_CHECK(x.out.trim_hold.valid && !x.out.trim_hold.meets && x.out.trim_hold.hold.limited_by == WITNESS_LIM_GUARD_CAP,
                   "guard: the lengthening is cut to the neighbour-rise cap; the plan is valid (WP2e B1) but does not meet the set");
        TEST_CHECK_NEAR(x.out.trim_hold.hold.r, 12.5, 0.4, "guard: Trim + hold hold.r is the 12.5 min cap");
        // C5: the same cap with zone 1 sitting 30 C under its setpoint: the neighbour-rise cap still uses the planned setpoint.
        fx_init(&x, 2, f0_needing(c6, 18.25));
        x.z[1].has_set = false;
        x.z[1].observed = false;
        x.z[1].f_guard = FG_CAP(12.5, 5.0);
        x.tz[1].eligible = false;
        x.fc[1].start_c = T_PEAK - 30.0f;
        solve(&x);
        TEST_CHECK(x.out.trim_hold.valid && x.out.trim_hold.hold.limited_by == WITNESS_LIM_GUARD_CAP, "C5: stalled-looking guard zone: cut to the guard cap");
        TEST_CHECK_NEAR(x.out.trim_hold.hold.r, 12.5, 0.4, "C5: the neighbour-rise cap is computed at the planned setpoint (12.5 min), not the stalled one");
        // Lowering the zone that limits the hold: zone 1 caps at 12 min on its own; at -10 C (net -5 with the rise) it lasts 14.6.
        fx_init(&x, 2, f0_needing(c6, 18.25));
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = FG_CAP(12.0, 0.0);
        solve(&x);
        TEST_CHECK(x.out.trim_hold.valid && x.out.trim_hold.new_trim_c[0] == 10.0 && x.out.trim_hold.new_trim_c[1] == -10.0,
                   "trim+hold: the zone that limits the hold is lowered to its bound (-10) and the plan is valid");
        // Spread shrink: zone 0 +10 against zone 1 at 0 is 10 C apart; cross_zone_max_delta_c 10 allows 5.
        fx_init(&x, 2, f0_needing(c6, 18.25));
        x.z[1].f_fire = 1.2;
        x.in.cross_zone_max_delta_c = 10.0f;
        solve(&x);
        TEST_CHECK(x.out.trim_hold.valid && x.out.trim_hold.new_trim_c[0] == 5.0, "trim+hold: spread shrinks the +10 C trim to 5 C");
        // Not relay-driving: a negative trim is not an option even where the check would allow it.
        fx_init(&x, 2, f0_needing(c6, 6.25));
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = FG_CAP(10.0, 2.05);
        x.z[1].relay_driving = false;
        solve(&x);
        TEST_CHECK(!x.out.trim.valid, "trim: a guard-capped zone that is not relay-driving cannot be lowered");
        // Guard already over and not made worse (gain 1e-12): the plan stands; zone 1 stays at 0.
        fx_init(&x, 2, f0_needing(c6, 6.25));
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = 0.9; // F at 10 min is 0.9 + 0.224 > 1
        x.z[1].observed = false; // WP2e C7: an observed ahead set would now be lowered (own pin below); this zone only caps
        x.in.coupling[1][0] = 1e-9f;
        x.tz[0].ff_k_dc = 1000.0f;
        solve(&x);
        TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == 0.0,
                   "guard: a guard already at 1 and not made worse does not block the plan");
        // Decision 44: the baseline is the guard LIMIT (0.633), not F = 1. Guard F at the 10 min hold = 0.576 + 0.224 = 0.80:
        // over the limit, under 1, and not made worse: the plan stands (the old F >= 1 baseline test would refuse it).
        fx_init(&x, 2, f0_needing(c6, 6.25));
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = 0.80 - k600(c7);
        x.z[1].observed = false;
        x.in.coupling[1][0] = 1e-9f;
        x.tz[0].ff_k_dc = 1000.0f;
        solve(&x);
        TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == 0.0,
                   "guard: a guard already over the 0.633 limit (F 0.80, under 1) and not made worse does not block the plan");
        // Same guard made worse by a real neighbour rise (gain 1, +6.5 C: ratio 1.14 -> F 0.576 + 0.255 = 0.83 > 0.80): refused.
        x.in.coupling[1][0] = 1.0f;
        x.tz[0].ff_k_dc = 1.0f;
        x.tz[0].duty = 0.0f;
        solve(&x);
        TEST_CHECK(!x.out.trim.valid || x.out.trim.new_trim_c[1] < 0.0 || x.out.trim.new_trim_c[0] < 6.5,
                   "guard: a guard over the limit and made worse by the raise is not left alone");
        // The hold is capped by zone 1 (not behind, unobserved); the Trim plan lowers it: Trim is recommended.
        fx_init(&x, 2, f0_needing(c6, 8.25));
        x.z[1].observed = false;
        x.z[1].f_guard = FG_CAP(11.5, 0.0);
        solve(&x);
        TEST_CHECK(x.out.trim.valid && x.out.recommended == WITNESS_PLAN_TRIM, "recommend: a hold capped by a zone that is not behind recommends Trim");
        // H3: existing trims A +6.5 (needs 8.25 in all), B -1.5 (guard room 2.05). A -> 8.5 puts 4.25 on B: B -> -2.5.
        fx_init(&x, 2, f0_needing(c6, 8.25));
        fx_trim_now(&x, 0, 6.5f);
        fx_trim_now(&x, 1, -1.5f);
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = FG_CAP(10.0, 2.05);
        solve(&x);
        TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 8.5 && x.out.trim.new_trim_c[1] == -2.5,
                   "existing trims: the neighbour rise is g * the TOTAL trim (4.25 on B), so B goes to -2.5");
        // H3 Hold plan: A +12 in place lifts B by 6; B (guard at 14 min on its own) caps the lengthening at 11.0 min.
        fx_init(&x, 2, f0_needing(c6, 18.25));
        fx_trim_now(&x, 0, 12.0f);
        x.z[1].f_fire = 1.2;
        x.z[1].f_guard = FG_CAP(14.0, 0.0);
        solve(&x);
        TEST_CHECK(x.out.hold.hold.limited_by == WITNESS_LIM_GUARD_CAP && x.out.hold.valid && !x.out.hold.meets,
                   "existing trims: the Hold plan sees A's rise on B's guard (valid, capped, does not meet: a guard-cap cut is not a deadband shortfall)");
        TEST_CHECK_NEAR(x.out.hold.hold.r, 14.0 / arr_ratio(c7, 6.0), 0.4, "existing trims: Hold plan cap is 14 / ratio(6 C)");
        // M1: lowering the ahead zone 1 (trim 3, needs 2.25) for its guard (room 4 C: v + 3.25 < 4) would drop it to 0.5,
        // where it no longer reaches F = 1: the plan must not claim it meets every set.
        fx_init(&x, 2, f0_needing(c6, 6.25));
        fx_trim_now(&x, 1, 3.0f);
        x.z[1].f_fire = f0_needing(c6, 2.25);
        x.z[1].f_guard = FG_CAP(10.0, 4.0);
        solve(&x);
        TEST_CHECK(!x.out.trim.valid, "M1: a guard lowering that takes a driving set below F = 1 invalidates the Trim plan");
        // H-1 case A (Hold): +4 C in place on zone 0, which needs 13.3 min; zone 1 (relay only) sees 2 C of rise and its
        // guard cone reaches 1 at 13.6 min. The integer hold 14 would overrun it: cut to 13 (below r_need 13.3: invalid).
        fx_init(&x, 2, 1.0 - 1.33 * arr_ratio(c6, 4.0) * k600(c6));
        fx_trim_now(&x, 0, 4.0f);
        x.z[1].has_set = false;
        x.z[1].observed = false;
        x.z[1].f_guard = FG_CAP(13.6, 2.0);
        solve(&x);
        TEST_CHECK(x.out.hold.hold.new_dwell_min <= 13 && x.out.hold.valid && !x.out.hold.meets,
                   "H-1 A: the Hold plan is not left at 14 min past zone 1's 13.6 min guard cap (valid, not meeting)");
        TEST_CHECK(x.out.hold.hold.limited_by == WITNESS_LIM_GUARD_CAP && x.out.hold.hold.r <= x.out.hold.hold.r_need + 1e-9, "H-1 A: limited by the guard cap, r never raised");
        // H-1 case B (Trim + hold): +10 / -10; zone 1's guard (-10 + 5 rise = -5 C) reaches 1 at 13.6 min; hold 13.3 -> 14.
        fx_init(&x, 2, 1.0 - 1.33 * arr_ratio(c6, 10.0) * k600(c6));
        x.z[1].has_set = false;
        x.z[1].observed = false;
        x.z[1].f_guard = FG_CAP(13.6, -5.0);
        solve(&x);
        TEST_CHECK(x.out.trim_hold.hold.new_dwell_min <= 13 && x.out.trim_hold.valid && !x.out.trim_hold.meets,
                   "H-1 B: Trim + hold is cut to 13 min at the neighbour-rise guard cap (valid, not meeting)");
        // L-3: a stored trim above 25 C on a zone that is not driving: the plan is invalid, however good the rest is.
        fx_init(&x, 2, f0_needing(c6, 18.25));
        x.z[0].has_set = false;
        x.z[0].observed = false;
        x.z[0].relay_driving = false;
        fx_trim_now(&x, 0, 26.0f);
        x.z[1].f_fire = f0_needing(c6, 18.25);
        solve(&x);
        TEST_CHECK(!x.out.trim_hold.valid, "L-3: a stored trim of 26 C (above 25) invalidates Trim + hold");
        fx_init(&x, 2, f0_needing(c6, 18.25));
        x.z[0].has_set = false;
        x.z[0].observed = false;
        x.z[0].relay_driving = false;
        solve(&x);
        TEST_CHECK(x.out.trim_hold.valid, "L-3 control: the same scenario with a normal stored trim is valid");
        // L-2: non-finite zone state fails closed up front.
        fx_init(&x, 1, f0_needing(c6, 6.25));
        x.tz[0].trim_applied_c = NAN;
        solve(&x);
        TEST_CHECK(!x.out.ok && x.out.recommended == WITNESS_PLAN_NONE, "L-2: NaN trim_applied_c fails closed");
        fx_init(&x, 1, f0_needing(c6, 6.25));
        x.tz[0].mean_c = INFINITY;
        solve(&x);
        TEST_CHECK(!x.out.ok, "L-2: infinite mean_c fails closed");
        fx_init(&x, 1, f0_needing(c6, 6.25));
        x.tz[0].trim_now_c = NAN;
        solve(&x);
        TEST_CHECK(!x.out.ok, "L-2: NaN trim_now_c fails closed");
#undef FG_CAP
    }

    // Non-finite and bad inputs fail closed.
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.in.cross_zone_max_delta_c = NAN;
    solve(&x);
    TEST_CHECK(!x.out.ok && x.out.recommended == WITNESS_PLAN_NONE && !x.out.trim.valid, "fail closed: NaN cross_zone_max_delta_c");
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.z[0].f_fire = NAN;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid && x.out.recommended != WITNESS_PLAN_TRIM && x.out.recommended != WITNESS_PLAN_TRIM_HOLD,
               "fail closed: NaN firing F gives no trim plan");
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].duty = NAN;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid && x.out.recommended == WITNESS_PLAN_HOLD, "fail closed: NaN duty gives no positive trim");
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.tz[0].max_temp_c = NAN;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "fail closed: NaN ceiling");
    witness_trim_solve(NULL, &x.out);
    TEST_CHECK(!x.out.ok && x.out.recommended == WITNESS_PLAN_NONE, "fail closed: NULL input");
}

static void test_diff(void)
{
    witness_trim_zone_t tz[3];
    for (int i = 0; i < 3; i++)
        tz[i] = (witness_trim_zone_t){.eligible = true, .duty = 0.5f, .max_temp_c = 1300.0f, .target_c = T_PEAK};
    float o[3] = {0, 0, 0}, n[3] = {0, 0, 0};
    TEST_CHECK(witness_trim_diff_ok(tz, o, n, 3, 0xFF, 0xFF, 2, 0.0), "diff: no trims, no change");
    n[0] = 10.0f;
    TEST_CHECK(witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 0.0), "diff: +10 C on the peak segment allowed");
    n[0] = 10.5f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 0.0), "diff: +10.5 C step refused");
    n[0] = 15.0f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 0.0), "diff: +15 C step refused");
    n[0] = 10.0f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 1, 2, 0.0), "diff: trim_seg other than witness_seg refused");
    n[1] = -25.5f;
    o[1] = -20.0f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: -25.5 C refused");
    n[1] = -25.0f;
    TEST_CHECK(witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: -25 C allowed");
    n[1] = -20.0f;
    o[0] = 0.0f;
    n[0] = 0.25f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: off-grid trim refused");
    n[0] = 5.0f;
    tz[0].duty = 0.85f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: positive trim at duty 0.85 refused");
    tz[0].duty = 0.5f;
    tz[0].eligible = false;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: trim on an ineligible zone refused");
    tz[0].eligible = true;
    tz[0].max_temp_c = 1226.0f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: trim over ceiling less 10 C refused");
    tz[0].max_temp_c = 1300.0f;
    n[0] = NAN;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 2, 2, 2, 0.0), "diff: NaN trim refused");
    // cross-zone spread in the diff check (M3)
    for (int i = 0; i < 3; i++) { tz[i].heating = true; tz[i].mean_c = T_PEAK; }
    o[0] = o[1] = o[2] = 0.0f;
    n[0] = 10.0f; n[1] = n[2] = 0.0f;
    TEST_CHECK(witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 15.0), "diff: spread 10 C inside cross_zone_max_delta_c 15 - 5");
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 14.5), "diff: spread 10 C outside cross_zone_max_delta_c 14.5 - 5");
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, NAN), "diff: NaN cross_zone_max_delta_c fails closed");
    // M-1: a Hold-only change (no trim change) is not refused for a spread the trims already have
    tz[0].mean_c = 1200.0f; tz[1].mean_c = 1230.0f; tz[2].mean_c = 1215.0f;
    o[0] = o[1] = o[2] = 0.0f; n[0] = n[1] = n[2] = 0.0f;
    TEST_CHECK(witness_trim_diff_ok(tz, o, n, 3, 0xFF, 0xFF, 2, 20.0), "diff: unchanged trims pass a natural spread of 30 C over the 15 C bound");
    n[2] = 1.0f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 20.0), "diff: a trim change with that spread is refused");
    for (int i = 0; i < 3; i++) tz[i].heating = false;
    // unchanged trims: trim_seg must not move
    o[0] = o[1] = o[2] = 0.0f;
    n[0] = n[1] = n[2] = 0.0f;
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 2, 2, 0.0), "diff: trim_seg moves with no trim change: refused");
    TEST_CHECK(witness_trim_diff_ok(tz, o, n, 3, 0xFF, 0xFF, 2, 0.0), "diff: all-zero trims keep none");
    TEST_CHECK(!witness_trim_diff_ok(tz, o, n, 3, 0xFF, 1, 2, 0.0), "diff: all-zero trims on a non-peak seg refused");
    TEST_CHECK(!witness_trim_diff_ok(NULL, o, n, 3, 0xFF, 0xFF, 2, 0.0), "diff: NULL fails closed");

    // combined with the dwell check
    profile_t *w = calloc(1, sizeof(*w)), *c = calloc(1, sizeof(*c));
    TEST_CHECK(w && c, "diff: profile alloc");
    if (w && c) {
        w->segment_count = 1;
        w->zone_mask = 1;
        w->segments[0].seg_kind = PROFILE_SEG_KIND_ZONE_RAMP;
        w->segments[0].target_c = T_PEAK;
        w->segments[0].dwell_min = 10;
        *c = *w;
        o[0] = 0.0f;
        n[0] = 6.5f;
        TEST_CHECK(witness_candidate_diff_trims_ok(w, c, 0, 0.0, tz, o, n, 3, 0xFF, 0, 0.0), "diff: unchanged profile with a legal trim passes");
        n[0] = 15.0f;
        TEST_CHECK(!witness_candidate_diff_trims_ok(w, c, 0, 0.0, tz, o, n, 3, 0xFF, 0, 0.0), "diff: legal profile, illegal trim refused");
        n[0] = 6.5f;
        c->segments[0].target_c = 1230.0f;
        TEST_CHECK(!witness_candidate_diff_trims_ok(w, c, 0, 0.0, tz, o, n, 3, 0xFF, 0, 0.0), "diff: legal trim, changed target refused");
        c->segments[0].target_c = T_PEAK;
        c->segments[0].dwell_min = 70;
        TEST_CHECK(witness_candidate_diff_trims_ok(w, c, 0, 0.0, tz, o, n, 3, 0xFF, 0, 0.0), "diff: +60 min with a trim passes");
        c->segments[0].dwell_min = 71;
        TEST_CHECK(!witness_candidate_diff_trims_ok(w, c, 0, 0.0, tz, o, n, 3, 0xFF, 0, 0.0), "diff: +61 min with a trim refused");
    }
    free(w);
    free(c);
}

// WP2e: B1 plan validity and recommendation, C5 stalled input, C7 guard trim for an ahead set.
static void test_wp2e(void)
{
    fx_t x;
    const int c6 = widx_t("6"), c7 = widx_t("7");
#undef FG_CAP
#define FG_CAP(cap_min, e) (G_LIM - arr_ratio(c7, (e)) * k600(c7) * (cap_min) / 10.0)

    // B1: a Hold capped by zone 1's guard (zone 1: relay only, no set, cap 14 min) while zone 0 needs 16 min is valid
    // (never cuts the scheduled hold, rounds the cap DOWN to 14), does not meet the set, and is the only plan.
    fx_init(&x, 2, 1.0 - 1.6 * k600(c6));
    x.z[1].has_set = false;
    x.z[1].observed = false;
    x.z[1].f_guard = FG_CAP(14.5, 0.0);
    x.tz[1].eligible = false;
    solve(&x);
    TEST_CHECK_NEAR(x.out.hold.hold.r_need, 16.0, 0.05, "B1: zone 0 needs 16 min");
    TEST_CHECK(x.out.hold.valid && !x.out.hold.meets && x.out.hold.hold.changed && x.out.hold.hold.new_dwell_min == 14 &&
                   x.out.hold.hold.limited_by == WITNESS_LIM_GUARD_CAP,
               "B1: the capped Hold (10 -> 14, cap 14.5 rounded down) is valid but does not meet the set (a cap cut, decision 51 reading)");
    // Decision 51 boundary: a 21 min need under the same cap leaves a 7 min shortfall: valid, not meeting.
    fx_init(&x, 2, 1.0 - 2.1 * k600(c6));
    x.z[1].has_set = false;
    x.z[1].observed = false;
    x.z[1].f_guard = FG_CAP(14.5, 0.0);
    x.tz[1].eligible = false;
    solve(&x);
    TEST_CHECK_NEAR(x.out.hold.hold.r_need, 21.0, 0.05, "decision 51: zone 0 needs 21 min");
    TEST_CHECK(x.out.hold.valid && !x.out.hold.meets && x.out.hold.hold.new_dwell_min == 14, "decision 51: a 7 min shortfall under the cap does not meet");
    fx_init(&x, 2, 1.0 - 1.6 * k600(c6));
    x.z[1].has_set = false;
    x.z[1].observed = false;
    x.z[1].f_guard = FG_CAP(14.5, 0.0);
    x.tz[1].eligible = false;
    solve(&x);
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD || x.out.recommended == WITNESS_PLAN_TRIM_HOLD || x.out.recommended == WITNESS_PLAN_TRIM,
               "B1: a plan is recommended even though none meets every set");
    if (!x.out.trim.valid && !x.out.trim_hold.valid) TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD, "B1: only the capped Hold is valid: recommended");
    // Decision 51 (reading): a need of 11.3 min on the 10 min hold is under the deadband: the solve leaves the hold
    // unchanged, no cap involved, and the Hold meets (no +10 C Trim + hold for a 1.3 min shortfall).
    fx_init(&x, 1, 1.0 - 1.13 * k600(c6));
    solve(&x);
    TEST_CHECK_NEAR(x.out.hold.hold.r_need, 11.3, 0.05, "decision 51: the zone needs 11.3 min");
    TEST_CHECK(x.out.hold.valid && !x.out.hold.hold.changed && x.out.hold.hold.limited_by != WITNESS_LIM_GUARD_CAP && x.out.hold.meets,
               "decision 51: a pure-deadband shortfall (1.3 min, unchanged hold, no cap) meets");
    // Deadband: a hold that would change by 2 min (cap 12) is valid, unchanged and not meeting.
    fx_init(&x, 2, 1.0 - 1.6 * k600(c6));
    x.z[1].has_set = false;
    x.z[1].observed = false;
    x.z[1].f_guard = FG_CAP(12.0, 0.0);
    x.tz[1].eligible = false;
    solve(&x);
    TEST_CHECK(x.out.hold.valid && !x.out.hold.meets && !x.out.hold.hold.changed, "B1: a deadband Hold (+2 min) is valid, unchanged and not meeting");
    // Recommendation: a plan that meets beats one that does not. Zone 0 needs 18.25 C of trim; zone 1 (ahead, 1.2)
    // caps the hold at 12 min on its own (hold 10 -> 12 is deadband, not meeting) but is lowered to -10 by Trim + hold,
    // which meets (the existing "zone that limits the hold" pin). Equal offsets (spread 0 < 5 C) would otherwise
    // recommend the Hold plan.
    fx_init(&x, 2, f0_needing(c6, 18.25));
    x.z[1].f_fire = 1.2;
    x.z[1].f_guard = FG_CAP(12.0, 0.0);
    solve(&x);
    TEST_CHECK(x.out.hold.valid && !x.out.hold.meets && x.out.trim_hold.valid && x.out.trim_hold.meets && x.out.dt_spread_c < 5.0,
               "B1: Hold valid but not meeting, Trim + hold meeting, spread under 5 C");
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_TRIM_HOLD, "B1: the plan that meets every set beats the Hold the 4.8 order alone would pick");

    // C5: the stalled temperature enters r_need only for a stalled zone, never r_cap. The zone sits 10 C under its
    // 1222 C target while dwelling. Planned: r_need = 12 min (F0 = 1 - 1.2 * k600). Stalled: the rate at 1212 C is
    // 1/ratio(c6, -10) of the rate at 1222 C, so r_need = 12 / arr_ratio(c6, -10).
    fx_init(&x, 1, 1.0 - 1.2 * k600(c6));
    x.fc[0].start_c = T_PEAK - 10.0f;
    x.z[0].f_guard = FG_CAP(20.0, 0.0); // 30 min is no longer reachable: the limit 0.633 / 0.0224 per min caps at 28.3 min even from F 0
    solve(&x);
    TEST_CHECK_NEAR(x.out.hold.hold.r_need, 12.0, 0.05, "C5: not stalled: r_need at the planned setpoint, 12 min");
    TEST_CHECK_NEAR(x.out.hold.hold.r_cap, 20.0, 0.1, "C5: not stalled: r_cap 20 min");
    x.z[0].stalled = true;
    solve(&x);
    TEST_CHECK_NEAR(x.out.hold.hold.r_need, 12.0 / arr_ratio(c6, -10.0), 0.05, "C5: stalled: r_need at the stalled temperature (12 / ratio(-10 C))");
    TEST_CHECK(x.out.hold.hold.r_need > 14.0, "C5: stalled: clearly longer than the planned 12 min");
    TEST_CHECK_NEAR(x.out.hold.hold.r_cap, 20.0, 0.1, "C5: stalled: r_cap is unchanged (the guard cap never uses the stalled temperature)");

    // B1: no driving set: the Hold plan is not valid (nothing to plan), whatever the guards say.
    fx_init(&x, 1, f0_needing(c6, 6.25));
    x.z[0].observed = false;
    solve(&x);
    TEST_CHECK(x.out.ok && x.out.hold.hold.note == WITNESS_NOTE_NO_DRIVER && !x.out.hold.valid && x.out.recommended == WITNESS_PLAN_NONE,
               "B1: a NO_DRIVER Hold is invalid and nothing is recommended");

    // m02/C5: a caller-set fc.stalled_peak never reaches a guard forecast. Ahead zone sitting 30 C under target; its guard
    // cone is at F >= 1 at the planned 1222 C (1 + 0.25 k) but would be under the limit at 1192 C. C7 must still see the planned one.
    fx_init(&x, 1, f0_needing(c6, -1.25));
    x.fc[0].start_c = T_PEAK - 30.0f;
    x.fc[0].stalled_peak = true; // caller mistake: the solve owns this flag
    x.z[0].f_guard = G_LIM - 0.75 * k600(c7);
    TEST_CHECK(arr_ratio(c7, -30.0) < 0.75, "precondition: 30 C under target the guard gains less than 0.75 k");
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] < 0.0, "C5: a guard forecast ignores a caller-set stalled_peak (C7 still lowers)");

    // m01/C5: the Trim plan's own firing forecast uses the stalled temperature for a stalled zone. Fires with margin at the
    // planned 1222 C (1 + 0.2 k) but not at 1192 C (10 min): ahead when not stalled, behind when stalled.
    fx_init(&x, 1, 1.0 - 0.8 * k600(c6));
    x.fc[0].start_c = T_PEAK - 30.0f;
    TEST_CHECK(arr_ratio(c6, -30.0) < 0.8, "precondition: 30 C under target the firing cone gains less than 0.8 k");
    solve(&x);
    TEST_CHECK(!x.out.trim_hold.trims_changed || x.out.trim_hold.new_trim_c[0] == 0.0, "C5: not stalled: the set is ahead, no trim raise");
    x.z[0].stalled = true;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.trims_changed && x.out.trim_hold.new_trim_c[0] == 10.0, "C5: stalled: the set is behind, Trim + hold raises to +10");

    // m03/C5: shorten-trim-first uses the stalled forecast. Trim +5 in place, 30 C under its setpoint. Planned: needs 7 min
    // of 10 (ahead, trim comes first); stalled: needs 7 * ratio(5)/ratio(-25) = longer than the 10 min hold, so not ahead.
    fx_init(&x, 1, 1.0 - 0.7 * arr_ratio(c6, 5.0) * k600(c6));
    fx_trim_now(&x, 0, 5.0f);
    x.fc[0].start_c = T_PEAK + 5.0f - 30.0f;
    TEST_CHECK(0.7 * arr_ratio(c6, 5.0) / arr_ratio(c6, -25.0) > 1.0, "precondition: the stalled need exceeds the 10 min hold");
    solve(&x);
    TEST_CHECK(x.out.shorten_trim_first, "C5: not stalled: ahead beside a positive trim, trim first");
    x.z[0].stalled = true;
    solve(&x);
    TEST_CHECK(!x.out.shorten_trim_first, "C5: stalled: not ahead, no trim-first");

    // H1: a 0 min peak hold observed in the final ramp (B2), then a counted controlled cool. A +10 C trim on zone 0
    // would raise zone 1's guard cone and zone 0's own; the guard check must still run with 0 min of hold left.
    {
        static witness_seg_t seg2[2];
        for (int variant = 0; variant < 4; variant += 2) { // slew 0 only: a slew inside a 0 min hold never applies, so a raise changes nothing
            fx_init(&x, 2, 0.0);
            seg2[0] = (witness_seg_t){T_PEAK, 60.0f, 0.0f};
            seg2[1] = (witness_seg_t){1100.0f, 150.0f, 0.0f};
            for (int i = 0; i < 2; i++) {
                x.fc[i].seg = seg2; x.fc[i].n = 2; x.fc[i].dwelling_peak = false; x.fc[i].peak_hold_min = 0.0f; x.fc[i].start_c = 1215.0f;
            }
            x.in.solve.dwell_min_old = 0;
            x.in.solve.dwelling = false;
            x.z[1].dt_in_use = (variant & 2) ? 6.0 : 0.0; // variant 2: spread >= 5 C
            witness_fc_in_t g0 = x.fc[0], g1 = x.fc[0];
            g1.trim_final_c = 10.0f;
            const double gf0 = witness_forecast_f(c7, 0.0, 1.0, 0.0, &g0), gf10 = witness_forecast_f(c7, 0.0, 1.0, 0.0, &g1);
            witness_fc_in_t h0 = x.fc[0], h1 = x.fc[0];
            h1.trim_final_c = 10.0f;
            const double ff0 = witness_forecast_f(c6, 0.0, 1.0, 0.0, &h0), ff10 = witness_forecast_f(c6, 0.0, 1.0, 0.0, &h1);
            // Fire cone ends at 1 half-way between the trim-0 and trim-10 forecasts: zones are "behind" (a trim helps).
            // Guard cone likewise: F_guard(trim 0) < 1 < F_guard(trim +10) on the current schedule.
            x.z[0].f_guard = x.z[1].f_guard = G_LIM - 0.5 * (gf0 + gf10);
            x.z[0].f_fire = x.z[1].f_fire = 1.0 - 0.5 * (ff0 + ff10);
            x.z[0].s_guard = x.z[1].s_guard = x.z[0].s_fire = x.z[1].s_fire = 1.0;
            solve(&x);
            TEST_CHECK(x.out.ok && gf10 > gf0 && ff10 > ff0, "H1: the +10 C trim raises both forecasts (precondition)");
            TEST_CHECK(!x.out.trim_hold.valid, "H1: a raise whose guard cone ends over the guard limit with 0 min of hold left is not valid");
            TEST_CHECK(!x.out.trim.valid, "H1: likewise the Trim plan");
            TEST_CHECK(x.out.recommended != WITNESS_PLAN_TRIM_HOLD && x.out.recommended != WITNESS_PLAN_TRIM,
                       "H1: no trim plan is recommended on a 0 min hold");
        }
    }
    // H1 (dwelling past the end): the early return offers no Trim or Trim + hold plan at all.
    fx_init(&x, 2, f0_needing(c6, 6.25));
    x.in.solve.segment_elapsed_s = 600.0f; // dwelling in the peak, the 10 min hold has run out
    x.z[1].f_fire = 1.2;
    solve(&x);
    x.z[0].f_fire = 2.0; // zone 0 ahead with its guard over the cap: C7 would lower it on a live hold, not at the scheduled end
    x.z[0].f_guard = 1.1;
    solve(&x);
    TEST_CHECK(x.out.ok && x.out.hold.hold.nothing_to_correct && !x.out.trim.valid && !x.out.trim_hold.valid &&
                   !x.out.trim.trims_changed && !x.out.trim_hold.trims_changed,
               "H1: dwell at its scheduled end: nothing to correct, no trim plans");
    TEST_CHECK(x.out.hold.valid && x.out.recommended == WITNESS_PLAN_HOLD, "H1: the (unchanged) Hold remains the recommendation");

    // C7 vs spread (reading 41): lowering the ahead zone 1 by C7 puts the spread over the bound and removes an otherwise valid
    // raise-only Trim plan of zone 0 (the under-fire side). Zone 0 needs 6.25 C (-> +6.5); zone 1 ahead, guard over the cap
    // until -0.5 C. Spread 6.5 + 0.5 = 7 vs cross_zone_max_delta_c 11.75 - 5 = 6.75; the raise alone (6.5) is inside.
    fx_init(&x, 2, f0_needing(c6, 6.25));
    x.z[1].f_fire = f0_needing(c6, -1.25);
    x.z[1].f_guard = G_LIM - arr_ratio(c7, -0.25) * k600(c7);
    x.in.cross_zone_max_delta_c = 11.75f;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "C7/spread: the C7 reduction of zone 1 breaks the spread bound and removes the Trim plan");
    x.z[1].f_guard = 0.2; // control: guard under the cap, no C7 reduction, the raise-only plan stands inside the spread
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == 0.0, "C7/spread: control: raise-only plan is valid");

    // C7: a driving set that is AHEAD (fires even at -1.25 C) whose guard cone is forecast at or over the guard limit on the current
    // schedule gets a negative trim although it caps no lengthening. The guard F at hold 10 and trim e is
    // f_guard + ratio(c7, e) * k600(c7).
    fx_init(&x, 1, f0_needing(c6, -1.25));
    x.z[0].f_guard = G_LIM - arr_ratio(c7, -0.25) * k600(c7); // F_guard(-0.25) = the limit exactly: -0.5 is the first value below it
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == -0.5, "C7: smallest negative trim that brings the guard below the limit: -0.5 C");
    TEST_CHECK(x.out.trim.new_trim_c[0] >= -1.0, "C7: the firing cone keeps F >= 1 (needs only -1.25 C)");
    // Guard needing more than the firing cone allows: the lowest trim that keeps the firing cone at F >= 1 (-1.0 on the grid).
    fx_init(&x, 1, f0_needing(c6, -1.25));
    x.z[0].f_guard = G_LIM - arr_ratio(c7, -3.0) * k600(c7);
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == -1.0, "C7: the guard cannot be reached: the lowest trim with the firing cone at F >= 1 (-1.0 C)");
    // Control: guard below the limit on the current schedule: no trim.
    fx_init(&x, 1, f0_needing(c6, -1.25));
    x.z[0].f_guard = 0.2;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid && x.out.trim.new_trim_c[0] == 0.0, "C7: control: guard under the cap: no trim plan");
    // Control: a non-relay-driving ahead zone is not lowered.
    fx_init(&x, 1, f0_needing(c6, -1.25));
    x.z[0].f_guard = G_LIM - arr_ratio(c7, -0.25) * k600(c7);
    x.z[0].relay_driving = false;
    solve(&x);
    TEST_CHECK(x.out.trim.new_trim_c[0] == 0.0, "C7: control: a zone that is not relay-driving is not lowered");
}

// Readings 57 and 58 (coordinator 2026-12-14). Guard room in minutes: F_guard = limit - k600(c7) * cap / 10 (dT 0, 1 s re-integration).
static void test_wp2h(void)
{
    fx_t x;
    const int c6 = widx_t("6");
    const double saved = g_hold_min;

    // 57: the decision-49 ceiling also binds a Trim and a Trim + hold plan (hold-side pins). Scheduled hold 10 + 30 added = dwell 40, 0 min
    // elapsed; the guard cap is 20.5 min. The behind-zone physics (trims sized at the cut hold) is pinned in the P3 block below.
    g_hold_min = 40.0;
    fx_init(&x, 1, 0.0); // physical F0 (the +5 C need pin is in the P3 block below)
    x.z[0].f_guard = G_LIM - k600(widx_t("7")) * 20.5 / 10.0;
    x.in.solve.scheduled_dwell_min = 10;
    solve(&x);
    TEST_CHECK(x.out.ok && x.out.hold.hold.changed && x.out.hold.hold.new_dwell_min == 20, "57: Hold plan: 40 -> floor(20.5) = 20 (the ceiling beats the need)");
    TEST_CHECK(x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 20 && x.out.trim.hold.action == WITNESS_ACT_SHORTEN &&
                   x.out.trim.hold.limited_by == WITNESS_LIM_GUARD_CAP,
               "57: Trim plan: the ceiling withdraws the added minutes too (40 -> 20)");
    TEST_CHECK(x.out.trim_hold.hold.ok && x.out.trim_hold.hold.new_dwell_min <= 40, "57: Trim + hold plan stays inside the dwell (the independent pin is in the P3 block below)");
    // Cap below the scheduled hold: floors at the scheduled 10.
    x.z[0].f_guard = G_LIM - k600(widx_t("7")) * 4.5 / 10.0;
    solve(&x);
    TEST_CHECK(x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 10, "57: a cap below the scheduled hold floors the Trim plan at 10");
    // Control: no scheduled hold known: no withdrawal under any plan (fail closed).
    x.in.solve.scheduled_dwell_min = 0;
    solve(&x);
    TEST_CHECK(!x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 40, "57 control: scheduled_dwell_min unset: the Trim plan keeps the dwell");
    // Control: nothing added (scheduled = dwell): nothing to withdraw.
    x.in.solve.scheduled_dwell_min = 40;
    solve(&x);
    TEST_CHECK(!x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 40, "57 control: no added minutes: the Trim plan keeps the dwell");
    g_hold_min = saved;

    // H1/M2 (57 under Trim): P3 setup. Dwell 40 = 10 scheduled + 30 added, 30 min elapsed, 10 min left (r_now 10). Zone 0 is behind and
    // needs +5 C over the 10 min left; zone 1 is ahead and its guard caps at 5.5 min (< r_now), so the ceiling cuts the hold to
    // floor(30 + 5.5) = 35 and 5 min remain. Trims sized for the cut hold: smallest grid trim with
    // F0 + ratio(t) * k600 * rem/10 >= 1 (1 s re-integration, independent of the solver).
    {
        g_hold_min = 10.0;
        const int c7 = widx_t("7");
        fx_init(&x, 2, f0_needing(c6, 5.0));
        x.z[1].f_fire = 1.0;
        x.z[1].f_guard = G_LIM - k600(c7) * 5.5 / 10.0;
        x.in.solve.dwell_min_old = 40;
        x.in.solve.segment_elapsed_s = 1800.0f;
        x.in.solve.scheduled_dwell_min = 10;
        solve(&x);
        const double f0 = x.z[0].f_fire;
        double need_cut = NAN, need_full = NAN;
        for (double t = 0.5; t <= 25.0 + 1e-9; t += 0.5) {
            if (isnan(need_cut) && f0 + arr_ratio(c6, t) * k600(c6) * 5.0 / 10.0 >= 1.0) need_cut = t;
            if (isnan(need_full) && f0 + arr_ratio(c6, t) * k600(c6) * 10.0 / 10.0 >= 1.0) need_full = t;
        }
        TEST_CHECK(fabs(need_full - 5.0) < 1e-9, "H1 fixture: zone 0 needs +5 C over the full 10 min left");
        TEST_CHECK(need_cut > 10.0, "H1 fixture: over the cut 5 min the need is above the 10 C step bound");
        TEST_CHECK(x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 35 && x.out.trim.hold.action == WITNESS_ACT_SHORTEN,
                   "H1 fixture: the ceiling cuts the Trim plan's hold 40 -> 35 (5 min left)");
        // Trims that reach F = 1 only on the uncut hold must not be offered as a meeting Trim plan.
        TEST_CHECK(!x.out.trim.meets && !(x.out.trim.valid && x.out.trim.new_trim_c[0] < need_cut),
                   "H1: the Trim plan is not sized at the uncut remaining hold (no +5 C trim that needs the 10 min)");
        TEST_CHECK(!x.out.hold.meets, "H1: the Hold plan (capped) does not meet the set");
        TEST_CHECK(x.out.recommended != WITNESS_PLAN_TRIM, "H1: recommend(meeting_only) does not pick an under-firing Trim");
        TEST_CHECK(x.out.recommended == WITNESS_PLAN_TRIM_HOLD || x.out.recommended == WITNESS_PLAN_HOLD,
                   "H1: a plan with a hold is recommended");
        // Trim + hold: zone 0 at its +10 C bound, the capping zone 1 at its lowest trim; zone 1's guard cone with that trim
        // (1 s re-integration, ratio at the trim) reaches the limit only after cap_ref min; the hold is the old 40 clamped
        // to 30 + floor(cap_ref) and the trims meet the set at that hold (F0 + ratio(10) * k600 * 10/10 >= 1).
        const double cap_ref = (G_LIM - x.z[1].f_guard) / (arr_ratio(c7, x.out.trim_hold.new_trim_c[1]) * k600(c7)) * 10.0;
        const int cap_n = 30 + (int)floor(cap_ref);           // the ceiling (reading 57)
        const int th_exp = 40 - cap_n >= WITNESS_DEADBAND_MIN ? cap_n : 40; // a cut under the deadband leaves the hold
        TEST_CHECK(x.out.trim_hold.valid && x.out.trim_hold.new_trim_c[0] == 10.0 && x.out.trim_hold.new_trim_c[1] < 0.0,
                   "H1/M2: Trim + hold raises zone 0 to +10 C and lowers the capping zone 1");
        TEST_CHECK(fabs(x.out.trim_hold.hold.r_cap - cap_ref) < 0.1, "M2: the Trim + hold solver's cap matches the independent re-integration (8.15 min)");
        TEST_CHECK(x.out.trim_hold.hold.new_dwell_min == th_exp, "M2: Trim + hold keeps the hold the independently computed cap allows");
        TEST_CHECK(x.out.trim_hold.meets == (f0 + arr_ratio(c6, 10.0) * k600(c6) * (th_exp - 30) / 10.0 >= 1.0),
                   "M2: Trim + hold meets exactly when F >= 1 at its own hold with the +10 C trim (independent)");
        TEST_CHECK(x.out.trim_hold.meets && x.out.recommended == WITNESS_PLAN_TRIM_HOLD, "H1: the meeting Trim + hold plan is recommended");
        // Ceiling pins from the old fixture, on this setup: the Hold plan takes the ceiling 35, floor at the scheduled 10.
        TEST_CHECK(x.out.hold.hold.new_dwell_min == 35, "M2: Hold plan: 40 -> floor(30 + 5.5) = 35");
        x.z[1].f_guard = G_LIM - k600(c7) * 0.5 / 10.0;
        solve(&x);
        TEST_CHECK(x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 30 && x.out.hold.hold.new_dwell_min == 30,
                   "M2: cap 0.5 min: ceiling floor(30 + 0.5) = 30 (the elapsed minutes are never cut)");
        g_hold_min = saved;
    }
    // P4: trim-first. One zone ahead with a +5 C trim in place (needs -3 C), 30 added minutes, guard cap 5.5 min < r_now 10.
    {
        g_hold_min = 10.0;
        const int c7 = widx_t("7");
        fx_init(&x, 1, f0_needing(c6, -3.0));
        fx_trim_now(&x, 0, 5.0f);
        x.z[0].f_guard = G_LIM - k600(c7) * arr_ratio(c7, 5.0) * 5.5 / 10.0;
        x.in.solve.dwell_min_old = 40;
        x.in.solve.segment_elapsed_s = 1800.0f;
        x.in.solve.scheduled_dwell_min = 10;
        solve(&x);
        // Zone 0 ahead (needs -3 C of the 10 min), +5 C in place; over the cut 5 min it needs ratio(t) >= 2 * ratio(-3):
        // smallest grid trim in -25..25 with F0 + ratio(t) * k600 * 5/10 >= 1; the step bound from +5 C is +15 C.
        double need_cut4 = NAN;
        for (double t = -25.0; t <= 25.0 + 1e-9; t += 0.5)
            if (x.z[0].f_fire + arr_ratio(c6, t) * k600(c6) * 5.0 / 10.0 >= 1.0) { need_cut4 = t; break; }
        TEST_CHECK(need_cut4 > 15.0, "H1/P4 fixture: over the cut hold the need is beyond the +10 C step from the +5 C trim");
        TEST_CHECK(x.out.shorten_trim_first && x.out.trim.hold.changed && x.out.trim.hold.new_dwell_min == 35,
                   "H1/P4: trim-first path: the ceiling still cuts the Trim plan's hold to 35");
        TEST_CHECK(!x.out.trim.meets && !(x.out.trim.valid && x.out.trim.new_trim_c[0] < need_cut4),
                   "H1/P4: a trim reduction sized at the uncut hold is not reported as a meeting Trim plan");
        TEST_CHECK(x.out.recommended != WITNESS_PLAN_TRIM, "H1/P4: recommend(meeting_only) does not pick an under-firing Trim");
        g_hold_min = saved;
    }
    // M1 (P2): no placed set observed, learned offset +5, guard cap 12 min: Trim and Trim + hold are invalid, Hold is recommended.
    {
        g_hold_min = 10.0;
        const int c7 = widx_t("7");
        fx_init(&x, 1, f0_needing(c6, 0.0));
        x.z[0].observed = false;
        x.z[0].has_learned = true;
        x.z[0].l_z = 5.0;
        x.z[0].f_guard = G_LIM - k600(c7) * 12.0 / 10.0;
        solve(&x);   // decision 62: without learned_start a learned-only request has no driver (look-again made no correction)
        TEST_CHECK(x.out.ok && x.out.hold.hold.note == WITNESS_NOTE_NO_DRIVER && !x.out.hold.hold.changed && x.out.recommended == WITNESS_PLAN_NONE,
                   "62: learned_start false: no driver, recommendation NONE, nothing changes (trim solve)");
        x.in.solve.learned_start = true;
        solve(&x);
        TEST_CHECK(x.out.ok && x.out.hold.valid, "M1 fixture: the Hold plan (learned need) is valid");
        TEST_CHECK(!x.out.trim.valid && !x.out.trim_hold.valid, "M1: no observed set yet: Trim and Trim + hold are invalid");
        TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD, "M1: no observed set yet: Hold is recommended");
        x.z[0].observed = true; // control: once the set is observed the trim plans exist again (plan_clear'd state differs)
        x.z[0].dt_in_use = 0.0;
        solve(&x);
        TEST_CHECK(x.out.trim.valid || x.out.trim_hold.valid || x.out.hold.valid, "M1 control: an observed set is not blocked");
        g_hold_min = saved;
    }

    // 58: every driving set is ahead, the Hold plan shortens, and the guard-at-limit rule (C7) also finds a negative Trim valid and
    // meeting: Hold is recommended (the trim solver used to pick the negative Trim and leave the hold at 30).
    g_hold_min = 30.0;
    fx_init(&x, 1, 1.0); // F already at 1: ahead
    x.z[0].f_guard = G_LIM - 0.01;
    solve(&x);
    TEST_CHECK(x.out.hold.valid && x.out.hold.hold.changed && x.out.hold.hold.action == WITNESS_ACT_SHORTEN, "58: the Hold plan shortens the hold");
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] < 0.0, "58 fixture: a negative Trim plan is valid too (the old recommendation)");
    TEST_CHECK(x.out.recommended == WITNESS_PLAN_HOLD, "58: every driving set ahead and the Hold shortens: Hold is recommended");
    g_hold_min = saved;
}


// Decision 68 (owner 2026-12-15, "min2", the study harness): 1 odd-by-flag (Trim + hold only, behind latch), 2 relief (Trim + hold only),
// 3 (e2) lower-bound driver (lb_only), 4 (d) step; 5 (w0) is in test_witness_cone.c, the latch / step selection in test_witness_tc.c.
static void test_decision68(void)
{
    fx_t x;
    const int c6 = widx_t("6");
    // d: the step = lag rounded DOWN to 0.5 C, clamped to [10, 25]
    TEST_CHECK(witness_trim_flag_step_c(5.0) == 10.0 && witness_trim_flag_step_c(10.0) == 10.0, "68 d: a small lag keeps the 10 C step");
    TEST_CHECK(witness_trim_flag_step_c(12.7) == 12.5, "68 d: lag 12.7 -> step 12.5 (rounded down to 0.5)");
    TEST_CHECK(witness_trim_flag_step_c(40.0) == 25.0, "68 d: the step never exceeds the 25 C trim bound");
    TEST_CHECK(witness_trim_flag_step_c(NAN) == 10.0 && witness_trim_flag_step_c(-3.0) == 10.0, "68 d: bad lag -> 10 C");
    {
        witness_trim_zone_t z = {.eligible = true, .heating = true, .duty = 0.5f, .max_temp_c = 1300.0f, .target_c = T_PEAK};
        TEST_CHECK(witness_trim_check(&z, 15.0) == WITNESS_TRIM_STEP, "68 d: unflagged zone, +15 C step refused");
        z.step_c = 20.0f;
        TEST_CHECK(witness_trim_check(&z, 20.0) == WITNESS_TRIM_OK, "68 d: step 20, +20 C allowed");
        TEST_CHECK(witness_trim_check(&z, 20.5) == WITNESS_TRIM_STEP, "68 d: step 20: +20.5 C refused");
        z.step_c = 99.0f;
        TEST_CHECK(witness_trim_check(&z, 25.0) == WITNESS_TRIM_OK && witness_trim_check(&z, 25.5) == WITNESS_TRIM_MAX, "68 d: the 25 C trim bound still holds");
    }
    fx_init(&x, 1, f0_needing(c6, 18.25));
    solve(&x);
    TEST_CHECK(!x.out.trim.valid, "68 d fixture: a set needing 18.25 C has no Trim plan at the 10 C step");
    x.tz[0].step_c = (float)witness_trim_flag_step_c(20.0);
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 18.5, "68 d: a 20 C step reaches 18.5 C in one Trim plan");

    // 1 + 2: three zones all needing ~6.5 C. No zone odd: Trim + hold raises all (today's). Zone 2 odd: only it is raised, the others go to -10 (relief).
    fx_init(&x, 3, f0_needing(c6, 6.25));
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == 6.5 && x.out.trim.new_trim_c[2] == 6.5,
               "68 fixture: no odd zone: the Trim plan raises every behind zone (+6.5)");
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] == 10.0 && x.out.trim_hold.new_trim_c[1] == 10.0 && x.out.trim_hold.new_trim_c[2] == 10.0,
               "68 fixture: no odd zone: Trim + hold raises every behind zone to its bound (byte for byte today's)");
    x.tz[2].odd = true;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[2] == 10.0, "68 rule 1: the odd zone is raised to its bound");
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] <= 0.0 && x.out.trim_hold.new_trim_c[1] <= 0.0, "68 rule 1: unflagged behind zones are not raised in Trim + hold");
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] == -10.0 && x.out.trim_hold.new_trim_c[1] == -10.0, "68 rule 2: relief: the others go to -10 C");
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5 && x.out.trim.new_trim_c[1] == 6.5 && x.out.trim.new_trim_c[2] == 6.5,
               "68 rule 1: the Trim plan is unchanged by odd");
    // relief floor is absolute (-10 over the firing), never a raise: zone 0 at -4 -> -10; zone 1 at -20 stays -20 (min(t, t0))
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[2].odd = true;
    fx_trim_now(&x, 0, -4.0f);
    fx_trim_now(&x, 1, -20.0f);
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] == -10.0, "68 rule 2: an absolute floor of -10: -4 -> -10");
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] <= -20.0, "68 rule 2: a zone already below -10 is never raised");
    // relief only while an odd zone is actually raised: odd zone already ahead (no raise) -> no relief
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[2].odd = true;
    x.z[2].f_fire = 1.0;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] > -10.0, "68 rule 2: no raise of an odd zone, no relief");
    // relief skips an lb_only zone
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[2].odd = true;
    x.z[1].lb_only = true;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] > -10.0, "68 rule 2: an lb_only zone is not relieved");
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] == -10.0, "68 rule 2: the other zone still is");

    // 3 (e2): lb_only: an ahead lower bound never lowers its trim in the Trim plan
    fx_init(&x, 1, 1.0);
    fx_trim_now(&x, 0, 5.0f);
    x.z[0].has_dt_cap = true;
    x.z[0].lb_only = true;
    solve(&x);
    TEST_CHECK(x.out.trim.new_trim_c[0] == 5.0, "68 e2: lb_only: an ahead zone's trim is not lowered");
    x.z[0].lb_only = false;
    solve(&x);
    TEST_CHECK(x.out.trim.new_trim_c[0] < 5.0, "68 e2 contrast: without lb_only an ahead zone's trim is lowered");
    // lb_only zone that limits the hold (r_cap zone): the Trim + hold capping block does not drop it to its lowest trim
    fx_init(&x, 2, f0_needing(c6, 6.25));
    x.z[1].f_fire = 1.0;       // zone 1 ahead, not behind: the capping candidate
    x.z[1].f_guard = G_LIM - 0.001; // guard nearly at the limit: it caps the hold
    solve(&x);
    const bool capped = x.out.trim_hold.new_trim_c[1] < 0.0;
    x.z[1].lb_only = true;
    solve(&x);
    TEST_CHECK(capped, "68 e2 fixture: without lb_only the capping block lowers the capping zone");
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] == 0.0, "68 e2: the Trim + hold capping block skips an lb_only zone");

    // M1: a zone flagged AHEAD at this look is never raised, even while still behind (Trim and Trim + hold)
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[1].ahead = true;
    solve(&x);
    TEST_CHECK(!x.out.trim.valid || x.out.trim.new_trim_c[1] <= 0.0, "68 M1: Trim plan: an ahead-flagged zone is not raised");
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] <= 0.0, "68 M1: Trim + hold: an ahead-flagged zone is not raised");
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[1].ahead = true;
    x.tz[2].odd = true;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] <= 0.0 && x.out.trim_hold.new_trim_c[2] == 10.0, "68 M1: ahead zone not raised next to an odd raise");
    // relief exclusions: non-relay_driving and non-cap zones are not relieved; odd latch of a non-driving zone suppresses nothing (L3)
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[2].odd = true;
    x.z[0].relay_driving = false;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] > -10.0, "68 relief: a zone without relay_driving is not relieved");
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[2].odd = true;
    x.z[0].has_set = false;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] > -10.0, "68 relief L2: a setless zone is not relieved");
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[2].odd = true;
    x.z[0].zone_ok = false;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] > -10.0, "68 relief: a zone that is not ok (no cap) is not relieved");
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.tz[0].odd = true;
    x.z[0].observed = false;
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] == 10.0 && x.out.trim_hold.new_trim_c[2] == 10.0, "68 L3: an odd zone that is not driving does not suppress raises");
}

// WP7c: the record's caller duties (witness_rec_tc_*) feeding the solver. Every path that could RAISE a trim or ADD minutes: an AHEAD-flagged
// zone is never raised and a lower-bound (lb_only) zone is never lowered nor authorises a shortening, fed through the production fill and
// NOT by setting the solver flags by hand. Each contrast shows the same scenario without the fill is different.
static witness_inference_t wp7c_bent(double dt)
{
    witness_inference_t f;
    memset(&f, 0, sizeof f);
    f.status = WITNESS_INF_OK;
    f.dt_new = dt;
    f.dt_lo = dt - 1.0;
    f.dt_hi = dt + 1.0;
    f.dt_cap = dt;
    return f;
}

static witness_inference_t wp7c_lb(double lo)
{
    witness_inference_t f;
    memset(&f, 0, sizeof f);
    f.status = WITNESS_INF_OK;
    f.look_again = true;
    f.dt_new = lo;
    f.dt_lo = lo;
    f.dt_hi = INFINITY;
    return f;
}

static void wp7c_record(witness_record_t *r)
{
    const double lz0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    witness_rec_reset(r, false, 0);
    witness_rec_set_origin_peak(r, 10, T_PEAK);
    witness_rec_setup(r, 0, 10, T_PEAK, true, 0x07, lz0);
}

static void wp7c_fill(const witness_record_t *r, fx_t *x, const witness_inference_t *const p[WITNESS_REC_ZONES])
{
    witness_tc_out_t o;
    witness_rec_tc_eval_ctl(r, p, &o);
    for (int z = 0; z < 3; z++) witness_rec_tc_zone_fill(r, &o, z, p[z], &x->z[z], &x->tz[z]);
}

static void test_wp7c_caller_duties_hold(void)
{
    fx_t x;
    witness_record_t r;
    witness_inference_t f[3];
    const int c6 = widx_t("6");
    const witness_inference_t *p[WITNESS_REC_ZONES] = {&f[0], &f[1], &f[2], NULL};
    wp7c_record(&r);

    // M1 through the fill: zone 0 reads AHEAD by 12 C yet its set still needs 6.5 C: it is never raised in Trim or Trim + hold
    f[0] = wp7c_bent(-12.0); f[1] = wp7c_bent(0.0); f[2] = wp7c_bent(0.0);
    fx_init(&x, 3, f0_needing(c6, 6.25));
    solve(&x);
    TEST_CHECK(x.out.trim.valid && x.out.trim.new_trim_c[0] == 6.5, "wp7c M1 contrast: without the fill the zone is raised");
    fx_init(&x, 3, f0_needing(c6, 6.25));
    wp7c_fill(&r, &x, p);
    TEST_CHECK(x.tz[0].ahead && !x.tz[1].ahead && !x.tz[2].ahead && !x.tz[0].odd, "wp7c M1: the fill flags the AHEAD zone only, and it is not odd");
    solve(&x);
    TEST_CHECK(!x.out.trim.valid || x.out.trim.new_trim_c[0] <= 0.0, "wp7c M1: Trim plan: the AHEAD zone is not raised");
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] <= 0.0, "wp7c M1: Trim + hold plan: the AHEAD zone is not raised");
    TEST_CHECK(x.out.trim_hold.new_trim_c[1] > 0.0 && x.out.trim_hold.new_trim_c[2] > 0.0, "wp7c M1: the other behind zones are still raised (no odd zone)");

    // odd-by-flag through the fill: zone 2 BEHIND: only it is raised in Trim + hold, the others relieved (decision 68 rules 1 and 2)
    f[0] = wp7c_bent(0.0); f[1] = wp7c_bent(0.0); f[2] = wp7c_bent(12.0);
    fx_init(&x, 3, f0_needing(c6, 6.25));
    wp7c_fill(&r, &x, p);
    TEST_CHECK(x.tz[2].odd && !x.tz[0].odd && !x.tz[1].odd, "wp7c odd: the fill flags the BEHIND zone");
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[2] >= 10.0 && x.out.trim_hold.new_trim_c[0] <= 0.0 && x.out.trim_hold.new_trim_c[1] <= 0.0,
               "wp7c odd: Trim + hold raises only the odd zone; no unflagged zone is raised");
    // the latch carries to a later look where nothing is flagged
    const int nz0[WITNESS_REC_ZONES] = {0, 0, 0, 0};
    const double lz_0[WITNESS_REC_ZONES] = {0.0, 0.0, 0.0, 0.0};
    TEST_CHECK(witness_rec_tc_commit(&r, witness_rec_tc_token(&r), p, nz0, lz_0), "wp7c odd fixture: the accepted look commits");
    f[2] = wp7c_bent(0.0);
    fx_init(&x, 3, f0_needing(c6, 6.25));
    wp7c_fill(&r, &x, p);
    TEST_CHECK(x.tz[2].odd, "wp7c odd: the latch carries to the next look");
    solve(&x);
    TEST_CHECK(x.out.trim_hold.new_trim_c[0] <= 0.0 && x.out.trim_hold.new_trim_c[1] <= 0.0, "wp7c odd: and unflagged zones are still not raised while a zone is odd");

    // e2 through the fill: zone 2 all-Upright, lower bound 20 C over the bending zones: it drives at its lower bound, never lowered
    wp7c_record(&r);
    f[0] = wp7c_bent(0.0); f[1] = wp7c_bent(0.0); f[2] = wp7c_lb(20.0);
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.z[2].observed = false;
    x.z[2].f_fire = 1.0; // the lower-bound zone is ahead of its need: a bent zone would be lowered
    fx_trim_now(&x, 2, 5.0f);
    wp7c_fill(&r, &x, p);
    TEST_CHECK(x.z[2].lb_only && x.z[2].observed && x.z[2].dt_in_use == 20.0 && x.z[2].dt_cap == 20.0 && x.z[2].has_dt_cap, "wp7c e2: the fill rewrote the lower-bound zone");
    solve(&x);
    TEST_CHECK(x.out.trim.new_trim_c[2] >= 5.0, "wp7c e2: the lower-bound zone's trim is never lowered (Trim plan)");
    TEST_CHECK(x.out.trim_hold.new_trim_c[2] >= 5.0 - 1e-9, "wp7c e2: and not dropped by the Trim + hold capping block");
    // contrast: a bent zone in the same state is lowered (no lb rewrite)
    fx_init(&x, 3, f0_needing(c6, 6.25));
    x.z[2].f_fire = 1.0;
    fx_trim_now(&x, 2, 5.0f);
    x.z[2].has_dt_cap = true;
    solve(&x);
    TEST_CHECK(x.out.trim.new_trim_c[2] < 5.0, "wp7c e2 contrast: without lb_only an ahead zone is lowered");

    // an lb zone never authorises a hold shortening: one placed zone, all Upright, F at 1, guard at the limit
    wp7c_record(&r);
    const witness_inference_t *p1[WITNESS_REC_ZONES] = {&f[0], NULL, NULL, NULL};
    f[0] = wp7c_lb(20.0);
    {
        // the lb rewrite needs witness_tc to name it: with one set there is no comparator, so no rewrite happens and the zone is simply unobserved
        fx_init(&x, 1, 1.0);
        x.z[0].observed = false;
        x.z[0].f_guard = G_LIM - 0.01;
        wp7c_fill(&r, &x, p1);
        TEST_CHECK(!x.z[0].lb_only && !x.z[0].observed, "wp7c e2: a lone all-Upright set is not a driver (no comparator)");
        g_hold_min = 30.0;
        fx_init(&x, 1, 1.0);
        x.z[0].observed = false;
        x.z[0].f_guard = G_LIM - 0.01;
        wp7c_fill(&r, &x, p1);
        solve(&x);
        TEST_CHECK(!(x.out.hold.valid && x.out.hold.hold.changed && x.out.hold.hold.action == WITNESS_ACT_SHORTEN), "wp7c e2: an unobserved all-Upright set shortens nothing");
        g_hold_min = 10.0;
    }
    // an lb zone named by witness_tc (3 zones) never authorises a shortening; the same zone as an observed bent zone does
    wp7c_record(&r);
    f[0] = wp7c_bent(0.0); f[1] = wp7c_bent(0.0); f[2] = wp7c_lb(20.0);
    g_hold_min = 30.0;
    fx_init(&x, 3, 1.0);
    for (int z = 0; z < 3; z++) { x.z[z].observed = false; x.z[z].f_guard = G_LIM - 0.01; if (z < 2) x.z[z].has_set = false; }
    wp7c_fill(&r, &x, p);
    TEST_CHECK(x.z[2].lb_only && x.z[2].observed && !x.z[0].observed && !x.z[1].observed && !x.z[0].has_set, "wp7c e2 fixture: only the lb zone drives (zones 0 and 1 carry no set)");
    solve(&x);
    TEST_CHECK(!(x.out.hold.valid && x.out.hold.hold.changed && x.out.hold.hold.action == WITNESS_ACT_SHORTEN), "wp7c e2: the named lb zone (guard at the limit) shortens nothing");
    fx_init(&x, 3, 1.0);
    for (int z = 0; z < 3; z++) { x.z[z].observed = false; x.z[z].f_guard = G_LIM - 0.01; if (z < 2) x.z[z].has_set = false; }
    x.z[2].observed = true;
    x.z[2].has_dt_cap = true;
    solve(&x);
    TEST_CHECK(x.out.hold.valid && x.out.hold.hold.changed && x.out.hold.hold.action == WITNESS_ACT_SHORTEN, "wp7c e2 contrast: the same zone as an observed bent zone does shorten");
    g_hold_min = 10.0;

    // the production order: witness_rec_zone_input, THEN witness_rec_tc_zone_fill, then the solve (the fill rewrite survives)
    {
        fx_init(&x, 3, f0_needing(c6, 6.25));
        x.z[2].observed = false;
        x.z[2].f_fire = 1.0;
        fx_trim_now(&x, 2, 5.0f);
        witness_tc_out_t o;
        witness_rec_tc_eval_ctl(&r, p, &o);
        for (int z = 0; z < 3; z++) {
            witness_rec_zone_input(&r, z, true, p[z], 0, 0.0, &x.z[z]);
            witness_rec_tc_zone_fill(&r, &o, z, p[z], &x.z[z], &x.tz[z]);
        }
        TEST_CHECK(x.z[2].lb_only && x.z[2].observed && x.z[2].has_dt_cap && x.z[2].dt_cap == 20.0, "wp7c order: zone_input then tc_zone_fill keeps the lb rewrite");
        solve(&x);
        TEST_CHECK(x.out.trim.new_trim_c[2] >= 5.0, "wp7c order: and the solve never lowers the lb zone");
        // the wrong order (fill, then zone_input) loses the rewrite: this pins why the order matters
        fx_init(&x, 3, f0_needing(c6, 6.25));
        for (int z = 0; z < 3; z++) {
            witness_rec_tc_zone_fill(&r, &o, z, p[z], &x.z[z], &x.tz[z]);
            witness_rec_zone_input(&r, z, true, p[z], 0, 0.0, &x.z[z]);
        }
        TEST_CHECK(!x.z[2].observed, "wp7c order contrast: zone_input after the fill overwrites the rewritten observed flag");
    }

    // zones_differ: nothing flagged, nothing rewritten, nothing odd
    wp7c_record(&r);
    f[0] = wp7c_bent(0.0); f[1] = wp7c_bent(14.0);
    const witness_inference_t *p2[WITNESS_REC_ZONES] = {&f[0], &f[1], NULL, NULL};
    fx_init(&x, 3, f0_needing(c6, 6.25));
    wp7c_fill(&r, &x, p2);
    TEST_CHECK(!x.tz[0].odd && !x.tz[1].odd && !x.tz[0].ahead && !x.tz[1].ahead && x.tz[0].step_c == 0.0f && x.tz[1].step_c == 0.0f, "wp7c: zones_differ names nobody: no odd, ahead or step");
}

void run_test_witness_trim(void)
{
    TEST_SECTION("witness_trim");
    test_check_bounds();
    test_gain_spread();
    test_solve_pins();
    test_diff();
    test_wp2e();
    test_wp2h();
    test_decision68();
    test_wp7c_caller_duties_hold();
}
