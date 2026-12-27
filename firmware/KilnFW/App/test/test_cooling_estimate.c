#include "test_common.h"
#include "../drivers/control/cooling_estimate.h"
#include "fixtures/cooldown_real_2026_12_26.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define AMB 20.0f
#define SAFE 93.0f

static cooling_est_t *mk(void)
{
    cooling_est_t *e = (cooling_est_t *)malloc(sizeof(*e));
    cooling_est_reset(e);
    return e;
}

/* A firing runs, then ends; one sample per minute from then on. */
static void end_run(cooling_est_t *e, float t0, uint32_t *now)
{
    cooling_est_sample(e, true, true, t0, true, SAFE, AMB, (*now)++ * 60u);
}

static void feed(cooling_est_t *e, const float *v, int from, int to, uint32_t *now)
{
    for (int i = from; i < to; i++) cooling_est_sample(e, false, true, v[i], false, SAFE, AMB, (*now)++ * 60u);
}

/* Synthetic kiln: dE/dt = -(a + b E) E, per minute steps of 1/60 h. */
static float synth(float t_c, float a_h, float b_h, int minutes)
{
    float e = t_c - AMB;
    for (int i = 0; i < minutes; i++) e -= (a_h + b_h * e) * e / 60.0f;
    return e + AMB;
}

static int minute_below(const float *v, int n, float thr)
{
    for (int i = 0; i < n; i++)
        if (v[i] <= thr) return i;
    return -1;
}

void run_test_cooling_estimate(void)
{
    TEST_SECTION("cooling_estimate -- the real cooldown of 2026-12-26, series rules, model fit, kiln-size default, rounding");
    /* The real cooldown: ask after 0.5, 1, 2, 3, 4 h for the minute the hottest zone passes 500, 400 and 350 C (all reached in the log;
     * 93 C is not, the log ends at 305 C). One kiln, one run. */
    {
        const float thr[3] = {500.0f, 400.0f, 350.0f};
        const int ask_min[5] = {30, 60, 120, 180, 240};
        const int tol_min[5] = {15, 10, 10, 8, 8};
        for (int ti = 0; ti < 3; ti++) {
            const int truth = minute_below(COOLDOWN_REAL_C, COOLDOWN_REAL_N, thr[ti]);
            TEST_CHECK(truth > 0, "real cooldown reaches the threshold");
            for (int ai = 0; ai < 5; ai++) {
                if (ask_min[ai] + 5 >= truth) continue;
                cooling_est_t *e = mk();
                uint32_t now = 0;
                end_run(e, 950.0f, &now);
                feed(e, COOLDOWN_REAL_C, 0, ask_min[ai] + 1, &now);
                cooling_info_t in;
                cooling_est_get(e, thr[ti], AMB, NULL, &in);
                TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid, "real cooldown: cooling with a time");
                const double err_min = (double)in.eta_s / 60.0 + ask_min[ai] - truth;
                TEST_CHECK(fabs(err_min) <= tol_min[ai], "real cooldown: predicted crossing within tolerance of the truth");
                printf("  rescore: threshold %.0f C, asked at %3d min: shown minus truth %+.1f min%s\n", thr[ti], ask_min[ai], err_min,
                       fabs(err_min) > tol_min[ai] ? "  <-- OUT" : "");
                free(e);
            }
        }
        /* The rate now is the measured one: about 175 C/h at one hour on the real data. */
        cooling_est_t *e = mk();
        uint32_t now = 0;
        end_run(e, 950.0f, &now);
        feed(e, COOLDOWN_REAL_C, 0, 61, &now);
        cooling_info_t in;
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.rate_valid && in.rate_c_per_h > 160.0f && in.rate_c_per_h < 190.0f, "rate after 1 h is about 175 C/h");
        free(e);
    }

    /* States: none before the run ends, measuring in the first minutes, cooling, safe, back to none after 12 h. */
    {
        cooling_est_t *e = mk();
        cooling_info_t in;
        uint32_t now = 0;
        cooling_est_sample(e, false, true, 400.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE, "no run has ended: no banner");
        end_run(e, 400.0f, &now);
        float t = 400.0f;
        for (int i = 0; i < 4; i++) {
            t = synth(t, 0.2f, 0.0f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_MEASURING && !in.eta_valid, "first minutes: measuring, no time");
        for (int i = 0; i < 30; i++) {
            t = synth(t, 0.2f, 0.0f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid && in.eta_s > 0, "after 30 min: cooling with a time");
        const uint32_t ask_s = now * 60u;
        /* run on to below the safe temperature */
        int guard = 0;
        while (t >= SAFE && guard++ < 6000) {
            t = synth(t, 0.2f, 0.0f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state != COOLING_SAFE, "ONE sample below the limit is not enough for state 3 (H1c: a person relies on it)");
        for (int i = 0; i < 2; i++) cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_SAFE && in.sensor == 0, "three samples (3 minutes) below the safe temperature: state 3");
        (void)ask_s;
        for (int i = 0; i < 12 * 60 + 5; i++) cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE, "12 h after safe: the banner is gone");
        free(e);
    }

    /* Rules: relay on, rising reading, no valid zone, new run. */
    {
        cooling_est_t *e = mk();
        cooling_info_t in;
        uint32_t now = 0;
        end_run(e, 600.0f, &now);
        float t = 600.0f;
        for (int i = 0; i < 40; i++) {
            t = synth(t, 0.2f, 0.0f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid, "setup: cooling");
        cooling_est_sample(e, false, true, t, true, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE && !in.eta_valid, "a relay is on: no estimate");
        for (int i = 0; i < 40; i++) {
            t = synth(t, 0.2f, 0.0f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid, "relay off again: a new series, cooling again after the measuring minutes");
        /* rising */
        cooling_est_sample(e, false, true, t + 6.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING, "L3: ONE sample above the rise limit is noise: still cooling");
        cooling_est_sample(e, false, true, t + 6.5f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE && !in.eta_valid, "the reading rises in two samples in a row: no time stated");
        TEST_CHECK(in.hot_c > t, "state 0 carries the last reading (M2: the page derives the done part from it)");
        /* no valid zone */
        cooling_est_sample(e, false, false, 0.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE, "no valid thermocouple: no estimate");
        /* a new run clears the banner */
        cooling_est_sample(e, true, true, 300.0f, true, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE, "next start: banner gone");
        free(e);
    }


    /* Controller switched off during a cooling and on again later (RAM state gone): a cold kiln shows nothing old; a still-hot falling
     * kiln shows measuring first, and a time only once a rate was measured again. */
    {
        cooling_est_t *e = mk();
        cooling_info_t in;
        uint32_t now = 0;
        for (int i = 0; i < 40; i++) cooling_est_sample(e, false, true, 28.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE, "restart with a cold kiln: no banner, nothing old");
        cooling_est_reset(e);
        now = 0;
        cooling_est_sample(e, false, true, 300.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE && !in.eta_valid, "restart on a hot kiln: no time at the first reading");
        feed(e, COOLDOWN_REAL_C + 250, 0, 14, &now);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(!in.eta_valid, "restart on a hot kiln: still no time before a rate was measured");
        feed(e, COOLDOWN_REAL_C + 250, 14, 40, &now);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid, "restart on a hot kiln: a time after the rate was measured again");
        free(e);
    }

    /* Hottest valid zone, lost thermocouple ignored. */
    {
        const float t3[3] = {410.0f, 455.0f, 430.0f};
        const bool ok_all[3] = {true, true, true};
        const bool ok_lost[3] = {true, false, true};
        float h = 0.0f;
        TEST_CHECK(cooling_hottest(t3, ok_all, 3, &h) && h == 455.0f, "hottest zone counts");
        TEST_CHECK(cooling_hottest(t3, ok_lost, 3, &h) && h == 430.0f, "a lost thermocouple is ignored");
        const bool none[3] = {false, false, false};
        TEST_CHECK(!cooling_hottest(t3, none, 3, &h), "no valid thermocouple: no hottest");
        const float one[1] = {222.0f};
        const bool one_ok[1] = {true};
        TEST_CHECK(cooling_hottest(one, one_ok, 1, &h) && h == 222.0f, "one-zone kiln");
    }

    /* The kiln's own rate (the shape of real kilns, k rising with temperature): a small fast kiln (0.8 per h) and a big slow one (0.08 per h) are both followed; a lid opened at minute 90 speeds
     * the cooling up and the estimate follows within 20 minutes. */
    {
        const float ks[2] = {0.8f, 0.08f};
        for (int ki = 0; ki < 2; ki++) {
            cooling_est_t *e = mk();
            uint32_t now = 0;
            end_run(e, 800.0f, &now);
            float t = 800.0f;
            const int ask = ki == 0 ? 20 : 120;
            for (int i = 0; i < ask; i++) {
                t = synth(t, ks[ki] * 0.8f, ks[ki] * 0.2f / 500.0f, 1);
                cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
            }
            cooling_info_t in;
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            float tt = t;
            int truth = 0;
            while (tt > SAFE && truth < 100000) { tt = synth(tt, ks[ki] * 0.8f, ks[ki] * 0.2f / 500.0f, 1); truth++; }
            TEST_CHECK(in.eta_valid, "own rate: has a time");
            const double err = fabs((double)in.eta_s / 60.0 - truth) / (double)truth;
            TEST_CHECK(err < 0.10, "own rate: time within 10 percent");
            printf("  own rate k=%.2f asked at %d min: eta %.0f min truth %d err %.1f%%\n", ks[ki], ask, in.eta_s / 60.0, truth, err * 100.0);
            free(e);
        }
        cooling_est_t *e = mk();
        uint32_t now = 0;
        end_run(e, 900.0f, &now);
        float t = 900.0f;
        for (int i = 0; i < 90; i++) {
            t = synth(t, 0.2f, 0.0f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_info_t before;
        cooling_est_get(e, SAFE, AMB, NULL, &before);
        for (int i = 0; i < 25; i++) {
            t = synth(t, 0.4f, 0.0f, 1); /* lid open: twice the rate */
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_info_t after;
        cooling_est_get(e, SAFE, AMB, NULL, &after);
        float tt = t;
        int truth = 0;
        while (tt > SAFE && truth < 100000) { tt = synth(tt, 0.4f, 0.0f, 1); truth++; }
        TEST_CHECK(after.eta_valid && after.eta_s < before.eta_s, "lid opened: the estimate gets shorter");
        TEST_CHECK(fabs((double)after.eta_s / 60.0 - truth) / (double)truth < 0.15, "lid opened: within 15 percent of the faster cooling");
        free(e);
    }

    /* Complete cooldown makes a model once; the model's duration matches the real series; a restart after the end begins a new series. */
    {
        cooling_est_t *e = mk();
        uint32_t now = 0;
        end_run(e, 950.0f, &now);
        float t = 950.0f;
        int n = 0;
        while (t >= SAFE && n < 6000) {
            t = synth(t, 0.17f, 0.0001f, 1);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
            n++;
        }
        for (int i = 0; i < 3; i++) cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u); /* the 3-sample rule ends the cooldown */
        cooling_model_t m;
        TEST_CHECK(cooling_est_take_model(e, &m) && m.src == COOLING_SRC_MEASURED && cooling_model_valid(&m), "a complete cooldown yields a model");
        TEST_CHECK(!cooling_est_take_model(e, &m), "taken once");
        TEST_CHECK_NEAR((double)m.a_per_h, 0.17, 0.02, "model a");
        const uint32_t d = cooling_model_duration_s(&m, 950.0f, SAFE, AMB);
        TEST_CHECK(fabs((double)d / 60.0 - n) / n < 0.05, "model duration is the cooldown's");
        free(e);
    }

    /* ---- COOLING fix round: H1 (a low or glitching reading is never "safe"), H2 (a lost zone), J7, one-thermocouple kilns, L3, L4, L5 ---- */
    {
        /* H1: the real cooldown for 60 minutes, then the only thermocouple reads 25 C (shorted or fallen out), and stays so. */
        cooling_est_t *e = mk();
        uint32_t now = 0;
        cooling_info_t in;
        end_run(e, 950.0f, &now);
        feed(e, COOLDOWN_REAL_C, 0, 60, &now);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.sensor == 0, "H1 setup: cooling, no flag");
        bool ever_safe = false, flagged = false;
        for (int i = 0; i < 8 * 60; i++) { /* 8 hours at 25 C */
            cooling_est_sample(e, false, true, 25.0f, false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            if (in.state == COOLING_SAFE) ever_safe = true;
            if (i == 0) flagged = in.sensor == 1u && in.state == COOLING_MEASURING && !in.eta_valid;
        }
        TEST_CHECK(flagged, "H1: the next sample after the fall: flag 1, measuring, no time");
        TEST_CHECK(!ever_safe && in.sensor == 1u, "H1: a thermocouple that stays at 25 C never turns into 'safe' by itself (8 h) and the flag stays");
        /* a partial short (15 percent of the excess) takes the same path */
        e = mk(); now = 0;
        end_run(e, 950.0f, &now);
        feed(e, COOLDOWN_REAL_C, 0, 60, &now);
        const float ex = COOLDOWN_REAL_C[59] - AMB;
        ever_safe = false;
        for (int i = 0; i < 6 * 60; i++) {
            cooling_est_sample(e, false, true, AMB + 0.15f * ex * 0.5f, false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            if (in.state == COOLING_SAFE) ever_safe = true;
        }
        TEST_CHECK(!ever_safe && in.sensor == 1u, "H1: a partial short (a reading at 15 percent of the excess) is never 'safe' either");
        /* one glitch sample: flagged, clears after 3 plausible samples, never 'safe' at 600 C */
        e = mk(); now = 0;
        end_run(e, 950.0f, &now);
        feed(e, COOLDOWN_REAL_C, 0, 60, &now);
        cooling_est_sample(e, false, true, 25.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 1u, "H1: a one-minute glitch to 25 C sets the flag");
        feed(e, COOLDOWN_REAL_C, 61, 70, &now);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 0u && in.state != COOLING_SAFE, "H1: the reading is plausible again (3 samples): the flag is gone, still not 'safe'");
        feed(e, COOLDOWN_REAL_C, 70, 130, &now);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid, "H1: after the glitch the estimate comes back on its own");
        /* the fast-fall limit: the real maximum (5.5 C/min) and a lid opened on a small kiln (3 percent a minute) do not trip it */
        e = mk(); now = 0;
        end_run(e, 950.0f, &now);
        float t = 600.0f;
        for (int i = 0; i < 40; i++) {
            t -= 0.03f * (t - AMB);
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 1u, "H1 (reference rule): a fall of 3 percent of the excess a minute (1.8 per hour, a lid opened on a small kiln) is faster than 0.6 per hour: a text-only flag 1, documented in docs/COOLING.md");
        e = mk(); now = 0;
        end_run(e, 950.0f, &now);
        t = 600.0f;
        for (int i = 0; i < 90; i++) {
            t -= 0.005f * (t - AMB); /* 0.3 per hour: a fast real kiln */
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 0u, "H1: a fall of 0.5 percent of the excess a minute (0.3 per hour, a fast kiln) is no alarm");
        /* a one-thermocouple kiln, lid opened late and fast: a text-only flag, then everything recovers */
        e = mk(); now = 0;
        end_run(e, 400.0f, &now);
        t = 300.0f;
        for (int i = 0; i < 30; i++) { t -= 0.01f * (t - AMB); cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u); }
        for (int i = 0; i < 4; i++) { t -= 40.0f; if (t < 80.0f) t = 80.0f; cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u); }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state != COOLING_SAFE, "one-thermocouple kiln: a violent fall (lid) is flagged, not 'safe' at once");
        free(e);
    }

    /* "Safe": 3 samples, a 2 C release band (the state must not flicker near the limit), and the maximum counts every sensor. */
    {
        cooling_est_t *e = mk();
        uint32_t now = 0;
        cooling_info_t in;
        end_run(e, 100.0f, &now);
        float t = 100.0f;
        for (int i = 0; i < 10; i++) { t = synth(t, 0.2f, 0.0f, 1); cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u); }
        const float seq[] = {92.0f, 92.5f, 92.0f, 93.5f, 92.0f, 93.5f, 92.5f, 92.0f}; /* noise around the limit: 93 */
        int changes = 0;
        cooling_state_t prev = COOLING_NONE;
        for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
            cooling_est_sample(e, false, true, seq[i], false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            if (i > 0 && in.state == COOLING_SAFE && prev != COOLING_SAFE) changes++;
            if (i > 3 && prev == COOLING_SAFE && in.state != COOLING_SAFE) changes += 10;
            prev = in.state;
        }
        TEST_CHECK(changes == 1 && in.state == COOLING_SAFE, "release band: noise of 0.5 C around the limit gives ONE change to 'safe', no flicker");
        cooling_est_sample(e, false, true, SAFE + 2.5f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state != COOLING_SAFE, "2.5 C above the limit: 'safe' is released");
        free(e);
    }

    /* H2 and J7: several zones. */
    {
        cooling_est_t *e = mk();
        cooling_info_t in;
        uint32_t now = 0;
        cooling_in_t cin;
        memset(&cin, 0, sizeof cin);
        cin.zone_expect = 7u; /* H2a: the configured zones, not the ones valid at the first sample */
        /* run ends with three zones valid; zone 1 reads hottest */
        cooling_est_sample_in(e, true, NULL, false, SAFE, AMB, now++ * 60u);
        for (int i = 0; i < 200; i++) {
            const float base = COOLDOWN_REAL_C[i];
            cin.zone_mask = 7u;
            cin.zone_c[0] = base - 12.0f; cin.zone_c[1] = base; cin.zone_c[2] = base - 25.0f;
            cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_COOLING && in.eta_valid && in.sensor == 0u, "H2 setup: three zones, cooling, no flag");
        const uint32_t eta_before = in.eta_s;
        /* the hottest zone's thermocouple is lost at minute 200: the step is NOT cooling, the flag is 2, no time */
        bool eta_while_missing = false;
        float zlo0 = 0.0f, zlo2 = 0.0f;
        for (int i = 200; i < COOLDOWN_REAL_N; i++) {
            const float base = COOLDOWN_REAL_C[i];
            zlo0 = base - 12.0f; zlo2 = base - 25.0f;
            cin.zone_mask = 5u;
            cin.zone_c[0] = zlo0; cin.zone_c[2] = zlo2;
            cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            if (in.eta_valid) eta_while_missing = true;
            if (i == 200) TEST_CHECK(in.sensor == 2u && in.state != COOLING_SAFE, "H2: the hottest zone is lost: flag 2 at once, never SAFE");
        }
        TEST_CHECK(!eta_while_missing, "H2: no time is stated while a zone that was valid at the end of the run is missing (the old test pinned a time 6.7 h early)");
        (void)eta_before;
        /* the working zones go on cooling to below the limit: still not plain 'safe' */
        bool safe_seen = false;
        for (int i = 0; i < 1400 && zlo0 > 60.0f; i++) {
            zlo0 = synth(zlo0, 0.2f, 0.0f, 1); zlo2 = synth(zlo2, 0.2f, 0.0f, 1);
            cin.zone_mask = 5u; cin.zone_c[0] = zlo0; cin.zone_c[2] = zlo2;
            cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            if (in.state == COOLING_SAFE) safe_seen = true;
        }
        TEST_CHECK(zlo0 <= 60.0f && !safe_seen && in.sensor == 2u && in.hot_c < SAFE, "H2: the working sensors are below the limit, one is missing: sensor 2, never plain 'safe' (hot_c shows the working reading)");
        /* the zone comes back (reading plausible, below the limit): the flag clears */
        cin.zone_mask = 7u; cin.zone_c[0] = zlo0; cin.zone_c[1] = zlo0 + 5.0f; cin.zone_c[2] = zlo2;
        for (int i = 0; i < 5; i++) cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 0u && in.state == COOLING_SAFE, "H2: all zones valid again and below the limit: 'safe'");
        free(e);

        /* J7 counts in the maximum when usable; ignored when not */
        e = mk(); now = 0;
        cooling_est_sample_in(e, true, NULL, false, SAFE, AMB, now++ * 60u);
        for (int i = 0; i < 12; i++) {
            memset(&cin, 0, sizeof cin);
            cin.zone_expect = 1u;
            cin.zone_mask = 1u; cin.zone_c[0] = 60.0f;
            cin.j7_ok = true; cin.j7_c = 140.0f;
            cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state != COOLING_SAFE && in.hot_c > 139.0f, "J7: the zone reads 60 C, the safety thermocouple 140 C: not 'safe', hot_c is J7's");
        for (int i = 0; i < 12; i++) {
            cin.j7_ok = false;
            cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 2u && in.state != COOLING_SAFE, "L5: J7 was the hottest reading and is lost: sensor 2, never state 3");
        free(e);
        e = mk(); now = 0;
        memset(&cin, 0, sizeof cin);
        cin.zone_expect = 1u; cin.zone_mask = 1u; cin.zone_c[0] = 100.0f; /* the run saw the zone hot: its chain is earned */
        cooling_est_sample_in(e, true, &cin, false, SAFE, AMB, now++ * 60u);
        for (int i = 0; i < 12; i++) {
            cin.zone_c[0] = 92.0f - 0.2f * (float)i;
            cooling_est_sample_in(e, false, &cin, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_SAFE && in.hot_c < 93.0f && in.sensor == 0u, "J7 never usable: ignored, the zone alone decides");
        free(e);
    }

    /* L3: noise of +-1.5 C on the real cooldown must not keep restarting the series. */
    {
        cooling_est_t *e = mk();
        uint32_t now = 0;
        cooling_info_t in;
        end_run(e, 950.0f, &now);
        unsigned seed = 12345u;
        int none_after = 0, flips = 0;
        cooling_state_t prev = COOLING_NONE;
        for (int i = 0; i < COOLDOWN_REAL_N; i++) {
            seed = seed * 1103515245u + 12345u;
            const float nz = ((float)((seed >> 16) & 0x7fffu) / 32767.0f - 0.5f) * 3.0f; /* +-1.5 */
            cooling_est_sample(e, false, true, COOLDOWN_REAL_C[i] + nz, false, SAFE, AMB, now++ * 60u);
            cooling_est_get(e, SAFE, AMB, NULL, &in);
            if (i > 40 && in.state == COOLING_NONE) none_after++;
            if (i > 0 && in.state != prev) flips++;
            prev = in.state;
        }
        printf("  L3 noise +-1.5 C on the real cooldown: %d state changes, %d minutes without a banner after minute 40\n", flips, none_after);
        TEST_CHECK(flips <= 8 && none_after <= 5, "L3: +-1.5 C of noise does not keep resetting the series (86 state changes before the fix)");
        free(e);
    }

    /* L4: a slow kiln after a restart (no run seen) still gets a banner: 3 C in 45 minutes. */
    {
        cooling_est_t *e = mk();
        uint32_t now = 0;
        cooling_info_t in;
        float t = 130.0f;
        for (int i = 0; i < 100; i++) {
            t = synth(t, 0.08f, 0.0f, 1); /* k = 0.08 per hour at 110 C of excess: about 8.8 C an hour */
            cooling_est_sample(e, false, true, t, false, SAFE, AMB, now++ * 60u);
        }
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state != COOLING_NONE, "L4: a slow kiln seen cooling after a restart gets a banner (3 C in 45 minutes)");
        free(e);
    }

    /* L5: a frozen reading on a hot kiln is not 'appears in a few minutes' forever. */
    {
        cooling_est_t *e = mk();
        uint32_t now = 0;
        cooling_info_t in;
        end_run(e, 500.0f, &now);
        for (int i = 0; i < 60; i++) cooling_est_sample(e, false, true, 480.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.sensor == 1u && in.state == COOLING_MEASURING && !in.eta_valid, "L5: a hot reading that has not moved for an hour is flagged (sensor 1), not 'measuring' without a word");
        /* a cold kiln: start and stop at once shows 'safe' after the 3 samples and for 12 h */
        e = mk(); now = 0;
        end_run(e, 25.0f, &now);
        for (int i = 0; i < 5; i++) cooling_est_sample(e, false, true, 25.0f, false, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE && in.sensor == 0u, "H1: a run started and stopped on a cold kiln: no sentence at all (a sensor never seen hot has not earned state 3)");
        free(e);
    }

    /* state 0 carries the last reading (M2), also after a relay made it 0 */
    {
        cooling_est_t *e = mk();
        uint32_t now = 0;
        cooling_info_t in;
        end_run(e, 500.0f, &now);
        for (int i = 0; i < 20; i++) cooling_est_sample(e, false, true, 480.0f - (float)i, false, SAFE, AMB, now++ * 60u);
        cooling_est_sample(e, false, true, 455.0f, true, SAFE, AMB, now++ * 60u);
        cooling_est_get(e, SAFE, AMB, NULL, &in);
        TEST_CHECK(in.state == COOLING_NONE && in.hot_c > 454.0f && in.hot_c < 456.0f, "state 0 (relay on) still reports the last hot_c");
        free(e);
    }

    /* Models: default and from a time constant; rounding. */
    {
        cooling_model_t d, f;
        cooling_model_default(&d);
        TEST_CHECK(cooling_model_valid(&d) && d.src == COOLING_SRC_DEFAULT, "default model");
        cooling_model_from_tau(1800.0f, &f);
        TEST_CHECK(f.src == COOLING_SRC_MODEL && cooling_model_duration_s(&f, 900.0f, SAFE, AMB) < cooling_model_duration_s(&d, 900.0f, SAFE, AMB),
                   "a smaller time constant cools faster");
        cooling_model_t v100, v200, v400, v0;
        cooling_model_default_for_volume(100.0f, &v100);
        cooling_model_default_for_volume(200.0f, &v200);
        cooling_model_default_for_volume(400.0f, &v400);
        cooling_model_default_for_volume(0.0f, &v0);
        TEST_CHECK(v200.a_per_h == d.a_per_h && v0.a_per_h == d.a_per_h, "200 L and not entered are the plain default");
        TEST_CHECK(cooling_model_duration_s(&v100, 900.0f, SAFE, AMB) < cooling_model_duration_s(&d, 900.0f, SAFE, AMB) &&
                       cooling_model_duration_s(&v400, 900.0f, SAFE, AMB) > cooling_model_duration_s(&d, 900.0f, SAFE, AMB),
                   "a smaller kiln cools faster, a larger one slower");
        cooling_model_default_for_volume(5000.0f, &v400);
        cooling_model_default_for_volume(2.0f, &v100);
        TEST_CHECK(cooling_model_valid(&v400) && cooling_model_valid(&v100) && v400.a_per_h >= 0.59f * d.a_per_h && v100.a_per_h <= 1.51f * d.a_per_h,
                   "the volume factor is clamped to 0.6 .. 1.5");
        cooling_model_from_tau(0.0f, &f);
        TEST_CHECK(f.src == COOLING_SRC_DEFAULT, "unknown time constant: default");
        TEST_CHECK(cooling_round_eta_s(20u) == 60u, "under 1 min shows 1 min");
        TEST_CHECK(cooling_round_eta_s(7u * 60u + 20u) == 7u * 60u, "under 10 min: the minute");
        TEST_CHECK(cooling_round_eta_s(23u * 60u) == 25u * 60u, "10 to 60 min: 5 min");
        TEST_CHECK(cooling_round_eta_s(6u * 3600u + 22u * 60u) == 6u * 3600u + 20u * 60u, "hours: 10 min");
        TEST_CHECK(cooling_round_eta_s(6u * 3600u + 26u * 60u) == 6u * 3600u + 30u * 60u, "hours: round to nearest 10 min");
    }
}
