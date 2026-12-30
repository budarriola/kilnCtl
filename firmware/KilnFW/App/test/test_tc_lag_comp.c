// Host tests for tc_lag_comp.c (thermocouple protection-tube lag
// compensation) and for the thermal_guard lead_c input it feeds.
//
// What these pin:
//   - tau 0 is an exact passthrough (byte-identical to no compensation);
//   - on a steady ramp the estimate converges to meas + tau * rate;
//   - the correction is clamped to +/-TC_LAG_COMP_MAX_CORR_C;
//   - every reset trigger (invalid, NaN, long gap, glitch, tau change)
//     drops the correction to 0 and reports out_reset only when a non-zero
//     correction was thrown away;
//   - the guards never react later with a lead than without one.
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/tc_lag_comp.h"
#include "../drivers/control/thermal_guard.h"
#include "../persist/zones_config_accessors.h"

/* Bounds shared with the zone setting (profile_executor.c asserts the same
 * at compile time for the target build). */
_Static_assert(TC_LAG_COMP_TAU_MAX_S == (unsigned)ZONE_TC_SHEATH_TAU_MAX_S, "tau max mismatch");
_Static_assert(TC_LAG_COMP_TAU_MIN_S == (unsigned)ZONE_TC_SHEATH_TAU_MIN_S, "tau min mismatch");

/* Drive a steady ramp for n ticks; returns the last estimate. */
static float ramp(tc_lag_comp_state_t *st, float tau, float start_c, float rate_c_per_s, float dt, int n,
                  float *last_meas)
{
    float est = start_c;
    float m = start_c;
    for (int i = 0; i < n; i++) {
        est = tc_lag_comp_step(st, tau, m, true, dt, NULL);
        *last_meas = m;
        m += rate_c_per_s * dt;
    }
    return est;
}

static thermal_guard_input_t guard_in(void)
{
    thermal_guard_input_t in = {0};
    in.sensor_ok = true;
    in.measurement_c = 20.0f;
    in.setpoint_c = 20.0f;
    in.dt_s = 10.0f;
    return in;
}

/* Ticks until the guard trips (or n if it never does). lead_per_tick grows
 * the lead each tick; meas_per_tick the raw reading. */
static int ticks_to_trip(float sanity, float setpoint, float duty, float meas0, float meas_per_tick,
                         float lead_per_tick, int n, thermal_guard_trip_t *reason)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = sanity};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = guard_in();
    in.setpoint_c = setpoint;
    in.commanded_duty = duty;
    in.measurement_c = meas0;
    for (int i = 0; i < n; i++) {
        in.measurement_c += meas_per_tick;
        in.lead_c = lead_per_tick * (float)i;
        if (thermal_guard_tick(&s, &cfg, &in)) {
            *reason = s.reason;
            return i;
        }
    }
    *reason = THERMAL_GUARD_TRIP_NONE;
    return n;
}

/* The pre-cap algorithm, verbatim (fixed tau for the lead and the filter), for the bit-identical pin. Smooth input only:
 * no glitch, gap or reset paths are exercised. */
typedef struct { bool primed; float prev, d1, d2; } ref_st_t;
static float ref_step(ref_st_t *r, float tau, float m, float dt)
{
    if (!r->primed) { r->primed = true; r->prev = m; r->d1 = r->d2 = 0.0f; return m; }
    float rate = (m - r->prev) / dt;
    r->prev = m;
    float tf = tc_lag_comp_filter_tau_s(tau);
    float a = dt / (tf + dt);
    r->d1 += a * (rate - r->d1);
    r->d2 += a * (r->d1 - r->d2);
    float corr = tau * r->d2;
    if (corr > TC_LAG_COMP_MAX_CORR_C) corr = TC_LAG_COMP_MAX_CORR_C;
    if (corr < -TC_LAG_COMP_MAX_CORR_C) corr = -TC_LAG_COMP_MAX_CORR_C;
    return m + corr;
}

/* Sweep from t0 to t1 at rate (C/s) with 1 s ticks; compares step to the reference bit for bit. */
static bool identical_sweep(float tau, float t0, float t1, float rate)
{
    tc_lag_comp_state_t st;
    ref_st_t r;
    memset(&st, 0, sizeof(st));
    memset(&r, 0, sizeof(r));
    bool same = true;
    float m = t0;
    for (int i = 0; i < 20000 && (rate > 0 ? m <= t1 : m >= t1); i++, m += rate) {
        float a = tc_lag_comp_step(&st, tau, m, true, 1.0f, NULL);
        float b = ref_step(&r, tau, m, 1.0f);
        if (memcmp(&a, &b, sizeof(float)) != 0) same = false;
    }
    return same;
}

/* The effective tau of the first capped release: min(configured, cap(T)) with the same table and arithmetic. */
static float ref_old_effective(float configured, float t)
{
    const float tt[4] = {600.0f, 900.0f, 1100.0f, 1250.0f};
    const float ss[4] = {60.0f, 31.0f, 20.0f, 15.0f};
    if (!(configured > 0.0f) || !isfinite(t)) return configured;
    float cap = ss[3];
    if (t <= tt[0]) cap = ss[0];
    else for (int i = 1; i < 4; i++) {
        if (t <= tt[i]) { float f = (t - tt[i - 1]) / (tt[i] - tt[i - 1]); cap = ss[i - 1] + f * (ss[i] - ss[i - 1]); break; }
    }
    return configured < cap ? configured : cap;
}

static void run_tc_lag_cap_tests(void)
{
    TEST_SECTION("tc_lag_comp effective tau cap");

    /* table points and interpolation */
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 20.0f), 60.0f, 1e-4f, "cap: 60 s far below 600 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 600.0f), 60.0f, 1e-4f, "cap: 60 s at 600 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 750.0f), 45.5f, 1e-3f, "cap: midpoint 600..900 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 900.0f), 31.0f, 1e-4f, "cap: 31 s at 900 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 1000.0f), 25.5f, 1e-3f, "cap: midpoint 900..1100 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 1100.0f), 20.0f, 1e-4f, "cap: 20 s at 1100 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 1175.0f), 17.5f, 1e-3f, "cap: midpoint 1100..1250 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 1250.0f), 15.0f, 1e-4f, "cap: 15 s at 1250 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, 1500.0f), 15.0f, 1e-4f, "cap: 15 s above 1250 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(60.0f, -50.0f), 60.0f, 1e-4f, "cap: 60 s below zero");
    /* configured below the cap is kept; 0 stays 0; non-finite keeps the configured value */
    TEST_CHECK(tc_lag_comp_effective_tau_s(10.0f, 1200.0f) == 10.0f, "cap: configured 10 s is below the cap, kept");
    TEST_CHECK(tc_lag_comp_effective_tau_s(15.0f, 1250.0f) == 15.0f, "cap: configured 15 s kept at 1250 C");
    TEST_CHECK(tc_lag_comp_effective_tau_s(0.0f, 1200.0f) == 0.0f, "cap: configured 0 stays 0");
    TEST_CHECK(tc_lag_comp_effective_tau_s(60.0f, NAN) == 60.0f, "cap: NaN reading gives the configured tau");
    TEST_CHECK(tc_lag_comp_effective_tau_s(60.0f, INFINITY) == 60.0f, "cap: inf reading gives the configured tau");
    {
        bool mono = true;
        float prev = 1e9f;
        for (float t = 0.0f; t <= 1400.0f; t += 5.0f) {
            float e = tc_lag_comp_effective_tau_s(60.0f, t);
            if (e > prev + 1e-4f || e > 60.0f + 1e-4f || e < 15.0f - 1e-4f) mono = false;
            prev = e;
        }
        TEST_CHECK(mono, "cap: never rises with temperature and stays within 15..60 s");
    }

    /* bit-identical where the cap does not bite */
    TEST_CHECK(identical_sweep(15.0f, 100.0f, 1300.0f, 0.1f), "pin: configured 15 s is bit-identical to the fixed-tau step 100..1300 C");
    TEST_CHECK(identical_sweep(10.0f, 100.0f, 1300.0f, 0.05f), "pin: configured 10 s is bit-identical 100..1300 C");
    TEST_CHECK(identical_sweep(60.0f, 20.0f, 600.0f, 0.1f), "pin: configured 60 s is bit-identical up to 600 C");
    TEST_CHECK(identical_sweep(30.0f, 20.0f, 600.0f, 0.2f), "pin: configured 30 s is bit-identical up to 600 C");

    /* sweep across the whole cap table: no reset, no outage flag, the filter stays continuous */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        bool any_reset = false;
        float m = 500.0f, maxjump = 0.0f, prev_corr = 0.0f;
        for (int i = 0; m <= 1300.0f; i++, m += 0.1f) {
            bool rst = false;
            (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, &rst);
            if (rst) any_reset = true;
            if (i > 50 && fabsf(st.corr_c - prev_corr) > maxjump) maxjump = fabsf(st.corr_c - prev_corr);
            prev_corr = st.corr_c;
        }
        TEST_CHECK(!any_reset, "sweep 500..1300 C at 0.1 C/s, configured 60: out_reset never set (no outage flag)");
        TEST_CHECK(st.resets == 0u, "sweep 500..1300 C: the filter was never reset");
        TEST_CHECK(maxjump < 0.5f, "sweep: the correction moves smoothly while the effective tau moves");
    }

    /* the lead settles near effective_tau * rate at a steady ramp */
    {
        const float temps[] = {700.0f, 1000.0f, 1250.0f};
        const float rate = 0.1f;
        for (unsigned k = 0; k < 3; k++) {
            tc_lag_comp_state_t st;
            memset(&st, 0, sizeof(st));
            float m = temps[k] - 600.0f * rate; /* 600 s of ramp ending at temps[k], well past the filter settle */
            for (int i = 0; i < 600; i++, m += rate) {
                (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, NULL);
            }
            float want = tc_lag_comp_effective_tau_s(60.0f, temps[k]) * rate;
            TEST_CHECK_NEAR(st.corr_c, want, 0.35f, "ramp lead settles near effective tau * rate at 700/1000/1250 C");
        }
    }

    /* a setting above 60 s: effective = min(60, configured, cap x clamp(configured / 60, 1, 1.5)); 90 and above all act as 90 */
    {
        const float temps[] = {500.0f, 600.0f, 900.0f, 1100.0f, 1250.0f};
        const float cfgs[] = {61.0f, 75.0f, 90.0f, 120.0f, 240.0f, 600.0f};
        const float cap_at[] = {60.0f, 60.0f, 31.0f, 20.0f, 15.0f};
        for (unsigned k = 0; k < 6; k++) {
            for (unsigned j = 0; j < 5; j++) {
                float mult = cfgs[k] / 60.0f;
                if (mult > 1.5f) mult = 1.5f;
                float want = cap_at[j] * mult;
                if (want > 60.0f) want = 60.0f;
                float got = tc_lag_comp_effective_tau_s(cfgs[k], temps[j]);
                char msg[96];
                snprintf(msg, sizeof msg, "setting %.0f s at %.0f C: %.3f s", cfgs[k], temps[j], want);
                TEST_CHECK_NEAR(got, want, 2e-3f, msg);
            }
        }
    }
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(90.0f, 20.0f), 60.0f, 1e-4f, "90 s: 60 s cold");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(90.0f, 900.0f), 46.5f, 1e-3f, "90 s: 46.5 s at 900 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(90.0f, 1100.0f), 30.0f, 1e-3f, "90 s: 30 s at 1100 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(90.0f, 1250.0f), 22.5f, 1e-3f, "90 s: 22.5 s at 1250 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(90.0f, 1400.0f), 22.5f, 1e-3f, "90 s: 22.5 s above 1250 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(240.0f, 1250.0f), 22.5f, 1e-3f, "240 s acts as 90 s: 22.5 s at 1250 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(600.0f, 900.0f), 46.5f, 1e-3f, "600 s acts as 90 s: 46.5 s at 900 C");
    TEST_CHECK_NEAR(tc_lag_comp_effective_tau_s(75.0f, 1250.0f), 18.75f, 1e-3f, "75 s: 18.75 s at 1250 C (linear between 60 and 90)");
    {
        bool bounded = true, grows = true, cont_set = true, cont_t = true, flat = true;
        for (float cfg = 61.0f; cfg <= 600.0f; cfg += 1.0f) {
            float prev = -1.0f;
            for (float t = 0.0f; t <= 1400.0f; t += 5.0f) {
                float e = tc_lag_comp_effective_tau_s(cfg, t);
                if (e > 60.0f + 1e-4f || e > cfg + 1e-4f) bounded = false;
                if (e > 1.5f * tc_lag_comp_effective_tau_s(60.0f, t) + 1e-3f) bounded = false;
                if (prev >= 0.0f && fabsf(e - prev) > 1.0f) cont_t = false; /* at most 60 s over 900 C of 5 C steps */
                prev = e;
            }
            if (tc_lag_comp_effective_tau_s(cfg + 1.0f, 1250.0f) + 1e-4f < tc_lag_comp_effective_tau_s(cfg, 1250.0f)) grows = false;
            if (cfg >= 90.0f && tc_lag_comp_effective_tau_s(cfg, 1100.0f) != tc_lag_comp_effective_tau_s(90.0f, 1100.0f)) flat = false;
        }
        /* continuity in the setting at 60 and 90 */
        for (float t = 100.0f; t <= 1300.0f; t += 50.0f) {
            if (fabsf(tc_lag_comp_effective_tau_s(60.001f, t) - tc_lag_comp_effective_tau_s(60.0f, t)) > 1e-3f) cont_set = false;
            if (fabsf(tc_lag_comp_effective_tau_s(90.001f, t) - tc_lag_comp_effective_tau_s(90.0f, t)) > 1e-3f) cont_set = false;
            if (fabsf(tc_lag_comp_effective_tau_s(89.999f, t) - tc_lag_comp_effective_tau_s(90.0f, t)) > 1e-3f) cont_set = false;
        }
        TEST_CHECK(bounded, "above 60 s: never above 60 s, the setting, or 1.5 x the curve");
        TEST_CHECK(grows, "above 60 s: a larger setting never gives a smaller hot lead");
        TEST_CHECK(cont_set, "continuous in the setting at 60 and 90 s");
        TEST_CHECK(cont_t, "continuous in temperature for settings above 60 s");
        TEST_CHECK(flat, "settings from 90 s up are all the same as 90 s");
    }

    /* up to 60 s: exactly the plain min(configured, cap), bit for bit, 20..1300 C at 1 C steps */
    {
        const float cfgs[] = {5.0f, 15.0f, 20.0f, 45.0f, 60.0f};
        bool same = true;
        for (unsigned k = 0; k < 5; k++) {
            for (float t = 20.0f; t <= 1300.0f; t += 1.0f) {
                float old = ref_old_effective(cfgs[k], t);
                float now = tc_lag_comp_effective_tau_s(cfgs[k], t);
                if (memcmp(&old, &now, sizeof(float)) != 0) same = false;
            }
        }
        TEST_CHECK(same, "configured 5/15/20/45/60: effective tau equals the old min(configured, cap) bit for bit, 20..1300 C");
    }

    /* the derivative filter follows the effective tau too: at 1260 C (cap 15 s, filter 5 s) the lead reaches
     * about 90% of tau_eff * rate within 20 s of a ramp starting; a filter built on the configured 60 s would
     * (tf 15 s) reach under 40% */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float m = 1260.0f;
        for (int i = 0; i < 100; i++) (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, NULL);
        for (int i = 0; i < 20; i++) {
            m += 0.1f;
            (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, NULL);
        }
        TEST_CHECK(st.corr_c > 0.8f * 15.0f * 0.1f, "filter time constant follows the capped tau (fast lead build-up at 1260 C)");
    }

    /* a change of the CONFIGURED tau still resets */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float m = 800.0f;
        for (int i = 0; i < 200; i++, m += 0.1f) (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, NULL);
        bool rst = false;
        float est = tc_lag_comp_step(&st, 45.0f, m, true, 1.0f, &rst);
        TEST_CHECK(rst && st.resets == 1u && est == m, "configured tau change resets the filter and reports it");
    }
}

void run_test_tc_lag_comp(void)
{
    TEST_SECTION("tc_lag_comp");

    /* tcdrop LOW 4: a held tick freezes the filter (no rate from a repeated value); the next live tick's rate spans the held time */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float m = 100.0f;
        for (int i = 0; i < 400; i++, m += 0.3f) (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, NULL);
        const float corr0 = st.corr_c;
        TEST_CHECK(corr0 > 5.0f, "setup: a 0.3 C/s ramp on a 60 s tube has a clear lead correction (below the correction clamp)");
        const float held_m = m - 1.0f;
        float est = 0.0f;
        for (int i = 0; i < 4; i++) est = tc_lag_comp_hold(&st, held_m, 1.0f);
        TEST_CHECK(fabsf(st.corr_c - corr0) < 1e-6f && fabsf(est - (held_m + corr0)) < 1e-4f, "held ticks keep the correction and the filter state (the estimate carries on)");
        m += 4.0f * 0.3f;
        bool rst = false;
        (void)tc_lag_comp_step(&st, 60.0f, m, true, 1.0f, &rst);
        TEST_CHECK(!rst && fabsf(st.corr_c - corr0) < 0.002f * corr0, "the next live tick's rate spans the held time: the correction is still the ramp's, not collapsed by 4 zero-rate samples");
    }

    /* tau 0: exact passthrough, correction stays 0, never primes. */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        bool exact = true;
        float m = 20.0f;
        for (int i = 0; i < 500; i++) {
            m += (i % 7 == 0) ? 3.3f : 0.17f;
            bool r = true;
            float est = tc_lag_comp_step(&st, 0.0f, m, true, 1.0f, &r);
            if (memcmp(&est, &m, sizeof(float)) != 0 || st.corr_c != 0.0f || r) exact = false;
        }
        TEST_CHECK(exact, "tau 0 returns the input bit-for-bit with zero correction and no reset");
        TEST_CHECK(!st.primed, "tau 0 never primes the filter");
        float n = NAN;
        TEST_CHECK(isnan(tc_lag_comp_step(&st, 0.0f, n, false, 1.0f, NULL)), "tau 0 passes NaN through");
    }

    /* Steady ramp: estimate converges to meas + tau * rate. */
    {
        const float taus[] = {20.0f, 40.0f, 60.0f}; /* at or below the 60 s cap that applies up to 600 C (this ramp ends near 200 C) */
        for (unsigned k = 0; k < sizeof(taus) / sizeof(taus[0]); k++) {
            tc_lag_comp_state_t st;
            memset(&st, 0, sizeof(st));
            float rate = 300.0f / 3600.0f; /* 300 C/h */
            float last = 0.0f;
            float est = ramp(&st, taus[k], 100.0f, rate, 1.0f, 1200, &last);
            TEST_CHECK_NEAR(est - last, taus[k] * rate, 0.05f * taus[k] * rate,
                            "ramp: correction converges to tau * dT/dt");
        }
    }

    /* Clamp: a fast rise through a long tau never moves the estimate more
     * than TC_LAG_COMP_MAX_CORR_C from the reading. */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float last = 0.0f;
        float est = ramp(&st, 60.0f, 20.0f, 2.0f, 1.0f, 250, &last); /* 2 C/s through 60 s would lead 120 C; tau 600 would be capped to 60 s anyway */
        TEST_CHECK_NEAR(est - last, TC_LAG_COMP_MAX_CORR_C, 1e-3f, "clamp holds at +60 C on a 2 C/s rise");
        memset(&st, 0, sizeof(st));
        est = ramp(&st, 60.0f, 590.0f, -2.0f, 1.0f, 250, &last);
        TEST_CHECK_NEAR(est - last, -TC_LAG_COMP_MAX_CORR_C, 1e-3f, "clamp holds at -60 C on a 2 C/s fall");
    }

    /* Reset triggers: each drops to raw, reports out_reset, then re-grows. */
    {
        for (int trig = 0; trig < 5; trig++) {
            tc_lag_comp_state_t st;
            memset(&st, 0, sizeof(st));
            float last = 0.0f;
            (void)ramp(&st, 180.0f, 100.0f, 0.1f, 1.0f, 300, &last);
            TEST_CHECK(st.corr_c > 1.0f, "reset setup: correction built up");
            uint32_t resets0 = st.resets;
            bool r = false;
            float m = last + 0.1f;
            float tau = 180.0f, dt = 1.0f;
            bool valid = true;
            if (trig == 0) valid = false;
            if (trig == 1) m = NAN;
            if (trig == 2) dt = TC_LAG_COMP_MAX_DT_S + 1.0f;
            if (trig == 3) m = last + TC_LAG_COMP_GLITCH_C + 1.0f;
            if (trig == 4) tau = 181.0f;
            if (trig == 3) {
                /* First tick of a jump is held: raw out, no correction, no reset yet. */
                float held = tc_lag_comp_step(&st, tau, m, valid, dt, &r);
                TEST_CHECK(held == m && st.corr_c == 0.0f && st.resets == resets0 && r,
                           "glitch tick 1: held (raw out, corr 0, PID re-base asked, filter kept)");
                r = false;
                m += 0.1f; /* the jump persists: a real step */
            }
            float est = tc_lag_comp_step(&st, tau, m, valid, dt, &r);
            TEST_CHECK(r || trig == 3, "reset trigger reports out_reset when a correction was discarded");
            TEST_CHECK(st.resets == resets0 + 1u, "reset trigger bumps the reset counter");
            TEST_CHECK(st.corr_c == 0.0f, "reset trigger zeroes the correction");
            if (valid && isfinite(m)) {
                TEST_CHECK(est == m, "first tick after a reset returns the raw reading");
            } else {
                TEST_CHECK(!st.primed, "invalid reading leaves the filter unprimed");
            }
        }
        /* Turning tau off with a correction in flight is also a reset. */
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float last = 0.0f;
        (void)ramp(&st, 120.0f, 100.0f, 0.1f, 1.0f, 300, &last);
        bool r = false;
        float m = last + 0.1f;
        TEST_CHECK(tc_lag_comp_step(&st, 0.0f, m, true, 1.0f, &r) == m && r, "tau 0 after use resets and passes through");
        /* An unprimed reset (no correction) does not ask for a PID re-base. */
        r = true;
        memset(&st, 0, sizeof(st));
        (void)tc_lag_comp_step(&st, 120.0f, 50.0f, true, 1.0f, &r);
        TEST_CHECK(!r, "priming tick is not a reset");
    }

    /* A lone one-tick spike is held, not a reset: the correction is back on
     * the very next tick, close to where it was. */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float last = 0.0f;
        (void)ramp(&st, 180.0f, 100.0f, 0.1f, 1.0f, 300, &last);
        float before = st.corr_c;
        uint32_t resets0 = st.resets;
        (void)tc_lag_comp_step(&st, 180.0f, last + 0.1f + 15.0f, true, 1.0f, NULL);
        (void)tc_lag_comp_step(&st, 180.0f, last + 0.3f, true, 1.0f, NULL);
        TEST_CHECK(st.resets == resets0, "lone spike: no filter reset");
        TEST_CHECK_NEAR(st.corr_c, before, 0.1f * before, "lone spike: correction resumes where it was");
    }

    /* Filter time constant bounds. */
    TEST_CHECK_NEAR(tc_lag_comp_filter_tau_s(4.0f), 5.0f, 1e-6f, "tf floor 5 s");
    TEST_CHECK_NEAR(tc_lag_comp_filter_tau_s(120.0f), 30.0f, 1e-6f, "tf = tau/4");
    TEST_CHECK_NEAR(tc_lag_comp_filter_tau_s(600.0f), 60.0f, 1e-6f, "tf ceiling 60 s");

    /* Noise: 0.25 C peak-to-peak alternating noise on a hold stays small. */
    {
        tc_lag_comp_state_t st;
        memset(&st, 0, sizeof(st));
        float worst = 0.0f;
        for (int i = 0; i < 2000; i++) {
            float m = 1000.0f + ((i & 1) ? 0.125f : -0.125f);
            float est = tc_lag_comp_step(&st, 300.0f, m, true, 1.0f, NULL);
            if (i > 100 && fabsf(est - 1000.0f) > worst) worst = fabsf(est - 1000.0f);
        }
        TEST_CHECK(worst < 2.0f, "tau 300: alternating 0.25 C noise amplified to under 2 C");
    }

    TEST_SECTION("thermal_guard lead_c (sheath compensation)");

    /* Guard 5: raw + max(0, lead) -- a positive lead trips earlier, a
     * negative lead never hides a raw over-limit, NaN lead is 0. */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_input_t in = guard_in();

        thermal_guard_reset(&s);
        in.measurement_c = 1296.0f;
        in.lead_c = 5.0f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) && s.reason == THERMAL_GUARD_TRIP_MAX_TEMP,
                   "guard 5 trips on raw 1296 + lead 5 over a 1300 ceiling");

        thermal_guard_reset(&s);
        in.lead_c = 0.0f;
        TEST_CHECK(!thermal_guard_tick(&s, &cfg, &in), "guard 5 does not trip on raw 1296 with lead 0");

        thermal_guard_reset(&s);
        in.measurement_c = 1301.0f;
        in.lead_c = -50.0f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) && s.reason == THERMAL_GUARD_TRIP_MAX_TEMP,
                   "guard 5: negative lead never hides a raw over-limit");

        thermal_guard_reset(&s);
        in.measurement_c = 1299.0f;
        in.lead_c = NAN;
        TEST_CHECK(!thermal_guard_tick(&s, &cfg, &in), "guard 5: NaN lead is treated as 0");
    }

    /* Guard 1: a growing lead must not delay heating-failed (the guard uses
     * the smaller of the raw and compensated window rise). */
    {
        thermal_guard_trip_t r0, r1;
        int t0 = ticks_to_trip(10.0f, 500.0f, 1.0f, 20.0f, 0.01f, 0.0f, 200, &r0);
        int t1 = ticks_to_trip(10.0f, 500.0f, 1.0f, 20.0f, 0.01f, 2.0f, 200, &r1);
        TEST_CHECK(r0 == THERMAL_GUARD_TRIP_HEATING_FAILED, "guard 1 baseline trips");
        TEST_CHECK(r1 == THERMAL_GUARD_TRIP_HEATING_FAILED && t1 <= t0,
                   "guard 1: a rising lead never trips later than raw");
        int t2 = ticks_to_trip(10.0f, 500.0f, 1.0f, 20.0f, 0.01f, -2.0f, 200, &r1);
        TEST_CHECK(r1 == THERMAL_GUARD_TRIP_HEATING_FAILED && t2 <= t0,
                   "guard 1: a falling lead never trips later than raw");
    }

    /* Guard 3: runaway with heat off -- the lead only ever makes it earlier. */
    {
        thermal_guard_trip_t r0, r1;
        int t0 = ticks_to_trip(0.5f, 20.0f, 0.0f, 200.0f, 3.0f, 0.0f, 200, &r0);
        int t1 = ticks_to_trip(0.5f, 20.0f, 0.0f, 200.0f, 3.0f, 3.0f, 200, &r1);
        int t2 = ticks_to_trip(0.5f, 20.0f, 0.0f, 200.0f, 3.0f, -3.0f, 200, &r1);
        TEST_CHECK(r0 == THERMAL_GUARD_TRIP_RUNAWAY, "guard 3 baseline trips");
        TEST_CHECK(t1 == t0, "guard 3 (g3lag): the lead term no longer changes the trip time");
        TEST_CHECK(r1 == THERMAL_GUARD_TRIP_RUNAWAY && t2 == t0, "guard 3 (g3lag): a falling lead does not change the trip");
        /* A slow raw rise just under the threshold plus a strong lead trips:
         * the compensated rise is what the kiln is really doing. */
        int t3 = ticks_to_trip(0.5f, 20.0f, 0.0f, 200.0f, 0.0f, 3.0f, 200, &r1);
        int t4 = ticks_to_trip(0.5f, 20.0f, 0.0f, 200.0f, 0.0f, 0.0f, 200, &r0);
        TEST_CHECK(t3 >= t4 || r1 != THERMAL_GUARD_TRIP_RUNAWAY, "guard 3 (g3lag): lead alone no longer reveals a hidden rise");
    }

    /* Guard 3, each check on its own: raw flat, only the lead rises. With the
     * rate check disabled (huge rate) the margin check alone must still see
     * the compensated rise, and with the margin disabled the rate check must. */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        for (int which = 0; which < 2; which++) {
            cfg.runaway_rate_c_per_min = which == 0 ? 1e6f : 0.0f;
            cfg.runaway_margin_c = which == 0 ? 0.0f : 1e6f;
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = guard_in();
            in.setpoint_c = 20.0f;
            in.commanded_duty = 0.0f;
            in.measurement_c = 200.0f;
            bool tripped = false;
            for (int i = 0; i < 400 && !tripped; i++) {
                in.lead_c = 0.5f * (float)i; /* 30 C/min compensated rise, raw flat */
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(!(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY),
                       which == 0 ? "guard 3 margin check ignores the compensated rise (g3lag)"
                                  : "guard 3 rate check ignores the compensated rise (g3lag)");
            thermal_guard_reset(&s);
            in.measurement_c = 200.0f;
            tripped = false;
            for (int i = 0; i < 400 && !tripped; i++) {
                in.lead_c = 0.0f;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(!(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY), which == 0 ? "guard 3 margin: flat raw, no lead, no trip"
                                            : "guard 3 rate: flat raw, no lead, no trip");
        }
    }
    run_tc_lag_cap_tests();
}
