// E3e (docs/AUTOTUNE_ALL_ZONES_PLAN.md): unit tests of the production bootstrap PI (drivers/control/autotune_boot_pi.c),
// one per rule. Own executable (pure module, no stubs). The S3 bootstrap tests (test_sim_firing_eval.c) pin the same rules
// end to end through the evaluator.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/autotune_boot_pi.h"

int g_test_failures = 0;
int g_test_count = 0;

#define AMB 20.0f

// A linear plant: the reading climbs `slope` C per 1 s tick, the relay is on for ubar_x20 ticks of every 20 (mean duty ubar_x20/20),
// so k' = slope / (ubar_x20/20). `duty` is the commanded duty reported to the module, `bad` the lock flag. Returns the OR of
// every tick's return bits; *q is the reading, advanced.
static unsigned drive(boot_pi_t *p, float *q, float slope, int ubar_x20, float duty, bool bad, int ticks)
{
    unsigned all = 0;
    for (int t = 0; t < ticks; t++) {
        const bool on = (t % 20) < ubar_x20;
        *q += slope;
        all |= boot_pi_tick(p, *q, on, duty, bad, 1.0f, AMB);
    }
    return all;
}

static void test_start_gains(void)
{
    TEST_SECTION("start: Kp_d = 1/(0.04 span), range 10 span, Ti 3600");
    TEST_CHECK_NEAR(boot_pi_start_kp(1320.0f), 1.0f / (0.04f * 1300.0f), 1e-7, "Kp_d on a 1300 C span");
    TEST_CHECK_NEAR(boot_pi_range_c(1320.0f), 13000.0f, 1e-3, "range 10 span");
    TEST_CHECK_NEAR(boot_pi_start_kp(10.0f), 1.0f / 0.04f, 1e-6, "degenerate span is 1");
    boot_pi_t p; boot_pi_init(&p, 0.0192f, 1320.0f, AMB);
    TEST_CHECK(p.kp == 0.0192f && p.ti == 3600.0f && p.k_est == 0.0f, "init: Kp_d, Ti 3600, no k'");
}

static void test_blocks_and_estimate(void)
{
    TEST_SECTION("k' from 5 min windows of 60 s blocks, first estimate at the 10th block");
    boot_pi_t p; boot_pi_init(&p, 0.5f, 1320.0f, AMB);
    float q = AMB;
    unsigned r = drive(&p, &q, 0.0005f, 20, 0.5f, false, 9 * 60);
    TEST_CHECK(p.k_est == 0.0f, "no k' before the 10th block (the 5th has no window data)");
    TEST_CHECK(p.nb == 9, "9 blocks closed");
    TEST_CHECK(r & BOOT_PI_R_BLOCK, "block bit reported");
    drive(&p, &q, 0.0005f, 20, 0.5f, false, 60);
    TEST_CHECK_NEAR(p.k_est, 0.0005f, 0.0005f * 0.03, "k' estimated at the 10th block");
}

static void test_kp_rule(void)
{
    TEST_SECTION("Kp = min(Kp_d, 1/(450 k'))");
    boot_pi_t p; boot_pi_init(&p, 0.5f, 1320.0f, AMB);
    float q = AMB;
    unsigned r = drive(&p, &q, 0.01f, 10, 0.5f, false, 600); // slope 0.01 C/s at ubar 0.5 -> k' = 0.02
    TEST_CHECK(r & BOOT_PI_R_GAINS, "gains change");
    TEST_CHECK_NEAR(p.kp, 1.0f / (450.0f * p.k_est), 1e-6, "Kp = 1/(450 k')");
    TEST_CHECK(p.kp < 0.5f, "below Kp_d");
    boot_pi_t s; boot_pi_init(&s, 0.1f, 1320.0f, AMB);
    q = AMB;
    r = drive(&s, &q, 0.0005f, 20, 0.5f, false, 600); // k' 0.0005 -> 1/(450 k') = 4.4 > Kp_d
    TEST_CHECK(s.k_est > 0.0f, "slow plant estimated");
    TEST_CHECK(s.kp == 0.1f && !(r & BOOT_PI_R_GAINS), "Kp never above Kp_d");
}

static void test_up_step(void)
{
    TEST_SECTION("one Kp step raises Kp by at most 1.5x");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    p.kp = 0.004f; // a low Kp from an earlier, faster estimate
    float q = AMB;
    unsigned r = drive(&p, &q, 0.0008f, 10, 0.5f, false, 600); // k' = 0.0016 -> target 1/(450 k') = 1.39, capped at Kp_d 0.1
    TEST_CHECK(r & BOOT_PI_R_GAINS, "gains change");
    TEST_CHECK_NEAR(p.kp, 0.004f * 1.5f, 1e-7, "up-step bound 1.5x");
}

static void test_ti_rule(void)
{
    TEST_SECTION("Ti = 3600 min(1, 0.15/k'), floor 600 s");
    boot_pi_t p; boot_pi_init(&p, 0.5f, 1320.0f, AMB);
    float q = AMB;
    drive(&p, &q, 0.1f, 10, 0.5f, false, 600); // slope 0.1 C/s at ubar 0.5: k' = 0.2
    TEST_CHECK_NEAR(p.k_est, 0.2f, 0.2f * 0.03, "k' 0.2");
    TEST_CHECK_NEAR(p.ti, 3600.0f * 0.15f / p.k_est, 1.0, "Ti = 3600 * 0.15 / k'");
    boot_pi_t f; boot_pi_init(&f, 0.5f, 1320.0f, AMB);
    q = AMB;
    drive(&f, &q, 0.1f, 1, 0.5f, false, 600); // ubar 0.05, slope 0.1: ... (k' = 2.0) -> 3600*0.075 = 270 -> floor
    TEST_CHECK(f.k_est > 1.5f, "fast plant estimated");
    TEST_CHECK_NEAR(f.ti, 600.0f, 1e-3, "Ti floor 600 s");
    boot_pi_t s; boot_pi_init(&s, 0.5f, 1320.0f, AMB);
    q = AMB;
    drive(&s, &q, 0.0005f, 20, 0.5f, false, 600);
    TEST_CHECK(s.ti == 3600.0f, "Ti stays 3600 for k' <= 0.15");
}

static void test_cold_cap(void)
{
    TEST_SECTION("cold cap 0.17 until k' exists");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    TEST_CHECK_NEAR(boot_pi_cap_duty(&p, 1.0f), 0.17f, 1e-7, "capped to 0.17");
    TEST_CHECK_NEAR(boot_pi_cap_duty(&p, 0.1f), 0.1f, 1e-7, "below the cap untouched");
    float q = AMB;
    drive(&p, &q, 0.001f, 20, 0.5f, false, 600);
    TEST_CHECK(p.k_est > 0.0f, "k' known");
    TEST_CHECK_NEAR(boot_pi_cap_duty(&p, 1.0f), 1.0f, 1e-7, "no cap once k' exists");
}

static void test_first_response(void)
{
    TEST_SECTION("E3z first-response time: own first relay-on to the first 1 C rise (measurement only)");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    // a neighbour warms the sensor before this zone's relay was ever on: not an answer
    for (int t = 0; t < 30; t++) boot_pi_tick(&p, AMB + 2.0f, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(p.resp.l_meas_s == 0.0f && p.resp.t_on_s < 0.0f, "heat before the zone's own relay-on is never an answer");
    // own relay on at tick 31 (reading AMB+2), flat for 99 ticks, then +1.2 C: response 99 s after the first on
    for (int t = 0; t < 99; t++) boot_pi_tick(&p, AMB + 2.0f + (t < 1 ? 0.0f : 0.5f), true, 0.17f, false, 1.0f, AMB);
    TEST_CHECK(p.resp.l_meas_s == 0.0f, "0.5 C is not a response");
    boot_pi_tick(&p, AMB + 3.2f, true, 0.17f, false, 1.0f, AMB);
    TEST_CHECK_NEAR(p.resp.l_meas_s, 99.0f, 1e-3, "first response = 99 s after the first own relay-on (hand-counted: on at tick 31, rise at tick 130)");
    boot_pi_tick(&p, AMB + 9.0f, true, 0.17f, false, 1.0f, AMB);
    TEST_CHECK_NEAR(p.resp.l_meas_s, 99.0f, 1e-3, "latched at the first response");
    TEST_CHECK(boot_pi_cap_duty(&p, 1.0f) == BOOT_PI_COLD_CAP, "measurement only: the cold cap is unchanged");
    // non-finite readings leave the measurement untouched
    boot_pi_resp_t n; boot_pi_resp_init(&n);
    boot_pi_resp_tick(&n, AMB, true, 1.0f);
    boot_pi_resp_tick(&n, NAN, true, 1.0f);
    boot_pi_resp_tick(&n, INFINITY, true, 1.0f);
    TEST_CHECK(n.t_s == 3.0f && n.q_on == AMB && n.l_meas_s == 0.0f, "non-finite readings are ignored but their time counts");
    boot_pi_resp_tick(&n, AMB + 1.0f, true, 1.0f);
    TEST_CHECK_NEAR(n.l_meas_s, 3.0f, 1e-6, "exactly 1 C counts; the NaN dropout seconds are included");
    // a NaN-duty tick through boot_pi_tick still advances the clock (same as the legacy path)
    boot_pi_t d; boot_pi_init(&d, 0.1f, 1320.0f, AMB);
    boot_pi_tick(&d, AMB, true, 0.17f, false, 1.0f, AMB);
    boot_pi_tick(&d, AMB, true, NAN, false, 1.0f, AMB);
    boot_pi_tick(&d, NAN, true, 0.17f, false, 1.0f, AMB);
    boot_pi_tick(&d, AMB + 1.5f, true, 0.17f, false, 1.0f, AMB);
    TEST_CHECK_NEAR(d.resp.l_meas_s, 3.0f, 1e-6, "NaN readings/duty between relay-on and the rise still count their time");
}

static void test_unwind(void)
{
    TEST_SECTION("unwind 0.3 r/k' at ramp-to-hold");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    TEST_CHECK(boot_pi_unwind(&p, 0.05f, 0.001f) == 0.0f, "nothing without k'");
    p.k_est = 0.1f;
    TEST_CHECK_NEAR(boot_pi_unwind(&p, 0.05f, 0.001f), 0.3f * 0.5f / 0.001f, 1e-2, "0.3 r/k' over ki");
    TEST_CHECK_NEAR(boot_pi_unwind(&p, -0.05f, 0.001f), 150.0f, 1e-2, "rate magnitude");
    TEST_CHECK(boot_pi_unwind(&p, 0.05f, 0.0f) == 0.0f, "nothing with ki 0");
}

static void test_excluded_blocks(void)
{
    TEST_SECTION("no k' block from saturated or locked blocks");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    float q = AMB;
    drive(&p, &q, 0.01f, 10, 1.0f, false, 900);
    TEST_CHECK(p.k_est == 0.0f && p.o_n == 0, "saturated blocks give no estimate");
    boot_pi_init(&p, 0.1f, 1320.0f, AMB); q = AMB;
    drive(&p, &q, 0.01f, 10, 0.5f, true, 900);
    TEST_CHECK(p.k_est == 0.0f && p.o_n == 0, "locked blocks give no estimate");
    boot_pi_init(&p, 0.1f, 1320.0f, AMB); q = AMB;
    drive(&p, &q, 0.01f, 10, 0.5f, false, 900);
    TEST_CHECK(p.k_est > 0.0f, "the same run unflagged estimates");
}

static void test_stop_at_100c(void)
{
    TEST_SECTION("k' blocks end 100 C above ambient");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    float q = AMB;
    drive(&p, &q, 0.03f, 10, 0.5f, false, 3600); // 0.03*... reading climbs past 120 C
    TEST_CHECK(q - AMB > 100.0f && p.done, "past 100 C: done");
    const float k = p.k_est;
    drive(&p, &q, 0.3f, 10, 0.5f, false, 1200); // plant changes, estimate does not
    TEST_CHECK(p.k_est == k, "k' frozen after 100 C");
}

static void test_kp_floor(void)
{
    TEST_SECTION("Kp never below Kp_d / 30");
    boot_pi_t f; boot_pi_init(&f, 0.5f, 1320.0f, AMB);
    float q = AMB;
    drive(&f, &q, 0.1f, 1, 0.5f, false, 600); // k' = 2 -> 1/(450 k') = 0.0011 < 0.5/30
    TEST_CHECK(f.k_est > 1.5f, "fast plant estimated");
    TEST_CHECK_NEAR(f.kp, 0.5f / 30.0f, 1e-6, "Kp sits on the Kp_d/30 floor");
}

static void test_bad_slots(void)
{
    TEST_SECTION("a locked tick in the window's oldest slot, and a relay that never fires");
    // 6 clean blocks, then window 6..: the bad tick lands in the block 5 back from the window end (the jo slot) only.
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    float q = AMB;
    drive(&p, &q, 0.01f, 10, 0.5f, false, 60 * 6);   // blocks 1..6 (nb 6): first window (nb 6) counts
    TEST_CHECK(p.o_n == 1, "first window counted");
    // block 7 is bad: windows closing at nb 7..11 all contain it (as the endpoint slot or as the jo slot for nb 12)
    drive(&p, &q, 0.01f, 10, 0.5f, true, 60);        // block index 6 (nb -> 7)
    drive(&p, &q, 0.01f, 10, 0.5f, false, 60 * 5);   // nb 8..12
    // windows at nb=7..11 each include slot of block 7 (indices j-5..j); nb=12 window is blocks 8..12 plus jo = block 7 (the bad one)
    TEST_CHECK(p.o_n == 1, "windows containing the bad block (incl. as the oldest, jo, slot) are not counted");
    drive(&p, &q, 0.01f, 10, 0.5f, false, 60);       // nb 13: window of blocks 8..13, jo = block 8 clean
    TEST_CHECK(p.o_n == 2, "the first window clear of the bad block counts again");
    boot_pi_t n; boot_pi_init(&n, 0.1f, 1320.0f, AMB);
    q = AMB;
    drive(&n, &q, 0.01f, 0, 0.5f, false, 900);       // relay never on, reading rising
    TEST_CHECK(n.o_n == 0 && n.k_est == 0.0f, "ubar 0: no window counted, no k'");
}

static void test_nan_guard(void)
{
    TEST_SECTION("a NaN reading or duty never poisons k'");
    boot_pi_t p; boot_pi_init(&p, 0.5f, 1320.0f, AMB);
    float q = AMB;
    for (int t = 0; t < 4000; t++) {
        q += 0.03f;
        float rd = q, du = 0.5f;
        if (t == 100) rd = NAN;
        if (t == 1000) du = NAN;
        boot_pi_tick(&p, rd, (t % 20) < 10, du, false, 1.0f, AMB);
        if (p.done) break;
    }
    TEST_CHECK(isfinite(p.k_est) && p.k_est > 0.0f, "k' finite and estimated after two NaN ticks");
    TEST_CHECK(isfinite(p.kp) && isfinite(p.ti), "gains finite");
    TEST_CHECK(p.done, "k' still reaches done");
    boot_pi_t r; boot_pi_init(&r, 0.5f, 1320.0f, AMB);
    boot_pi_tick(&r, NAN, true, 0.5f, false, 1.0f, AMB);
    TEST_CHECK(r.acc_n == 0 && r.acc_bad, "a NaN tick is not accumulated and taints the block");
}

static void test_cap_nan(void)
{
    TEST_SECTION("the cold cap catches a NaN duty");
    boot_pi_t p; boot_pi_init(&p, 0.1f, 1320.0f, AMB);
    TEST_CHECK(boot_pi_cap_duty(&p, NAN) == BOOT_PI_COLD_CAP, "NaN capped while k' unknown");
}

static void test_init_refusals(void)
{
    TEST_SECTION("init fails closed");
    boot_pi_t p;
    TEST_CHECK(boot_pi_init(&p, 0.02f, 1320.0f, AMB), "a sane init is accepted");
    TEST_CHECK(!boot_pi_init(&p, 0.02f, NAN, AMB), "NaN max temp refused");
    TEST_CHECK(!boot_pi_init(&p, 0.02f, INFINITY, AMB), "infinite max temp refused");
    TEST_CHECK(!boot_pi_init(&p, 0.02f, AMB + 1.0f, AMB), "max temp <= ambient + 1 refused");
    TEST_CHECK(!boot_pi_init(&p, 0.02f, 1320.0f, NAN), "NaN ambient refused");
    TEST_CHECK(!boot_pi_init(&p, 0.0f, 1320.0f, AMB), "kp_start 0 refused");
    TEST_CHECK(!boot_pi_init(&p, -1.0f, 1320.0f, AMB), "negative kp_start refused");
    TEST_CHECK(!boot_pi_init(&p, NAN, 1320.0f, AMB), "NaN kp_start refused");
    float q = AMB;
    drive(&p, &q, 0.01f, 10, 0.5f, false, 900);
    TEST_CHECK(p.nb == 0 && p.k_est == 0.0f && boot_pi_cap_duty(&p, 0.5f) == 0.0f, "a refused state never ticks and commands 0 duty");
}

int main(void)
{
    test_start_gains();
    test_blocks_and_estimate();
    test_kp_rule();
    test_up_step();
    test_ti_rule();
    test_cold_cap();
    test_first_response();
    test_unwind();
    test_excluded_blocks();
    test_stop_at_100c();
    test_kp_floor();
    test_bad_slots();
    test_nan_guard();
    test_cap_nan();
    test_init_refusals();
    printf("autotune_boot_pi: %d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
