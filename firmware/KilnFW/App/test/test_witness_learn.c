// WP2b tests (docs/WITNESS_CONE_PLAN.md sec 9.1 learning): the sec 7.1 update rule.
#include "test_common.h"
#include <math.h>
#include "../drivers/control/witness_cone.h"
#include "../drivers/control/witness_learn.h"

static witness_learn_out_t run(float l0, float lc, float d, bool ramp, bool big, bool first, int n)
{
    witness_learn_in_t in = {l0, lc, d, ramp, big, first, n};
    witness_learn_out_t o;
    witness_learn_step(&in, &o);
    return o;
}

void run_test_witness_learn(void)
{
    TEST_SECTION("witness_learn");
    witness_learn_out_t o;

    o = run(0, 0, 2.0f, false, false, true, 0);
    TEST_CHECK_NEAR(o.l_new, 2.0f, 1e-4, "small hold step taken whole");
    TEST_CHECK(o.changed && !o.exceeds_soft && !o.far && o.n_new == 1, "small step: changed, no confirm, n 1");
    TEST_CHECK_NEAR(o.undo_value, 0.0f, 1e-6, "undo value is the pre-change value");

    o = run(0, 0, 9.0f, false, false, true, 0);
    TEST_CHECK_NEAR(o.l_new, 3.0f, 1e-4, "hold step limited to 3 C");
    TEST_CHECK(o.exceeds_soft, "9 C asks for the soft-limit confirm");
    o = run(0, 0, 9.0f, false, true, true, 0);
    TEST_CHECK_NEAR(o.l_new, 9.0f, 1e-4, "learn_big lifts the step limit");
    o = run(0, 0, -9.0f, false, false, true, 0);
    TEST_CHECK_NEAR(o.l_new, -3.0f, 1e-4, "negative step limited to -3 C");

    o = run(0, 0, 9.0f, true, false, true, 0);
    TEST_CHECK_NEAR(o.l_new, 1.5f, 1e-4, "ramp-time step limited to 1.5 C");
    o = run(0, 0, 2.0f, true, false, true, 0);
    TEST_CHECK_NEAR(o.l_new, 1.5f, 1e-4, "ramp-time 2 C limited to 1.5 C");
    TEST_CHECK(o.exceeds_soft, "ramp-time 2 C exceeds the ramp soft step");

    o = run(24.0f, 24.0f, 40.0f, false, false, false, 3);
    TEST_CHECK_NEAR(o.l_new, 25.0f, 1e-4, "total limited to 25 C");
    o = run(24.0f, 24.0f, 40.0f, false, true, false, 3);
    TEST_CHECK_NEAR(o.l_new, 40.0f, 1e-4, "learn_big lifts the 25 C total");
    o = run(40.0f, 40.0f, 45.0f, false, false, false, 3);
    TEST_CHECK_NEAR(o.l_new, 40.0f, 1e-4, "beyond 25 C already: soft cannot move further out");

    o = run(48.0f, 48.0f, 80.0f, false, true, false, 3);
    TEST_CHECK_NEAR(o.l_new, 50.0f, 1e-4, "hard limit 50 C even with learn_big");
    o = run(-48.0f, -48.0f, -80.0f, false, true, false, 3);
    TEST_CHECK_NEAR(o.l_new, -50.0f, 1e-4, "hard limit -50 C even with learn_big");

    // Ten-applies pin: the caller feeds back L_z each time; L_z0 stays 0. Exactly one step.
    float lc = 0.0f;
    for (int i = 0; i < 10; i++) {
        o = run(0.0f, lc, 9.0f, false, false, i == 0, i == 0 ? 0 : 1);
        lc = o.l_new;
    }
    TEST_CHECK_NEAR(lc, 3.0f, 1e-4, "ten identical applies move L_z exactly one step");
    TEST_CHECK(o.n_new == 1, "n_z counted once per firing");
    o = run(0.0f, 3.0f, 9.0f, false, false, false, 1);
    TEST_CHECK(!o.changed, "repeat apply is a no-op");

    // Decision 48: the midpoint target is still soft-step bounded. [10, 20] and [-5, 12] intersect in [10, 12]: 11.
    {
        const double lo2[2] = {10.0, -5.0}, hi2[2] = {20.0, 12.0};
        const float d = (float)witness_learn_target_from_intervals(lo2, hi2, 2, 0.0);
        TEST_CHECK_NEAR(d, 11.0f, 1e-4, "decision 48: learning target 11 (intersection midpoint)");
        o = run(0, 0, d, false, false, true, 0);
        TEST_CHECK_NEAR(o.l_new, 3.0f, 1e-4, "decision 48: midpoint 11 is soft-step limited to 3 C");
        TEST_CHECK(o.exceeds_soft, "decision 48: the soft step asks for the confirm");
        o = run(0, 0, d, false, true, true, 0);
        TEST_CHECK_NEAR(o.l_new, 11.0f, 1e-4, "decision 48: learn_big takes the midpoint 11");
    }

    o = run(0, 0, 0.0f, false, false, true, 0);
    TEST_CHECK(!o.changed && o.n_new == 1, "D equal to L: no change");

    o = run(0, 5.0f, 21.0f, false, false, false, 2);
    TEST_CHECK(o.far, "far: |D-L| 16 > 15 with n 2");
    o = run(0, 5.0f, 21.0f, false, false, false, 1);
    TEST_CHECK(!o.far, "not far with n < 2");
    o = run(0, 5.0f, 20.0f, false, false, false, 5);
    TEST_CHECK(!o.far, "not far at exactly 15");
    o = run(0, 3.0f, 2.0f, false, false, false, 1);
    TEST_CHECK_NEAR(o.l_new, 2.0f, 1e-4, "step from L_z0, not L_z: D 2 from L_z0 0 gives 2 even with L_z 3");
    o = run(0, 3.0f, -9.0f, false, false, false, 1);
    TEST_CHECK_NEAR(o.l_new, -3.0f, 1e-4, "step from L_z0: D -9 gives -3");
    TEST_CHECK_NEAR(o.undo_value, 3.0f, 1e-6, "undo value is L_z before the change (not L_z0)");
    o = run(-24.0f, -24.0f, -40.0f, false, false, false, 3);
    TEST_CHECK_NEAR(o.l_new, -25.0f, 1e-4, "negative total limited to -25 C");
    o = run(24.0f, 24.0f, 40.0f, false, false, false, 3);
    TEST_CHECK(o.exceeds_soft, "exceeds_soft from the 25 C total alone (step 1 C only)");
    o = run(40.0f, 40.0f, 30.0f, false, false, false, 3);
    TEST_CHECK_NEAR(o.l_new, 37.0f, 1e-4, "inward move past 25 C steps 3 C");
    TEST_CHECK(o.exceeds_soft, "inward move past 25 C asks for the confirm");
    o = run(0, 0, NAN, false, true, true, 2);
    TEST_CHECK(!o.changed && !o.exceeds_soft && o.l_new == 0.0f && o.n_new == 2, "NaN D: no change");
    o = run(NAN, 4.0f, 9.0f, false, true, true, 2);
    TEST_CHECK(!o.changed && o.l_new == 4.0f && !o.exceeds_soft, "NaN L_z0: l_new = l_cur");

    // M2: a look_again observation hands NaN as D: no change, even when an earlier step moved L_z off L_z0.
    o = run(0.0f, -3.0f, NAN, false, false, false, 2);
    TEST_CHECK(!o.changed && o.l_new == -3.0f && o.n_new == 2, "M2: NaN D (look_again) keeps an earlier step of this firing");
    {   // NaN or inverted intervals never move D off L_z0
        double lo[1] = {NAN}, hi[1] = {5.0};
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 2.0), 2.0, 1e-12, "M2: a NaN interval yields L_z0");
        lo[0] = 9.0; hi[0] = 5.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 2.0), 2.0, 1e-12, "C6: an inverted interval (lo > hi) yields L_z0");
        double lo2[2] = {10.0, 9.0}, hi2[2] = {20.0, 3.0};
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo2, hi2, 2, 2.0), 2.0, 1e-12, "C6: an inverted latest interval is not used (L_z0)");
    }
    // WP2e C6: learning target D from the intersection of this firing's widened intervals (hand values).
    {
        const double INF = INFINITY;
        double lo[3], hi[3];
        lo[0] = 10.0; hi[0] = 20.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 0.0), 15.0, 1e-12, "C6: one interval [10, 20], L_z0 0: the midpoint 15");
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 17.0), 15.0, 1e-12, "decision 48: L_z0 17 inside [10, 20] still gets the midpoint 15");
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 12.0), 15.0, 1e-12, "decision 48: one interval containing L_z0 12: the midpoint 15 (was L_z0)");
        TEST_CHECK_NEAR(witness_learn_target_interval(10.0, 20.0, 0.0), 15.0, 1e-12, "C6: the single-interval rule is the 4.3 rule");
        lo[0] = 10.0; hi[0] = INF;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 0.0), 10.0, 1e-12, "C6: half-open [10, inf): the finite end");
        lo[0] = -INF; hi[0] = 5.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 1, 8.0), 5.0, 1e-12, "C6: half-open (-inf, 5]: the finite end");
        // Two observations: the latest [-5, 12] contains L_z0 = 0, the intersection [10, 12] does not: D = 11, not 0.
        lo[0] = 10.0; hi[0] = 20.0;
        lo[1] = -5.0; hi[1] = 12.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 2, 0.0), 11.0, 1e-12,
                        "C6: intersection [10, 12] excludes L_z0 0 though the latest interval contains it: D 11, not reset to L_z0");
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo + 1, hi + 1, 1, 0.0), 3.5, 1e-12,
                        "C6: control: the latest interval alone [-5, 12] gives its midpoint 3.5 (not the intersection's 11)");
        // Empty intersection: the latest interval decides.
        lo[1] = -5.0; hi[1] = 5.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 2, 0.0), 0.0, 1e-12, "C6: empty intersection: the latest interval [-5, 5] holds L_z0 0");
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 2, 8.0), 0.0, 1e-12, "C6: empty intersection: the latest interval's midpoint 0 for L_z0 8");
        // Intersection inside L_z0: L_z0. Open ends: [10, inf) and (-inf, 12] meet in [10, 12].
        lo[0] = -2.0; hi[0] = 20.0;
        lo[1] = -5.0; hi[1] = 12.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 2, 0.0), 5.0, 1e-12, "decision 48: intersection [-2, 12] holds L_z0 0: the midpoint 5");
        lo[0] = 10.0; hi[0] = INF;
        lo[1] = -INF; hi[1] = 12.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 2, 0.0), 11.0, 1e-12, "C6: half-open pair meets in [10, 12]: 11");
        lo[2] = 11.5; hi[2] = 30.0;
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 3, 0.0), 11.75, 1e-12, "C6: three observations: [11.5, 12] midpoint 11.75");
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(lo, hi, 0, 3.0), 3.0, 1e-12, "C6: no observation: L_z0");
        TEST_CHECK_NEAR(witness_learn_target_from_intervals(NULL, hi, 2, 3.0), 3.0, 1e-12, "C6: NULL input: L_z0");
    }
}
