// WP2d tests (docs/WITNESS_CONE_PLAN.md sec 9.1 "hot start", sec 3.6): hot_start decision, unanchored
// state, t_x anchoring against a real estimator run that missed history, anchoring-only apply, caps for
// unanchored zones.
#include "test_common.h"
#include "../drivers/control/cone_table.h"
#include "../drivers/control/heatwork_estimator.h"
#include "../drivers/control/witness_cone.h"
#include "../drivers/control/witness_hotstart.h"

#include <math.h>
#include <string.h>

static int hidx(const char *label)
{
    for (int i = 0; i < cone_table_count(); i++)
        if (strcmp(cone_table_get(i)->cone_label, label) == 0) return i;
    return -1;
}

static void test_decide(void)
{
    const float cold[2] = {25.0f, 399.9f}, hot[2] = {25.0f, 400.5f}, nan2[2] = {NAN, NAN};
    TEST_CHECK(!witness_hot_start_decide(false, false, false, cold, 2), "hot start: cold run is not hot");
    TEST_CHECK(witness_hot_start_decide(true, false, false, cold, 2), "hot start: warm_started alone");
    TEST_CHECK(witness_hot_start_decide(false, true, false, cold, 2), "hot start: live-edit working copy alone");
    TEST_CHECK(witness_hot_start_decide(false, false, false, hot, 2), "hot start: a zone above 400 C alone");
    TEST_CHECK(!witness_hot_start_decide(false, false, false, nan2, 2), "hot start: no valid reading is not hot");
    TEST_CHECK(!witness_hot_start_decide(false, false, false, NULL, 0), "hot start: no readings, no flags");
    TEST_CHECK(witness_hot_start_decide(true, false, false, nan2, 2), "hot start: restart (warm_started) unanchored even without readings");
    TEST_CHECK(witness_hot_start_decide(false, false, true, cold, 2), "hot start: previous firing unfinished (restart) alone");
    TEST_CHECK(witness_anchor_state(false, false) == WITNESS_ANCHOR_NA, "anchor state: not hot -> n/a");
    TEST_CHECK(witness_anchor_state(true, false) == WITNESS_UNANCHORED, "anchor state: hot, not anchored");
    TEST_CHECK(witness_anchor_state(true, true) == WITNESS_ANCHORED, "anchor state: hot, anchored");
    TEST_CHECK(witness_set_may_correct(WITNESS_ANCHOR_NA) && witness_set_may_correct(WITNESS_ANCHORED) &&
                   !witness_set_may_correct(WITNESS_UNANCHORED),
               "hot-start gate: no correction before anchoring");
}

static void run_ramp(heatwork_state_t *h, double t0, double t1, double rate_c_hr)
{
    const float dt = 10.0f;
    for (double t = t0; t < t1; t += rate_c_hr * dt / 3600.0) heatwork_accumulate(h, (float)t, true, dt, true);
}

static void test_anchor(void)
{
    const int c5 = hidx("5"), c6 = hidx("6"), c7 = hidx("7");
    heatwork_state_t full, part;
    heatwork_reset(&full);
    heatwork_reset(&part);
    run_ramp(&full, 20.0, 1222.0, 60.0);
    run_ramp(&part, 1100.0, 1222.0, 60.0); // started hot: missed 20..1100
    TEST_CHECK(part.f[c5] < full.f[c5], "anchoring: the hot-started estimate misses heat work");
    const int cones[3] = {c5, c6, c7};
    witness_cone_fit_t fit[3];
    witness_state_t st[3];
    double ff[3];
    for (int i = 0; i < 3; i++) {
        fit[i] = (witness_cone_fit_t){cones[i], part.f[cones[i]], part.s[cones[i]]};
        ff[i] = full.f[cones[i]];
    }
    witness_set_states(ff, st, NULL); // what the user sees in the kiln = the true (full-history) states
    witness_tx_result_t r;
    witness_anchor_solve(fit, st, 0.0, 1222.0, &r);
    TEST_CHECK(r.status == WITNESS_TX_OK, "anchoring: solves on a bent set");
    TEST_CHECK(r.tx_min >= r.tx_lo_min - 1e-9 && r.tx_min <= r.tx_hi_min + 1e-9 && r.tx_min >= 0.0,
               "anchoring: t_x inside its interval");
    // Anchored F reproduces the observed states.
    double fa[3];
    for (int i = 0; i < 3; i++) {
        double f = fit[i].f, s = fit[i].s;
        TEST_CHECK(witness_anchor_add(cones[i], r.tx_min, 1222.0, &f, &s), "anchoring: add ok");
        fa[i] = f;
    }
    witness_state_t sa[3];
    witness_set_states(fa, sa, NULL);
    TEST_CHECK(sa[0] == st[0] && sa[1] == st[1] && sa[2] == st[2], "anchoring: anchored F gives the observed states");
    TEST_CHECK(fa[0] > fit[0].f, "anchoring: anchored F is higher than the unanchored estimate");
    printf("  anchor pin: t_x %.3f min in [%.3f, %.3f]\n", r.tx_min, r.tx_lo_min, r.tx_hi_min);

    // Exact pin: one cone Down only at 1100 C isothermal: F += k*tx. S added consistently.
    double f0 = 0.1, s0 = 0.0, f1 = f0, s1 = s0;
    witness_anchor_add(c6, 60.0, 1100.0, &f1, &s1);
    const double e = HEATWORK_KINETICS[c6].e_j_mol, tk = 1100.0 + HEATWORK_C_TO_K;
    const double k = exp(HEATWORK_KINETICS[c6].ln_a_per_hr - e / (HEATWORK_R_J_MOL_K * tk));
    TEST_CHECK_NEAR(f1 - f0, k, k * 1e-9, "t_x pin: F += k_c(T)*t_x (1 h)");
    TEST_CHECK_NEAR(s1 - s0, k * e / (HEATWORK_R_J_MOL_K * tk * tk), 1e-12 + k * 1e-9, "t_x pin: S += k*E/(R T^2)*t_x");
    double fz = 0.1, sz = 0.2;
    TEST_CHECK(!witness_anchor_add(-1, 1.0, 1000.0, &fz, &sz) && !witness_anchor_add(c6, -1.0, 1000.0, &fz, &sz) &&
                   !witness_anchor_add(c6, 1.0, 0.0, &fz, &sz) && fz == 0.1 && sz == 0.2,
               "t_x: bad input leaves F and S unchanged");

    // All Upright: bounded only from above -> stays unanchored.
    const witness_state_t up[3] = {WITNESS_UPRIGHT, WITNESS_UPRIGHT, WITNESS_UPRIGHT};
    witness_anchor_solve(fit, up, 0.0, 1222.0, &r);
    TEST_CHECK(r.status == WITNESS_TX_LOOK_AGAIN && r.tx_min == 0.0, "anchoring: all Upright -> look again, unanchored");
    // Order violation and a contradiction (cone 5 Upright while a hotter cone is Down is an order error).
    const witness_state_t bad[3] = {WITNESS_UPRIGHT, WITNESS_DOWN, WITNESS_UPRIGHT};
    witness_anchor_solve(fit, bad, 0.0, 1222.0, &r);
    TEST_CHECK(r.status == WITNESS_TX_ORDER, "anchoring: crossed order is its own result (400 order)");
    // Unreachable Down at a cold mean temperature: no t_x fits.
    const witness_state_t down3[3] = {WITNESS_DOWN, WITNESS_DOWN, WITNESS_DOWN};
    witness_cone_fit_t cold[3] = {{c5, 0.0, 0.0}, {c6, 0.0, 0.0}, {c7, 0.0, 0.0}};
    witness_anchor_solve(cold, down3, 0.0, 450.0, &r);
    TEST_CHECK(r.status == WITNESS_TX_CONTRADICTION, "anchoring: unreachable at this temperature is refused");
    // Down/Down/Down at a hot mean: half-open interval -> finite (lower) end.
    witness_anchor_solve(cold, down3, 0.0, 1222.0, &r);
    TEST_CHECK(r.status == WITNESS_TX_OK && !isfinite(r.tx_hi_min) && r.tx_min == r.tx_lo_min,
               "anchoring: half-open takes the finite end");

    // Independent hand pin: F = S = 0 at mean T so T_e = T. One cone (cone 6) x3, all HALF: lo reaches
    // F = 0.70 at d = -1.5, hi reaches F = 1.00 at d = +1.5; F(tx, d) = k*(tx/60)*g(d),
    // g(d) = exp(-(E/R)(1/(T-d) - 1/T)). t_x = midpoint of the two.
    {
        const double tc = 1100.0, tkk = tc + 273.15, ee = HEATWORK_KINETICS[c6].e_j_mol;
        const double kk = exp(HEATWORK_KINETICS[c6].ln_a_per_hr - ee / (8.314 * tkk));
        const double glo = exp(-(ee / 8.314) * (1.0 / (tkk + 1.5) - 1.0 / tkk));
        const double ghi = exp(-(ee / 8.314) * (1.0 / (tkk - 1.5) - 1.0 / tkk));
        const double lo_exp = 60.0 * 0.70 / (kk * glo), hi_exp = 60.0 * 1.00 / (kk * ghi);
        const witness_cone_fit_t z3[3] = {{c6, 0.0, 0.0}, {c6, 0.0, 0.0}, {c6, 0.0, 0.0}};
        const witness_state_t half3[3] = {WITNESS_HALF, WITNESS_HALF, WITNESS_HALF};
        witness_tx_result_t rp;
        witness_anchor_solve(z3, half3, 0.0, tc, &rp);
        TEST_CHECK(rp.status == WITNESS_TX_OK, "t_x solve pin: status OK");
        TEST_CHECK_NEAR(rp.tx_lo_min, lo_exp, lo_exp * 1e-4, "t_x solve pin: lower end");
        TEST_CHECK_NEAR(rp.tx_hi_min, hi_exp, hi_exp * 1e-4, "t_x solve pin: upper end");
        TEST_CHECK_NEAR(rp.tx_min, 0.5 * (lo_exp + hi_exp), 0.5 * (lo_exp + hi_exp) * 1e-4, "t_x solve pin: midpoint");
    }
    // Offset in use shifts t_x (cones colder -> more missing history needed).
    witness_tx_result_t r0, r20;
    witness_anchor_solve(fit, st, 0.0, 1222.0, &r0);
    witness_anchor_solve(fit, st, 20.0, 1222.0, &r20);
    TEST_CHECK(r0.status == WITNESS_TX_OK && r20.status == WITNESS_TX_OK && r20.tx_min >= r0.tx_min,
               "anchoring: a positive offset in use needs at least as much t_x");
}

static void test_apply_gate(void)
{
    const bool in_a[3] = {true, false, false}, anch_no[3] = {false, false, false}, anch_a[3] = {true, false, false};
    const bool in_both[3] = {true, true, false}, anch_one[3] = {true, false, false};
    const bool drv_a[3] = {true, false, false}, drv_ab[3] = {true, true, false};
    witness_apply_gate_t g = witness_apply_gate(false, 3, in_a, anch_no, drv_a);
    TEST_CHECK(!g.anchoring_only && g.allow_hold_change && g.allow_trim && g.allow_learn && !g.preview_record_first,
               "apply gate: not a hot start is a normal apply");
    g = witness_apply_gate(true, 3, in_a, anch_no, drv_a);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change && !g.allow_trim && !g.allow_learn && g.preview_record_first,
               "apply gate: unanchored set -> anchoring-only, nothing else");
    g = witness_apply_gate(true, 3, in_a, anch_a, drv_a);
    TEST_CHECK(!g.anchoring_only && g.allow_hold_change && g.allow_learn, "apply gate: anchored set corrects normally");
    g = witness_apply_gate(true, 3, in_both, anch_one, drv_ab);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change && !g.allow_trim && !g.allow_learn,
               "apply gate: anchoring one set never also corrects the other (anchored) set");
    // M1: request names only the anchored set, but an unanchored set drives the correction.
    g = witness_apply_gate(true, 3, in_a, anch_a, drv_ab);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change && !g.allow_trim && !g.allow_learn,
               "apply gate: an unanchored driving set makes the apply anchoring-only");
    // M2: fail closed on a hot start.
    g = witness_apply_gate(true, 3, NULL, anch_a, drv_a);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change, "apply gate: NULL in_request fails closed");
    g = witness_apply_gate(true, 3, in_a, NULL, drv_a);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change, "apply gate: NULL anchored fails closed");
    g = witness_apply_gate(true, 3, in_a, anch_a, NULL);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change, "apply gate: NULL drives fails closed");
    g = witness_apply_gate(true, 0, in_a, anch_a, drv_a);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change, "apply gate: n = 0 fails closed");
    g = witness_apply_gate(true, -1, in_a, anch_a, drv_a);
    TEST_CHECK(g.anchoring_only && !g.allow_hold_change, "apply gate: n < 0 fails closed");
}

static void test_caps(void)
{
    const bool an[3] = {true, true, false};
    const double tx[3] = {12.0, 30.0, 0.0};
    TEST_CHECK_NEAR(witness_cap_tx_min(true, true, 12.0, 3, an, tx), 12.0, 1e-12, "caps: anchored zone uses its own t_x");
    TEST_CHECK_NEAR(witness_cap_tx_min(true, false, 0.0, 3, an, tx), 30.0, 1e-12, "caps: unanchored zone gets the largest anchored t_x");
    const bool none[3] = {false, false, false};
    TEST_CHECK(isnan(witness_cap_tx_min(true, false, 0.0, 3, none, tx)), "caps: hot start, nothing anchored -> NaN (refuse lengthening)");
    TEST_CHECK(witness_cap_tx_min(false, false, 0.0, 3, none, tx) == 0.0, "caps: not a hot start, no extra");
    // Only tightens: the guard cone's F with the extra t_x is never lower.
    const int c7 = hidx("7");
    double f = 0.3, s = 0.5;
    const double f0 = f;
    witness_anchor_add(c7, witness_cap_tx_min(true, false, 0.0, 3, an, tx), 1200.0, &f, &s);
    TEST_CHECK(f >= f0, "caps: unanchored zone's cap only tightens");
}

void run_test_witness_hotstart(void)
{
    TEST_SECTION("witness_hotstart");
    test_decide();
    test_anchor();
    test_apply_gate();
    test_caps();
}
