// E3e (docs/AUTOTUNE_ALL_ZONES.md): unit tests of the production bootstrap PI (drivers/control/autotune_boot_pi.c),
// one per rule. Own executable (pure module, no stubs). The S3 bootstrap tests (test_sim_firing_eval.c) pin the same rules
// end to end through the evaluator.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/autotune_boot_pi.h"
#include "../drivers/control/cross_zone_start_gate.h" /* ATWIN M4: pure, header-only */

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

/* ATWIN H1: the cold cap is at least the smallest duty this zone's heater window renders (heater_output.c: on_ms = (uint32)(duty x window) below the
 * effective minimum on-time is rendered OFF). 0.17 x 45 s = 7.7 s never closed the relay and guard 7 ended the run after 30 min. */
static bool renders(float duty, uint32_t window_ms, uint32_t min_on_ms)
{
    const uint32_t mo = min_on_ms < 10000u ? 10000u : min_on_ms;
    return (uint32_t)(duty * (float)window_ms) >= mo;
}

static void test_cold_cap_renders(void)
{
    TEST_SECTION("ATWIN H1: cold cap renders as a pulse for every timing the zones page allows");
    static const struct { uint32_t w, on; } k_t[] = {{60000, 10000}, {45000, 10000}, {30000, 10000}, {60000, 20000}, {50000, 15000}, {60000, 0}};
    for (unsigned i = 0; i < sizeof(k_t) / sizeof(k_t[0]); i++) {
        boot_pi_t p;
        boot_pi_init(&p, 0.1f, 1320.0f, AMB);
        char m[96];
        snprintf(m, sizeof m, "window %u ms min on %u ms: set_heater accepts", (unsigned)k_t[i].w, (unsigned)k_t[i].on);
        TEST_CHECK(boot_pi_set_heater(&p, k_t[i].w, k_t[i].on, 2000u), m);
        const float cap = boot_pi_cap_duty(&p, 1.0f);
        snprintf(m, sizeof m, "window %u ms min on %u ms: the capped duty renders a pulse", (unsigned)k_t[i].w, (unsigned)k_t[i].on);
        TEST_CHECK(renders(cap, k_t[i].w, k_t[i].on), m);
        TEST_CHECK(cap >= BOOT_PI_COLD_CAP && cap < 0.5f, "never below today's 0.17, at most a half (window >= 3 x min on)");
        TEST_CHECK(boot_pi_cap_duty(&p, 0.05f) == 0.05f, "below the cap untouched");
    }
    boot_pi_t a; boot_pi_init(&a, 0.1f, 1320.0f, AMB);
    TEST_CHECK(boot_pi_set_heater(&a, 60000u, 10000u, 2000u) && boot_pi_cap_duty(&a, 1.0f) == BOOT_PI_COLD_CAP, "60 s / 10 s (the owner's kiln): the cap stays 0.17 bit for bit");
    boot_pi_t b; boot_pi_init(&b, 0.1f, 1320.0f, AMB);
    TEST_CHECK(!renders(BOOT_PI_COLD_CAP, 45000u, 10000u) && boot_pi_set_heater(&b, 45000u, 10000u, 2000u) && renders(boot_pi_cap_duty(&b, 1.0f), 45000u, 10000u), "45 s / 10 s: 0.17 does not render, the raised cap does");
    boot_pi_t c; boot_pi_init(&c, 0.1f, 1320.0f, AMB);
    TEST_CHECK(!boot_pi_set_heater(&c, 0u, 10000u, 2000u), "window 0: refused");
    TEST_CHECK(!boot_pi_set_heater(&c, 30000u, 10000u, 25000u), "30 s window, 25 s minimum off: no partial duty exists, refused");
    TEST_CHECK(!boot_pi_set_heater(&c, 10000u, 10000u, 2000u), "a window equal to the minimum on-time: refused");
    boot_pi_t d; boot_pi_init(&d, 0.1f, 1320.0f, AMB);
    boot_pi_set_heater(&d, 30000u, 10000u, 2000u);
    float q = AMB;
    drive(&d, &q, 0.001f, 20, 0.5f, false, 600);
    TEST_CHECK(d.k_est > 0.0f && boot_pi_cap_duty(&d, 1.0f) == 1.0f, "once k' exists the raised cap is gone too");
}

/* ATWIN M4: the start-time guard 8 check (pure part). */
static void test_cross_zone_start_gate(void)
{
    TEST_SECTION("ATWIN M4: cross-zone start check finds zones further apart than the limit plus what they can even out within guard 8's period");
    const float c[3] = {300.0f, 164.0f, 164.0f};
    const bool use[3] = {true, true, true};
    const float lim[3] = {100.0f, 100.0f, 100.0f};
    cross_zone_start_t w;
    TEST_CHECK(cross_zone_start_find(c, use, lim, NULL, 3, &w) && w.hot == 0 && w.cold == 1 && fabsf(w.delta_c - 136.0f) < 1e-3f && w.limit_c == 100.0f, "300 against 164 with a limit of 100: zone 1 hotter than zone 2, 136 apart (36 over; 20 can even out in 10 min)");
    const float off[3] = {0.0f, 0.0f, 0.0f};
    TEST_CHECK(!cross_zone_start_find(c, use, off, NULL, 3, &w), "guard 8 off (limit 0): never refuses");
    const float a102[3] = {266.0f, 164.0f, 164.0f};
    TEST_CHECK(!cross_zone_start_find(a102, use, lim, NULL, 3, &w), "102 apart, limit 100: 2 C over, the zones even out inside guard 8's 10 minutes: accepted");
    const float a103[3] = {267.0f, 164.0f, 164.0f};
    const float a120[3] = {284.0f, 164.0f, 164.0f};
    TEST_CHECK(!cross_zone_start_find(a120, use, lim, NULL, 3, &w), "120 apart: exactly the 20 C that can be closed in 10 minutes: accepted");
    const float a121[3] = {285.0f, 164.0f, 164.0f};
    TEST_CHECK(cross_zone_start_find(a121, use, lim, NULL, 3, &w), "121 apart: more than can be closed: refused");
    const float p60[3] = {60.0f, 60.0f, 60.0f}, p3600[3] = {3600.0f, 3600.0f, 3600.0f};
    TEST_CHECK(cross_zone_start_find(a103, use, lim, p60, 3, &w), "a zone with a 60 s period closes only 2 C: 103 apart is refused");
    TEST_CHECK(!cross_zone_start_find(c, use, lim, p3600, 3, &w), "a zone with a 1 h period closes 120 C: 136 apart is accepted");
    const float close[3] = {266.0f, 170.0f, 170.0f};
    TEST_CHECK(!cross_zone_start_find(close, use, lim, NULL, 3, &w), "96 apart, limit 100: accepted");
    const bool no2[3] = {true, false, false};
    TEST_CHECK(!cross_zone_start_find(c, no2, lim, NULL, 3, &w), "the others are on/off or monitor-only (not used): accepted");
    const float c2[3] = {20.0f, 20.0f, 300.0f};
    const float lim2[3] = {50.0f, 0.0f, 0.0f}; /* zone 1 alone has the limit; zone 3 is the peer it trips against */
    TEST_CHECK(cross_zone_start_find(c2, use, lim2, NULL, 3, &w) && w.hot == 2 && w.cold == 0, "a zone is judged against its own limit and any peer: zone 3 hotter than zone 1");
    char m[200];
    cross_zone_start_text(m, sizeof m, "Top", "Bottom", 100.0, 80.0, "C");
    TEST_CHECK(strstr(m, "Zone Top is 100 degrees C hotter than Bottom") != NULL && strstr(m, "allowed 80 C") != NULL, "the text names both zones and carries the numbers in the user's unit");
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

static void test_first_heat_limit(void)
{
    TEST_SECTION("first-heat limit: rate estimate, gate at 20 C/min, on-seconds budget until the first response (WIZSIZE)");
    // 197 L (1970 dl) and 10.5 kW: the owner kiln, 6.4 C/min.
    TEST_CHECK_NEAR(boot_pi_expected_rate_cpm(10500.0f, 1970.0f), 120.0f * 10.5f / 197.0f, 1e-4, "rate = 120 x kW / liters (owner kiln 6.4 C/min)");
    TEST_CHECK(boot_pi_expected_rate_cpm(0.0f, 1970.0f) == 0.0f && boot_pi_expected_rate_cpm(10500.0f, 0.0f) == 0.0f &&
                   boot_pi_expected_rate_cpm(NAN, 1970.0f) == 0.0f && boot_pi_expected_rate_cpm(10500.0f, NAN) == 0.0f &&
                   boot_pi_expected_rate_cpm(-5.0f, 100.0f) == 0.0f && boot_pi_expected_rate_cpm(INFINITY, 100.0f) == 0.0f,
               "a missing, zero, negative or non-finite power or size gives rate 0 (unknown)");
    // The gate: exactly 20 C/min is not limited, a hair above is.
    boot_pi_t p; boot_pi_init(&p, 0.02f, 1320.0f, AMB);
    boot_pi_set_expected_rate(&p, 20.0f);
    TEST_CHECK(p.fh_budget_s == 0.0f, "exactly 20 C/min: no limit");
    boot_pi_set_expected_rate(&p, 19.99f);
    TEST_CHECK(p.fh_budget_s == 0.0f, "just below 20 C/min: no limit");
    boot_pi_set_expected_rate(&p, 20.01f);
    TEST_CHECK(p.fh_budget_s > 0.0f, "just above 20 C/min: limited");
    boot_pi_set_expected_rate(&p, 60.0f);
    TEST_CHECK_NEAR(p.fh_budget_s, 6.0f, 1e-5, "budget = 6 C / (rate/60) s: 6 s at 60 C/min");
    boot_pi_set_expected_rate(&p, 1000.0f);
    TEST_CHECK_NEAR(p.fh_budget_s, 1.0f, 1e-5, "budget never below 1 s");
    boot_pi_set_expected_rate(&p, NAN);
    TEST_CHECK(p.fh_budget_s == 0.0f, "NaN rate: no limit");
    boot_pi_set_expected_rate(&p, 0.0f);
    TEST_CHECK(p.fh_budget_s == 0.0f, "rate 0 (unknown): no limit");

    // The budget in action: rate 120 C/min -> 3 s per 120 s round. A 1 s tick relay: the first pulse is always allowed (the clock is
    // not started), after it the duty is 0 until the allowance (3 s x rounds) exceeds the on-seconds delivered.
    boot_pi_t a; boot_pi_init(&a, 0.02f, 1320.0f, AMB);
    boot_pi_t b; boot_pi_init(&b, 0.02f, 1320.0f, AMB);
    boot_pi_set_expected_rate(&a, 120.0f);
    float qa = AMB, qb = AMB;
    TEST_CHECK(boot_pi_cap_duty(&a, 0.17f) == 0.17f, "before the first relay-on the first pulse is allowed");
    int on_a = 0, on_b = 0;
    for (int t = 0; t < 600; t++) {
        const float da = boot_pi_cap_duty(&a, 0.17f);
        const float db = boot_pi_cap_duty(&b, 0.17f);
        const bool ra = da > 0.0f && (t % 6) == 0;   // relay on for 1 s in 6 when allowed
        const bool rb = db > 0.0f && (t % 6) == 0;
        on_a += ra ? 1 : 0; on_b += rb ? 1 : 0;
        boot_pi_tick(&a, qa, ra, da, false, 1.0f, AMB);
        boot_pi_tick(&b, qb, rb, db, false, 1.0f, AMB); // b has no limit (rate unknown)
    }
    TEST_CHECK(on_b >= 99 && on_b <= 101, "unlimited (size unknown): 1 s in 6, i.e. 100 s of on-time in 600 s");
    TEST_CHECK(on_a >= 12 && on_a <= 18, "limited at 120 C/min: 3 s per 120 s round, 3 x (1 + 4 rounds) = 15 s at most in 600 s (no first response yet), against 100 s unlimited");

    // The budget ends at the first response: reading up 1 C after the relay-on -> the cap is today's cold cap again.
    boot_pi_t c; boot_pi_init(&c, 0.02f, 1320.0f, AMB);
    boot_pi_set_expected_rate(&c, 120.0f);
    float qc = AMB;
    for (int t = 0; t < 4; t++) boot_pi_tick(&c, qc, true, 0.17f, false, 1.0f, AMB); // first relay-on starts the clock; 4 s on is over the 3 s budget
    for (int t = 0; t < 30; t++) boot_pi_tick(&c, qc, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(boot_pi_cap_duty(&c, 0.17f) == 0.0f, "before the first response and over budget: duty 0");
    qc += 1.0f;
    boot_pi_tick(&c, qc, false, 0.0f, false, 1.0f, AMB);           // the reading is up 1 C: first response measured
    TEST_CHECK(c.resp.l_meas_s > 0.0f, "the first response is measured");
    TEST_CHECK(boot_pi_cap_duty(&c, 0.17f) == 0.17f && boot_pi_cap_duty(&c, 0.5f) == BOOT_PI_COLD_CAP, "after the first response the budget never applies again (cold cap only, as today)");
    for (int t = 0; t < 2000; t++) boot_pi_tick(&c, qc, true, 0.17f, false, 1.0f, AMB);
    TEST_CHECK(boot_pi_cap_duty(&c, 0.17f) == 0.17f, "and it stays off however much on-time is delivered afterwards");
    // A refused state still commands 0 whatever the rate.
    boot_pi_t r; boot_pi_init(&r, 0.0f, 1320.0f, AMB);
    boot_pi_set_expected_rate(&r, 120.0f);
    TEST_CHECK(boot_pi_cap_duty(&r, 0.17f) == 0.0f, "a refused state is still 0");
    // Unknown size is identical to today: every duty equals the unlimited state's, tick for tick.
    boot_pi_t u1; boot_pi_init(&u1, 0.02f, 1320.0f, AMB);
    boot_pi_t u2; boot_pi_init(&u2, 0.02f, 1320.0f, AMB);
    boot_pi_set_expected_rate(&u2, boot_pi_expected_rate_cpm(0.0f, 0.0f));
    float q1 = AMB, q2 = AMB;
    bool same = true;
    for (int t = 0; t < 900; t++) {
        const bool on = (t % 20) < 4;
        q1 += 0.01f; q2 += 0.01f;
        unsigned r1 = boot_pi_tick(&u1, q1, on, 0.3f, false, 1.0f, AMB);
        unsigned r2 = boot_pi_tick(&u2, q2, on, 0.3f, false, 1.0f, AMB);
        if (r1 != r2 || boot_pi_cap_duty(&u1, 0.3f) != boot_pi_cap_duty(&u2, 0.3f) || u1.kp != u2.kp || u1.k_est != u2.k_est) same = false;
    }
    TEST_CHECK(same, "size unknown (rate 0): the state evolves exactly as with no first-heat code");
}

static void test_first_heat_limit_review_fixes(void)
{
    TEST_SECTION("first-heat limit: cold start only, 1 C rise from the running minimum, pulse cap inside the window, NaN-before-first-reading (WIZSIZE review)");
    // MED 1a: a warm restart (first reading 300 C) never arms the limit, however much on-time is delivered.
    boot_pi_t w; boot_pi_init(&w, 0.02f, 1320.0f, AMB);
    boot_pi_set_expected_rate(&w, 120.0f);
    for (int t = 0; t < 20; t++) boot_pi_tick(&w, 300.0f, true, 0.17f, false, 1.0f, AMB);
    TEST_CHECK(!w.fh_armed && boot_pi_cap_duty(&w, 0.17f) == 0.17f, "warm start (300 C, over the 40 C cold band): the limit does not arm; 20 s on is not cut");
    TEST_CHECK(boot_pi_window_cap(&w, 0.17f, 120.0f, 1.0f) == 0.17f, "and the window cap leaves the duty alone");
    boot_pi_t u0; boot_pi_init(&u0, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&u0, 120.0f);
    TEST_CHECK(boot_pi_window_cap(&u0, 0.17f, 600.0f, 1.0f) < 0.17f, "before the first reading (undecided) the very first window is already capped");
    // Ambient 20 C + 40 C band = 60 C: 59 C is cold, 61 C is not.
    boot_pi_t e1; boot_pi_init(&e1, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&e1, 120.0f);
    boot_pi_tick(&e1, 59.0f, false, 0.0f, false, 1.0f, AMB);
    boot_pi_t e2; boot_pi_init(&e2, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&e2, 120.0f);
    boot_pi_tick(&e2, 61.0f, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(e1.fh_armed && !e2.fh_armed, "the cold band edge: 59 C arms, 61 C does not (ambient 20 C, band 40 C)");
    // MED 1b: armed, over budget, the kiln cools to 18 C and then rises: a 1 C rise from the running minimum ends the limit
    // (the old rule needed 21 C, i.e. 1 C above the reading at the first relay-on, which a cooling kiln never reaches).
    boot_pi_t c; boot_pi_init(&c, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&c, 120.0f);
    for (int t = 0; t < 4; t++) boot_pi_tick(&c, AMB, true, 0.17f, false, 1.0f, AMB);
    boot_pi_tick(&c, 18.0f, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(c.fh_armed && boot_pi_cap_duty(&c, 0.17f) == 0.0f, "armed and over budget: 0");
    boot_pi_tick(&c, 18.9f, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(boot_pi_cap_duty(&c, 0.17f) == 0.0f, "0.9 C above the running minimum: still limited");
    boot_pi_tick(&c, 19.0f, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(c.fh_ended && boot_pi_cap_duty(&c, 0.17f) == 0.17f, "1 C above the running minimum (19 C, below the 21 C the old rule needed): the limit ends");
    boot_pi_tick(&c, 10.0f, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(boot_pi_cap_duty(&c, 0.17f) == 0.17f, "and stays ended when the kiln cools again");
    // MED 2: the cap inside a heater window. Rate 120 C/min: 3 s budget; 1 s delivered -> 2 s left.
    boot_pi_t m; boot_pi_init(&m, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&m, 120.0f);
    boot_pi_tick(&m, AMB, true, 0.17f, false, 1.0f, AMB);
    boot_pi_tick(&m, AMB, false, 0.0f, false, 1.0f, AMB);
    const float w120 = boot_pi_window_cap(&m, 0.17f, 120.0f, 0.5f), w600 = boot_pi_window_cap(&m, 0.17f, 600.0f, 0.5f);
    TEST_CHECK_NEAR(w120 * 120.0f, 2.0f, 1e-3, "120 s window: the pulse is at most the 2 s left (not 0.17 x 120 = 20 s)");
    TEST_CHECK_NEAR(w600 * 600.0f, 2.0f, 1e-3, "600 s window: the pulse is at most the 2 s left (not 0.17 x 600 = 102 s)");
    TEST_CHECK(boot_pi_window_cap(&m, 0.001f, 120.0f, 0.5f) == 0.001f, "a duty already below the cap is kept");
    TEST_CHECK_NEAR(boot_pi_window_cap(&m, 0.17f, 120.0f, 5.0f) * 120.0f, 5.001f, 1e-4, "floored at the minimum on-time when the remaining seconds are below it");
    {   /* ATWIN review 1 (LOW): the floor renders. Every allowed timing (window 30 to 60 s, minimum on 10 to 20 s, window >= 3 x minimum on): duty x window in whole ms reaches the minimum on-time */
        unsigned bad = 0, n = 0;
        for (unsigned w = 30u; w <= 60u; w++) {
            for (unsigned on = 10u; on <= 20u; on++) {
                if (w < 3u * on) continue;
                const float c = boot_pi_window_cap(&m, 0.9f, (float)w, (float)on);
                if (!(c < 0.9f)) continue; /* the allowance is not the limit here */
                n++;
                if ((uint32_t)(c * (float)(w * 1000u)) < on * 1000u) bad++;
            }
        }
        TEST_CHECK(n > 0 && bad == 0, "the capped duty renders at least the minimum on-time at every allowed timing (no 9999 ms pulse)");
    }
    for (int t = 0; t < 3; t++) boot_pi_tick(&m, AMB, true, 0.17f, false, 1.0f, AMB); // budget spent
    TEST_CHECK(boot_pi_window_cap(&m, 0.17f, 120.0f, 5.0f) == 0.0f && boot_pi_window_cap(&m, 0.17f, 600.0f, 5.0f) == 0.0f, "budget spent: 0 in either window, whatever the minimum on-time");
    // MED 2 end to end: simulate heater windows (the pulse is latched at the window start) and count the on-seconds delivered in the first 600 s.
    for (int pass = 0; pass < 2; pass++) {
        const float win = pass ? 600.0f : 120.0f;
        boot_pi_t s; boot_pi_init(&s, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&s, 120.0f);
        float on_total = 0.0f, pulse_left = 0.0f;
        for (int t = 0; t < 600; t++) {
            if (fmodf((float)t, win) == 0.0f) {
                float d = boot_pi_window_cap(&s, boot_pi_cap_duty(&s, 0.17f), win, 1.0f);
                pulse_left = d * win;
            }
            const bool on = pulse_left > 0.5f;
            if (on) { pulse_left -= 1.0f; on_total += 1.0f; }
            boot_pi_tick(&s, AMB, on, 0.17f, false, 1.0f, AMB);
        }
        TEST_CHECK(on_total <= 3.0f * (1.0f + 600.0f / 120.0f) + 1.0f, pass ? "600 s window: on-seconds in 600 s stay within the 3 s x rounds allowance (not ~100 s)" : "120 s window: on-seconds in 600 s stay within the allowance (not ~100 s)");
        TEST_CHECK(on_total >= 1.0f, "and the first pulse still happens");
    }
    // Mutant (a): NaN readings with the relay on for longer than the budget, before the first finite reading, must not count
    // against the allowance clock (the clock starts only at the zone's own first finite relay-on).
    boot_pi_t n; boot_pi_init(&n, 0.02f, 1320.0f, AMB); boot_pi_set_expected_rate(&n, 120.0f);
    for (int t = 0; t < 10; t++) boot_pi_tick(&n, NAN, true, 0.17f, false, 1.0f, AMB);
    boot_pi_tick(&n, AMB, false, 0.0f, false, 1.0f, AMB);
    TEST_CHECK(n.fh_armed && n.resp.t_on_s < 0.0f && n.fh_on_s > 3.0f && boot_pi_cap_duty(&n, 0.17f) == 0.17f,
               "10 s of relay-on with NaN readings, then a finite reading with the relay off: the first pulse is still allowed (no clock started)");
}

int main(void)
{
    test_start_gains();
    test_blocks_and_estimate();
    test_kp_rule();
    test_up_step();
    test_ti_rule();
    test_cold_cap();
    test_cold_cap_renders();
    test_cross_zone_start_gate();
    test_first_response();
    test_unwind();
    test_excluded_blocks();
    test_stop_at_100c();
    test_kp_floor();
    test_bad_slots();
    test_nan_guard();
    test_cap_nan();
    test_init_refusals();
    test_first_heat_limit();
    test_first_heat_limit_review_fixes();
    printf("autotune_boot_pi: %d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures == 0 ? 0 : 1;
}
