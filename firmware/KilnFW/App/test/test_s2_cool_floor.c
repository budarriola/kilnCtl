// Host test for App/drivers/safety/s2_cool_floor.c (S2-COOL): the setpoint floor the ESP sends the Pico while the live target
// fell far below the readings. Models the Pico's S2 (hottest > sent setpoint + 75 for 120 s) to compare trip times with dev.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/safety/s2_cool_floor.c"

#define CAP 1300.0f
#define R S2_COOL_RISE_DROP_C

/* one frame with up to 3 zone readings (NAN = invalid); returns the floor (NAN = none) */
static float fr(float target, float a, float b, float c)
{
    s2_cool_floor_begin_frame();
    s2_cool_floor_note(0, a);
    s2_cool_floor_note(1, b);
    s2_cool_floor_note(2, c);
    return s2_cool_floor_update(true, 100u, target, CAP, R);
}

/* Pico S2 model: sent setpoint = max(plain target, floor); accumulates 120 s while hottest > sp + 75. Returns the trip time in s
 * (frames are 1 s) or -1. plain target and reading are functions of t passed as scenario ids. */
static float scenario_trip_s(float hold_c, float tgt_rate_c_per_min, float weld_rise_c_per_min, int seconds, bool use_floor, float *tgt_out)
{
    s2_cool_floor_reset();
    if (use_floor) (void)fr(hold_c, hold_c, hold_c - 5.0f, hold_c - 3.0f); /* the run was in a converged hold first */
    float acc = 0.0f;
    float tgt = hold_c, z0 = hold_c, z1 = hold_c - 5.0f, z2 = hold_c - 3.0f;
    for (int t = 1; t <= seconds; t++) {
        tgt += tgt_rate_c_per_min / 60.0f;
        if (tgt < 30.0f) tgt = 30.0f;
        /* zones 1 and 2 follow the target down (lag 20 C) when cooling, otherwise sit at the hold; zone 0 is the welded / runaway zone */
        if (tgt_rate_c_per_min < 0.0f) { float f = tgt + 20.0f; if (f < z1) z1 = f; if (f - 3.0f < z2) z2 = f - 3.0f; }
        z0 += weld_rise_c_per_min / 60.0f;
        float fl = use_floor ? fr(tgt, z0, z1, z2) : NAN;
        float sp = (isfinite(fl) && fl > tgt) ? fl : tgt;
        float hot = fmaxf(z0, fmaxf(z1, z2));
        if (tgt_out) *tgt_out = tgt;
        if (hot > sp + 75.0f) { acc += 1.0f; if (acc >= 120.0f) return (float)t; }
    }
    return -1.0f;
}

static void test_free_cool_after_hold(void)
{
    TEST_SECTION("S2-COOL: C10RPL-like free cool keeps S2 silent");
    s2_cool_floor_reset();
    TEST_CHECK(isnan(fr(1280.0f, 1280.0f, 1275.0f, 1278.0f)), "during the hold there is no floor");
    float f = fr(30.0f, 1279.0f, 1275.0f, 1278.0f);
    TEST_CHECK(isfinite(f) && fabsf(f - (1279.0f - S2_COOL_SLACK_C)) < 0.01f, "floor = hottest - slack the moment the target falls");
    bool silent = true;
    for (float h = 1279.0f; h > 100.0f; h -= 3.0f) {
        f = fr(30.0f, h, h - 2.0f, h - 4.0f);
        if (!(isfinite(f) && h <= f + 75.0f)) silent = false;
    }
    TEST_CHECK(silent, "hottest never exceeds sent setpoint + 75 over the whole fall");
    {
        /* instant target drop with the kiln falling 0.3 C/s from a converged 1280 hold: the Pico model never accumulates */
        float acc = 0.0f, h = 1280.0f;
        bool trip = false;
        (void)fr(1280.0f, h, h - 5.0f, h - 3.0f);
        for (int t = 1; t <= 4000; t++) {
            h -= 0.3f; if (h < 40.0f) h = 40.0f;
            float fl = fr(30.0f, h, h - 5.0f, h - 3.0f);
            float sp = (isfinite(fl) && fl > 30.0f) ? fl : 30.0f;
            if (h > sp + 75.0f) { acc += 1.0f; if (acc >= 120.0f) trip = true; } else acc = 0.0f;
        }
        TEST_CHECK(!trip, "free cool from a hold with a falling kiln: no S2 trip at all (dev trips 120 s after the hold ends)");
    }
}

static void test_lagging_zone_programmed_cool(void)
{
    TEST_SECTION("S2-COOL: programmed cool where one zone lags more than 75 C above the target keeps the floor");
    s2_cool_floor_reset();
    (void)fr(1000.0f, 1000.0f, 990.0f, 995.0f);
    float z0 = 1000.0f, f = NAN;
    bool silent = true, armed = false;
    for (float tgt = 995.0f; tgt > 300.0f; tgt -= 5.0f) {
        z0 -= 2.0f; /* zone 0 falls 2 C per step, the target 5: the lag grows past 75 C */
        f = fr(tgt, z0, tgt + 10.0f, tgt + 5.0f);
        float sp = (isfinite(f) && f > tgt) ? f : tgt;
        if (isfinite(f)) armed = true;
        if (z0 > sp + 75.0f) silent = false;
    }
    TEST_CHECK(armed, "the floor arms once the lag passes 37.5 C");
    TEST_CHECK(silent, "the lagging zone (lag grows to 400+ C) never exceeds sent setpoint + 75 during the cool");
}

static void test_clear_conditions(void)
{
    TEST_SECTION("S2-COOL: floor clears on re-convergence, on a rising segment, and at run end");
    s2_cool_floor_reset();
    (void)fr(1200.0f, 1200.0f, 1190.0f, 1195.0f);
    TEST_CHECK(isfinite(fr(800.0f, 1199.0f, 1190.0f, 1195.0f)), "armed");
    TEST_CHECK(isnan(fr(800.0f, 837.0f, 830.0f, 820.0f)), "reading 37 C above the target: cleared");
    s2_cool_floor_reset();
    (void)fr(1200.0f, 1200.0f, 1190.0f, 1195.0f);
    TEST_CHECK(isfinite(fr(30.0f, 1199.0f, 1190.0f, 1195.0f)), "armed again");
    TEST_CHECK(isnan(fr(33.5f, 1190.0f, 1180.0f, 1185.0f)), "target rose more than 2 C above its minimum: heating segment, floor cleared");
    TEST_CHECK(isnan(fr(90.0f, 1170.0f, 1160.0f, 1165.0f)), "a ramping-up target does not re-arm");
    TEST_CHECK(isfinite(fr(50.0f, 1160.0f, 1150.0f, 1155.0f)), "the target falling again (more than 2 C below its peak) re-arms");
    s2_cool_floor_begin_frame();
    TEST_CHECK(isnan(s2_cool_floor_update(false, 100u, 50.0f, CAP, R)), "no floor when not running");
}

static void test_real_rise_still_trips(void)
{
    TEST_SECTION("S2-COOL: a real rise above the trailing minimum drops the floor (dev S2 behaviour)");
    s2_cool_floor_reset();
    (void)fr(1200.0f, 1200.0f, 1190.0f, 1195.0f);
    float f = 0;
    for (float h = 1200.0f; h >= 900.0f; h -= 10.0f) f = fr(30.0f, h, h - 5.0f, h - 3.0f);
    TEST_CHECK(fabsf(f - (900.0f - S2_COOL_SLACK_C)) < 0.01f, "floor sits at the trailing minimum - slack");
    f = fr(30.0f, 900.0f + R - 1.0f, 890.0f, 890.0f);
    TEST_CHECK(fabsf(f - 895.0f) < 0.01f, "a rise under R keeps the floor where it was");
    f = fr(30.0f, 900.0f + R + 1.0f, 890.0f, 890.0f);
    TEST_CHECK(isnan(f), "a rise of more than R drops the floor");
    TEST_CHECK(isnan(fr(30.0f, 960.0f, 890.0f, 890.0f)), "and arming stays blocked while the gap is still open");
    TEST_CHECK(isnan(fr(30.0f, 900.0f, 890.0f, 890.0f)), "also when the reading falls back (not re-converged)");
    TEST_CHECK(isnan(fr(900.0f, 880.0f, 870.0f, 870.0f)), "converged again: no floor");
}

static void test_cap(void)
{
    TEST_SECTION("S2-COOL: floor capped at the kiln maximum setpoint");
    s2_cool_floor_reset();
    (void)fr(1480.0f, 1500.0f, 1490.0f, 1490.0f);
    s2_cool_floor_begin_frame();
    s2_cool_floor_note(0, 1500.0f);
    float f = s2_cool_floor_update(true, 100u, 100.0f, 1300.0f, R);
    TEST_CHECK(isfinite(f) && f == 1300.0f, "1500 C reading with a 1300 C ceiling sends 1300");
}

/* HIGH-1: a gap that opened by the kiln RISING must not arm, so S2 keeps dev's trip time */
static void test_rise_does_not_arm(void)
{
    TEST_SECTION("S2-COOL: welded relay / overshoot in a hold or a cool keeps dev's S2 trip time");
    /* hold 900, one zone +1 C/min: dev trips when hottest > 900 + 75 for 120 s */
    float dev = scenario_trip_s(900.0f, 0.0f, 1.0f, 20000, false, NULL);
    float fix = scenario_trip_s(900.0f, 0.0f, 1.0f, 20000, true, NULL);
    TEST_CHECK(dev > 0.0f && fabsf(fix - dev) <= 1.0f, "hold runaway +1 C/min: same trip time as dev");
    dev = scenario_trip_s(900.0f, 0.0f, 3.0f, 20000, false, NULL);
    fix = scenario_trip_s(900.0f, 0.0f, 3.0f, 20000, true, NULL);
    TEST_CHECK(dev > 0.0f && fabsf(fix - dev) <= 1.0f, "overshoot in a hold +3 C/min: same trip time as dev");
    /* cool -2.5 C/min with a welded zone +1 C/min: dev trips; the fix keeps the floor while the zone is within R of its minimum,
     * then drops it: the trip time must not be later than dev's by more than the R rise (R / 1 C per min) */
    dev = scenario_trip_s(900.0f, -2.5f, 1.0f, 40000, false, NULL);
    fix = scenario_trip_s(900.0f, -2.5f, 1.0f, 40000, true, NULL);
    TEST_CHECK(dev > 0.0f && fix > 0.0f && fix <= dev + 60.0f * (R + 1.0f) / 1.0f, "cool -2.5 + weld +1: trip no later than dev + the R rise time");
    dev = scenario_trip_s(900.0f, -2.5f, 0.0f, 40000, false, NULL);
    fix = scenario_trip_s(900.0f, -2.5f, 0.0f, 40000, true, NULL);
    TEST_CHECK(fix < 0.0f || (dev > 0.0f && fix >= dev), "cool, zone 0 flat (welded, holding): floor drops once the others fall away from it");
    dev = scenario_trip_s(900.0f, -1.67f, 0.3f, 80000, false, NULL);
    fix = scenario_trip_s(900.0f, -1.67f, 0.3f, 80000, true, NULL);
    TEST_CHECK(dev > 0.0f && fix > 0.0f && fix <= dev + 60.0f * (R + 1.0f) / 0.3f, "cool -1.67 + weld +0.3: trip no later than dev + the R rise time");
}

/* Pico S2 model at 2 Hz for the review probes. Zone i value = start + integral of its rate (C/min), the rate changing from rate0
 * to rate1 at change_min; a follow zone never sits below target + off (it follows a falling target); a zone is invisible (TC out)
 * between out0 and out1 minutes. Heat evidence (a relay commanded recently) starts at ev_min. Returns the trip minute or -1;
 * arm_min / drop_min = first minute the floor was returned / dropped after being returned. */
typedef struct { float start, rate0, rate1, change_min, off; bool follow; float out0, out1; } zp_t;

static float scen2(const zp_t *zp, int nz, float tgt0, float tgt_rate, float ev_min, int minutes, bool use_floor, float *arm_min, float *drop_min)
{
    s2_cool_floor_reset();
    float z[3], tgt = tgt0, acc = 0.0f;
    bool had = false;
    if (arm_min) *arm_min = -1.0f;
    if (drop_min) *drop_min = -1.0f;
    for (int i = 0; i < nz; i++) z[i] = zp[i].start;
    for (int k = 1; k <= minutes * 120; k++) {
        const float tm = (float)k / 120.0f;
        tgt += tgt_rate / 120.0f;
        if (tgt < 30.0f) tgt = 30.0f;
        float hot = -1e9f;
        s2_cool_floor_begin_frame();
        for (int i = 0; i < nz; i++) {
            const float r = tm >= zp[i].change_min ? zp[i].rate1 : zp[i].rate0;
            z[i] += r / 120.0f;
            if (zp[i].follow && z[i] > tgt + zp[i].off && tgt_rate < 0.0f) z[i] = tgt + zp[i].off;
            if (z[i] < 30.0f) z[i] = 30.0f;
            const bool seen = !(tm >= zp[i].out0 && tm < zp[i].out1);
            if (seen) { s2_cool_floor_note((uint8_t)i, z[i]); if (z[i] > hot) hot = z[i]; }
        }
        const float fl = use_floor ? s2_cool_floor_update(true, 100u, tgt, CAP, R) : NAN;
        if (isfinite(fl)) { had = true; if (arm_min && *arm_min < 0.0f) *arm_min = tm; }
        else if (had && drop_min && *drop_min < 0.0f) *drop_min = tm;
        const float sp = (isfinite(fl) && fl > tgt) ? fl : tgt;
        if (tm >= ev_min && hot > sp + 75.0f) { acc += 0.5f; if (acc >= 120.0f) return tm; } else acc = 0.0f;
    }
    return -1.0f;
}

/* A hold rise at 2 Hz: the floor arms at the crossing and R drops it, so S2 keeps dev's timing (LOW-2: no arm gate). */
static void test_hold_rise_2hz(void)
{
    TEST_SECTION("S2-COOL: realistic 2 Hz hold rise (hold 900, +1 C/min): arm ~37.5 min, drop ~47.5, S2 trip = dev");
    const zp_t zp[3] = { { 900.0f, 1.0f, 1.0f, 0.0f, 0.0f, false, 1e9f, 1e9f }, { 895.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 1e9f, 1e9f }, { 897.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 1e9f, 1e9f } };
    float arm = 0.0f, drop = 0.0f;
    const float dev = scen2(zp, 3, 900.0f, 0.0f, 0.0f, 200, false, NULL, NULL);
    const float fix = scen2(zp, 3, 900.0f, 0.0f, 0.0f, 200, true, &arm, &drop);
    printf("  hold +1: dev %.1f new %.1f arm %.1f drop %.1f\n", (double)dev, (double)fix, (double)arm, (double)drop);
    TEST_CHECK(fabsf(arm - 37.5f) < 0.5f, "armed at about 37.5 min (target + 37.5)");
    TEST_CHECK(fabsf(drop - 47.5f) < 0.5f, "dropped at about 47.5 min (target + 47.5)");
    TEST_CHECK(dev > 0.0f && fabsf(dev - 77.0f) < 0.5f && fabsf(fix - dev) < 0.1f, "S2 trip 77.0 min, identical to dev");
}

/* hard-coded R pins: 10.5 C above the minimum drops, 9.5 C does not */
static void test_r_pins(void)
{
    TEST_SECTION("S2-COOL: R = 10 pinned by 9.5 C (kept) and 10.5 C (dropped)");
    TEST_CHECK(fabsf(S2_COOL_RISE_DROP_C - 10.0f) < 0.001f, "R is 10 C");
    s2_cool_floor_reset();
    (void)fr(900.0f, 900.0f, 895.0f, 895.0f);
    float f = fr(30.0f, 800.0f, 790.0f, 790.0f);
    TEST_CHECK(isfinite(f), "armed");
    f = fr(30.0f, 809.5f, 790.0f, 790.0f);
    TEST_CHECK(isfinite(f), "9.5 C above the minimum: floor kept");
    f = fr(30.0f, 810.5f, 790.0f, 790.0f);
    TEST_CHECK(isnan(f), "10.5 C above the minimum: floor dropped");
    TEST_CHECK(fabsf(S2_COOL_HALF_C - 37.5f) < 0.001f, "arm threshold is 37.5 C");
    s2_cool_floor_reset();
    TEST_CHECK(isnan(fr(800.0f, 837.0f, 800.0f, 800.0f)), "36.5 C above target: no arm");
    TEST_CHECK(isfinite(fr(800.0f, 838.0f, 800.0f, 800.0f)), "38 C above target: arm");
}

/* MED-1: a welded zone that is not the hottest is judged against its own minimum. Free cool 1280 -> 30, zones fall 3 C/min;
 * zone 1 (bottom) welds at 60 min +2 C/min; the top TC (zone 0, the hottest) is out from 10 min. */
static void test_med1_nonhottest_weld(void)
{
    TEST_SECTION("S2-COOL MED-1: non-hottest welded zone trips within minutes of the weld, as dev");
    const zp_t zp[3] = { { 1280.0f, -3.0f, -3.0f, 0.0f, 0.0f, false, 10.0f, 1e9f }, { 1275.0f, -3.0f, 2.0f, 60.0f, 0.0f, false, 1e9f, 1e9f }, { 1278.0f, -3.0f, -3.0f, 0.0f, 0.0f, false, 1e9f, 1e9f } };
    float arm, drop;
    const float dev = scen2(zp, 3, 30.0f, 0.0f, 60.0f, 400, false, NULL, NULL);
    const float fix = scen2(zp, 3, 30.0f, 0.0f, 60.0f, 400, true, &arm, &drop);
    printf("  MED-1: dev %.1f new %.1f\n", (double)dev, (double)fix);
    TEST_CHECK(dev > 60.0f, "dev trips after the weld");
    TEST_CHECK(fix > 0.0f && fix <= dev + 5.0f, "new trips within 5 min of dev's trip (not 190 min)");
}

/* MED-2: a zone out of sight at arming that rises meanwhile is judged when it returns. */
static void test_med2_tc_out_rise(void)
{
    TEST_SECTION("S2-COOL MED-2: zone TC out 60-90 min while it rises to 1000: trip = dev (92 min)");
    const zp_t zp[3] = { { 900.0f, 0.0f, 100.0f / 30.0f, 60.0f, 0.0f, false, 60.0f, 90.0f }, { 892.5f, 0.6f, 0.6f, 0.0f, 0.0f, false, 1e9f, 1e9f }, { 890.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 1e9f, 1e9f } };
    float arm, drop;
    const float dev = scen2(zp, 3, 900.0f, 0.0f, 60.0f, 200, false, NULL, NULL);
    const float fix = scen2(zp, 3, 900.0f, 0.0f, 60.0f, 200, true, &arm, &drop);
    printf("  MED-2: dev %.1f new %.1f arm %.1f\n", (double)dev, (double)fix, (double)arm);
    TEST_CHECK(fabsf(dev - 92.0f) < 0.5f, "dev trips at 92.0 min");
    TEST_CHECK(fabsf(fix - dev) < 0.5f, "new trips at the same minute");
}

/* cool -2.5 with a welded zone +3 / +1: same as dev (the floor does not delay it beyond the R rise) */
static void test_cool_weld_equal(void)
{
    TEST_SECTION("S2-COOL: cool -2.5 with weld +3 and +1");
    for (int w = 0; w < 2; w++) {
        const float rate = w ? 1.0f : 3.0f;
        const zp_t zp[3] = { { 900.0f, rate, rate, 0.0f, 0.0f, false, 1e9f, 1e9f }, { 895.0f, 0.0f, 0.0f, 0.0f, 20.0f, true, 1e9f, 1e9f }, { 897.0f, 0.0f, 0.0f, 0.0f, 17.0f, true, 1e9f, 1e9f } };
        const float dev = scen2(zp, 3, 900.0f, -2.5f, 0.0f, 900, false, NULL, NULL);
        const float fix = scen2(zp, 3, 900.0f, -2.5f, 0.0f, 900, true, NULL, NULL);
        printf("  cool -2.5 weld +%.0f: dev %.1f new %.1f\n", (double)rate, (double)dev, (double)fix);
        TEST_CHECK(dev > 0.0f && fix > 0.0f && fabsf(fix - dev) <= (w ? 12.0f : 5.0f), "trip time equal to dev within the R rise time");
    }
}

/* numbers for the SAFETY_CASE table (printed; the checks pin only the direction: never earlier than dev) */
static void test_numbers_table(void)
{
    TEST_SECTION("S2-COOL: trip minutes, dev vs new (2 Hz model), welded zone 0, others follow the target");
    static const struct { float tgt_rate, weld; int min; } c[] = { { -2.5f, 3.0f, 600 }, { -2.5f, 1.0f, 600 }, { -2.5f, 0.5f, 900 }, { -2.5f, 0.3f, 1200 },
                                                                   { -2.5f, 0.0f, 1500 }, { -2.5f, -0.5f, 1500 }, { -1.67f, 0.3f, 1800 } };
    for (unsigned k = 0; k < sizeof(c) / sizeof(c[0]); k++) {
        const zp_t zp[3] = { { 900.0f, c[k].weld, c[k].weld, 0.0f, 0.0f, false, 1e9f, 1e9f }, { 895.0f, 0.0f, 0.0f, 0.0f, 20.0f, true, 1e9f, 1e9f }, { 897.0f, 0.0f, 0.0f, 0.0f, 17.0f, true, 1e9f, 1e9f } };
        const float dev = scen2(zp, 3, 900.0f, c[k].tgt_rate, 0.0f, c[k].min, false, NULL, NULL);
        const float fix = scen2(zp, 3, 900.0f, c[k].tgt_rate, 0.0f, c[k].min, true, NULL, NULL);
        printf("  TABLE cool %.2f weld %+.1f: dev %.1f new %.1f\n", (double)c[k].tgt_rate, (double)c[k].weld, (double)dev, (double)fix);
        TEST_CHECK(fix < 0.0f || (dev > 0.0f && fix >= dev - 0.1f), "never earlier than dev");
    }
}

/* LOW-7: a run change resets the state */
static void test_run_change_resets(void)
{
    TEST_SECTION("S2-COOL LOW-7: the run elapsed time going backwards clears the minima and the no-arm latch");
    s2_cool_floor_reset();
    (void)fr(900.0f, 900.0f, 895.0f, 895.0f);
    (void)fr(30.0f, 800.0f, 790.0f, 790.0f);
    TEST_CHECK(isnan(fr(30.0f, 830.0f, 790.0f, 790.0f)), "dropped (noarm set)");
    s2_cool_floor_begin_frame();
    s2_cool_floor_note(0, 830.0f);
    s2_cool_floor_note(1, 790.0f);
    TEST_CHECK(isfinite(s2_cool_floor_update(true, 5u, 30.0f, CAP, R)), "new run (elapsed 5 s after 100 s): arms again at once");
}

/* MED-1: a momentary dropout of the hottest zone's thermocouple must never trip S2 */
static void test_dropout_does_not_trip(void)
{
    TEST_SECTION("S2-COOL: a 3 s dropout of the hottest zone's TC never lets the returning reading trip S2");
    s2_cool_floor_reset();
    float tgt = 800.0f, top = 800.0f, mid = 800.0f;
    (void)fr(tgt, top, mid, 795.0f);
    float acc = 0.0f;
    bool tripped = false;
    for (int t = 1; t <= 7200; t++) {
        tgt -= 5.0f / 60.0f; /* the target falls 5 C/min, the top zone 3 and the mid zone 4: the top ends 130+ C over the target */
        top -= 3.0f / 60.0f;
        mid -= 4.0f / 60.0f;
        bool drop = (t >= 3900 && t < 3903);
        float fl = fr(tgt, drop ? NAN : top, mid, tgt - 10.0f);
        float sp = (isfinite(fl) && fl > tgt) ? fl : tgt;
        float hot = fmaxf(top, mid);
        if (!drop && hot > sp + 75.0f) { acc += 1.0f; if (acc >= 120.0f) tripped = true; } else if (hot <= sp + 75.0f) acc = 0.0f;
    }
    TEST_CHECK(!tripped, "no S2 trip after the dropout");
}

/* The floor must reach ONLY the setpoint sent to the Pico (safety_link_frames.c). A setpoint that follows the readings would blind the
 * ESP guards 1/2 and the PID, so no drivers/control/*.c may mention it. Every control source is scanned; a missing directory fails. */
static int file_mentions_path(const char *path, const char *needle)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    char line[4096];
    int found = 0;
    while (fgets(line, sizeof line, fp)) if (strstr(line, needle)) { found = 1; break; }
    fclose(fp);
    return found;
}

static void test_floor_stays_out_of_esp_guards(void)
{
    TEST_SECTION("S2-COOL: the floor is applied only to the Pico context frame, never to executor / guard / PID setpoints");
    char dir[512];
    const char *f = __FILE__;
    size_t n = strlen(f);
    while (n > 0 && f[n - 1] != '/' && f[n - 1] != '\\') n--;
    snprintf(dir, sizeof dir, "%.*s../drivers/", (int)n, f);
    char path[600];
    snprintf(path, sizeof path, "%ssafety/safety_link_frames.c", dir);
    TEST_CHECK(file_mentions_path(path, "s2_cool_floor_update") == 1, "the context frame builder calls the floor");
    int scanned = 0, bad = 0;
#ifdef _WIN32
    char pat[600];
    snprintf(pat, sizeof pat, "%scontrol\\*.c", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            snprintf(path, sizeof path, "%scontrol/%s", dir, fd.cFileName);
            int r = file_mentions_path(path, "s2_cool_floor");
            if (r < 0) bad++; else { scanned++; if (r == 1) bad++; }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#endif
    TEST_CHECK(scanned > 20, "the control directory was scanned (more than 20 sources)");
    TEST_CHECK(bad == 0, "no control source mentions the floor and none was unreadable");
}

int main(void)
{
    test_free_cool_after_hold();
    test_lagging_zone_programmed_cool();
    test_clear_conditions();
    test_real_rise_still_trips();
    test_cap();
    test_rise_does_not_arm();
    test_hold_rise_2hz();
    test_r_pins();
    test_med1_nonhottest_weld();
    test_med2_tc_out_rise();
    test_cool_weld_equal();
    test_numbers_table();
    test_run_change_resets();
    test_dropout_does_not_trip();
    test_floor_stays_out_of_esp_guards();
    printf("\n%d checks, %d failures\n", g_test_count, g_test_failures);
    return g_test_failures ? 1 : 0;
}
