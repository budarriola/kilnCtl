// witness_tc tests (docs/WITNESS_CONE_PLAN.md sec 7.2): the "check its thermocouple" detection.
#include "test_common.h"
#include <math.h>
#include <string.h>
#include "../drivers/control/witness_tc.h"

static witness_tc_zone_in_t bent(double dt)
{
    witness_tc_zone_in_t z;
    memset(&z, 0, sizeof z);
    z.kind = WITNESS_TC_BENT;
    z.dt = dt;
    return z;
}
static witness_tc_zone_in_t upright(double dt_lo)
{
    witness_tc_zone_in_t z = bent(dt_lo);
    z.kind = WITNESS_TC_UPRIGHT_LB;
    return z;
}
static witness_tc_zone_in_t none(void)
{
    witness_tc_zone_in_t z;
    memset(&z, 0, sizeof z);
    return z;
}
static witness_tc_zone_in_t learned(double l, int n)
{
    witness_tc_zone_in_t z = none();
    z.has_learned = n > 0;
    z.l_z = l;
    z.n_z = n;
    return z;
}

void run_test_witness_tc(void)
{
    TEST_SECTION("witness_tc");
    witness_tc_out_t o;
    const double TH = 10.0;
    {
        const double v[4] = {4, 1, 3, 2};
        TEST_CHECK_NEAR(witness_tc_median(v, 4), 2.5, 1e-12, "median of an even count is the mean of the middle two");
        TEST_CHECK_NEAR(witness_tc_median(v, 3), 3.0, 1e-12, "median of {4,1,3}");
        TEST_CHECK(isnan(witness_tc_median(v, 0)), "median of nothing is NaN");
        TEST_CHECK(isnan(witness_tc_median(v, 9)), "median of more than the zone cap is NaN");
    }
    // Offset rule, behind: the threshold is inclusive.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(10.0), bent(0.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && o.reason[1] == WITNESS_TC_REASON_BEHIND, "excess exactly TH flags the zone as BEHIND");
        TEST_CHECK_NEAR(o.excess_behind_c[1], 10.0, 1e-9, "excess reported");
        z[1].dt = 9.9;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u && !o.zones_differ, "excess just under TH does not flag");
    }
    // Ahead (a low reader): the faulty zone is named, its two healthy neighbours are not.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(-25.0), bent(0.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && o.reason[1] == WITNESS_TC_REASON_AHEAD, "a zone 25 C below its two neighbours is AHEAD, the neighbours are not flagged");
        TEST_CHECK_NEAR(o.excess_ahead_c[1], 25.0, 1e-9, "ahead excess is a positive magnitude");
        z[1].dt = -10.0;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u, "ahead threshold is inclusive");
        z[1].dt = -9.9;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "ahead just under TH does not flag");
    }
    // The median includes the zone itself: {0, 24, 30} has median 24, so nobody is 10 C from it.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(24.0), bent(30.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(!(o.mask & 4u), "zone 2 (30) is only 6 C above the median 24: not flagged");
        TEST_CHECK(o.mask == 1u && o.reason[0] == WITNESS_TC_REASON_AHEAD, "zone 0 (0) is 24 C below the median: ahead");
    }
    // Two bending zones: no reference, no zone is named.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(30.0), none()};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u && o.zones_differ && fabs(o.differ_c - 30.0) < 1e-9, "two zones 30 C apart: zones_differ, nobody named");
        z[1].dt = 5.0;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u && !o.zones_differ, "two zones close together: nothing");
        z[1] = none();
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u && !o.zones_differ, "one bending zone: nothing to compare");
    }
    // Unobserved zones are not comparators.
    {
        witness_tc_zone_in_t z[4] = {bent(0.0), bent(30.0), bent(0.0), none()};
        witness_tc_suspect(z, 4, TH, &o);
        TEST_CHECK(o.mask == 2u, "an unobserved fourth zone is ignored");
    }
    // All-Upright rule (behind, a lower bound), floor TH/2.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), upright(14.0), bent(2.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK((o.mask & 2u) && (o.reason[1] & WITNESS_TC_REASON_UPRIGHT_LB), "all-Upright beside bending sets is flagged");
        TEST_CHECK_NEAR(o.excess_behind_c[1], 12.0, 1e-9, "its excess is the lower bound over the largest bending offset");
        z[1].dt = 7.0; // 5 above the largest bending offset 2: exactly the floor
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && fabs(o.excess_behind_c[1] - 5.0) < 1e-9, "UPRIGHT floor TH/2 is inclusive and excess stays > 0");
        z[1].dt = 6.9;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "an all-Upright set under the TH/2 floor is not flagged (no zero-excess flag)");
        {
            witness_tc_zone_in_t one[3] = {upright(40.0), bent(0.0), none()};
            witness_tc_suspect(one, 3, TH, &o);
            TEST_CHECK(o.mask == 0u, "a lone bending zone is no reference for an all-Upright set");
            witness_tc_zone_in_t lo[3] = {upright(8.5), bent(-19.0), upright(8.5)};
            witness_tc_suspect(lo, 3, TH, &o);
            TEST_CHECK(o.mask == 2u && o.reason[1] == WITNESS_TC_REASON_AHEAD && fabs(o.excess_ahead_c[1] - 27.5) < 1e-9,
                       "a lone low-reading bending zone beside two Upright zones is AHEAD against the lower-bound median; the Upright zones are not flagged");
            witness_tc_zone_in_t mix[3] = {bent(-25.0), bent(0.0), upright(6.0)};
            witness_tc_suspect(mix, 3, TH, &o);
            TEST_CHECK(o.reason[0] == WITNESS_TC_REASON_AHEAD && fabs(o.excess_ahead_c[0] - 25.0) < 1e-9 && !(o.reason[1]),
                       "A -25 and B 0 bending, C Upright at lower bound 6: A is AHEAD against the lower-bound median 0");
            witness_tc_zone_in_t mix2[3] = {bent(-5.0), bent(0.0), upright(6.0)};
            witness_tc_suspect(mix2, 3, TH, &o);
            TEST_CHECK(o.reason[0] == 0u && o.reason[1] == 0u, "-5 against the lower-bound median 0 is under TH");
        }
        z[0] = upright(0.0);
        z[1] = upright(0.0);
        z[2] = upright(0.0);
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "every set Upright: nobody bends, nobody is flagged");
    }
    // A set past the 50 C hard limit still warns (the caller passes dt_new / the finite end of an IMPLAUSIBLE result).
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(60.0), bent(0.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && fabs(o.excess_behind_c[1] - 60.0) < 1e-9, "a 60 C zone is flagged with its full excess");
        z[1] = upright(55.0);
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && (o.reason[1] & WITNESS_TC_REASON_UPRIGHT_LB), "an all-Upright 55 C lower bound is flagged");
    }
    // Learned rule: needs three zones with a learned offset and n_z >= 2 on the flagged one.
    {
        witness_tc_zone_in_t z[3] = {learned(0.0, 3), learned(12.0, 2), learned(1.0, 3)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK((o.mask & 2u) && (o.reason[1] & WITNESS_TC_REASON_LEARNED_BEHIND), "learned L over the median by >= TH, n_z 2");
        TEST_CHECK_NEAR(o.excess_behind_c[1], 11.0, 1e-9, "learned excess is over the all-zone median 1");
        z[1].n_z = 1;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "n_z = 1 is not enough for the learned rule");
        z[1].n_z = 2;
        z[1].l_z = 10.9;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "learned excess 9.9 is under TH");
        z[1].l_z = 11.0;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u, "learned excess exactly 10 flags");
        z[1].l_z = -12.0;
        z[0].l_z = 0.0;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && (o.reason[1] & WITNESS_TC_REASON_LEARNED_AHEAD), "a learned offset well below the others is AHEAD");
        z[2] = none();
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "only two zones with a learned offset: nobody is named");
    }
    // Reasons combine; degenerate inputs are harmless.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(25.0), bent(0.0)};
        for (int i = 0; i < 3; i++) {
            z[i].has_learned = true;
            z[i].n_z = 3;
        }
        z[1].l_z = 20.0;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.reason[1] == (WITNESS_TC_REASON_BEHIND | WITNESS_TC_REASON_LEARNED_BEHIND), "both reasons set");
        TEST_CHECK_NEAR(o.excess_behind_c[1], 25.0, 1e-9, "the larger excess is reported");
        witness_tc_suspect(z, 1, TH, &o);
        TEST_CHECK(o.mask == 0u, "one zone: nothing to compare");
        witness_tc_suspect(NULL, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "NULL input is harmless");
        witness_tc_suspect(z, 3, TH, NULL);
        TEST_CHECK(1, "NULL output is harmless");
    }
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(NAN), bent(0.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u && !o.zones_differ, "a NaN offset is ignored (two finite zones close together)");
        z[1].dt = INFINITY;
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "an infinite offset is ignored");
        z[1] = learned(NAN, 3);
        z[0] = learned(0.0, 3);
        z[2] = learned(0.0, 3);
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 0u, "a NaN learned offset is ignored");
    }
    {
        // n above the cap is clamped to 8: zone 9 can never be named and bit 9 is never set.
        witness_tc_zone_in_t z[10];
        for (int i = 0; i < 10; i++) z[i] = bent(0.0);
        z[9] = bent(50.0);
        z[3] = bent(40.0);
        witness_tc_suspect(z, 10, TH, &o);
        TEST_CHECK((o.mask & ~0xFFu) == 0u && (o.mask & (1u << 3)), "n > 8 is clamped: only zones 0..7 are considered");
    }
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(30.0), bent(0.0)};
        witness_tc_suspect(z, 3, 0.0, &o);
        TEST_CHECK(o.mask == 0u && !o.zones_differ, "TH 0 flags nothing");
        witness_tc_suspect(z, 3, -5.0, &o);
        TEST_CHECK(o.mask == 0u, "a negative TH flags nothing");
        witness_tc_suspect(z, 3, NAN, &o);
        TEST_CHECK(o.mask == 0u, "a NaN TH flags nothing");
    }
    {
        witness_tc_zone_in_t z[4] = {bent(0.0), bent(0.0), bent(20.0), bent(20.0)};
        witness_tc_suspect(z, 4, TH, &o);
        TEST_CHECK(o.mask == 0u && o.zones_differ && fabs(o.differ_c - 20.0) < 1e-9, "an even split {0,0,20,20}: no zone named, zones_differ with the spread");
        z[3].dt = 0.0;
        witness_tc_suspect(z, 4, TH, &o);
        TEST_CHECK(o.mask == 4u && !o.zones_differ, "one odd zone of four is named");
    }
    // Decision 68 (min2): the latch takes BEHIND / UPRIGHT_LB only, never AHEAD; step lag takes any of the three; zones_differ withdraws both.
    {
        witness_tc_zone_in_t z[3] = {bent(0.0), bent(-25.0), bent(0.0)};
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(o.mask == 2u && (o.reason[1] & WITNESS_TC_REASON_AHEAD), "68 fixture: the low reader is flagged AHEAD");
        TEST_CHECK(witness_tc_behind_mask(&o) == 0u, "68: an AHEAD flag never latches (never triggers odd)");
        double lag = 0.0;
        TEST_CHECK(witness_tc_step_lag(&o, 1, &lag) && fabs(lag - 25.0) < 1e-9, "68 d: an AHEAD zone gets the wider step, lag = its ahead excess");
        TEST_CHECK(!witness_tc_step_lag(&o, 0, &lag), "68 d: an unflagged zone has no step lag");
        witness_tc_zone_in_t b[3] = {bent(0.0), bent(18.0), bent(0.0)};
        witness_tc_suspect(b, 3, TH, &o);
        TEST_CHECK(witness_tc_behind_mask(&o) == 2u, "68: a BEHIND flag latches");
        TEST_CHECK(witness_tc_step_lag(&o, 1, &lag) && fabs(lag - 18.0) < 1e-9, "68 d: lag of a BEHIND zone");
        witness_tc_zone_in_t u[3] = {bent(0.0), bent(1.0), upright(16.0)};
        witness_tc_suspect(u, 3, TH, &o);
        TEST_CHECK((o.reason[2] & WITNESS_TC_REASON_UPRIGHT_LB) && (witness_tc_behind_mask(&o) & 4u), "68: an UPRIGHT_LB flag latches");
        o.zones_differ = true; // whatever the reasons, a look that names nobody withdraws every decision
        TEST_CHECK(witness_tc_behind_mask(&o) == 0u && !witness_tc_step_lag(&o, 2, &lag), "68: zones_differ withdraws the latch and the step");
        TEST_CHECK(!witness_tc_lb_driver(&o, 2), "68 e2: zones_differ withdraws the lower-bound driver");
        witness_tc_suspect(u, 3, TH, &o);
        TEST_CHECK(witness_tc_lb_driver(&o, 2) && !witness_tc_lb_driver(&o, 0), "68 e2: lb_driver names only the UPRIGHT_LB zone");
        witness_tc_suspect(z, 3, TH, &o);
        TEST_CHECK(witness_tc_ahead(&o, 1) && !witness_tc_ahead(&o, 0), "68 M1: witness_tc_ahead names only the AHEAD zone");
        o.zones_differ = true;
        TEST_CHECK(!witness_tc_ahead(&o, 1), "68 M1: zones_differ withdraws the ahead flag");
    }
}
