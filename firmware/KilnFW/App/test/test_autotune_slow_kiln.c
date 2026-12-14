// A0a (docs/AUTOTUNE_ALL_ZONES_PLAN.md sec 1.2): the slow-kiln tau estimator on S1/S1b sim traces.
// A single-zone cold-start duty step (zone 0 at duty u, the other zones idle) is sampled every 10 s,
// 0.3 C gaussian noise, 0.1 C quantisation, then fed sample by sample to pid_autotune_slow_kiln_update()
// exactly as the engine does. Big presets (local tau at 300 C well past the threshold) must be stopped
// by onset + 75 min; every small/medium point whose MEASURED early tau is under threshold/1.2 must
// never stop over 20 seeds. Labels are not trusted: the assertion on small_tau60 uses the tau_est the
// estimator MEASURED. KILN_SIM_FULL=1 runs 20 seeds on every point and duty; the default set uses
// 20 seeds on the A0 presets and their variants and fewer on the rest.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pid_autotune.h"
#include "sim_kiln_presets.h"
#include "sim_plant.h"
#include "test_common.h"

#define SK_PERIOD_S 10u
#define SK_BUDGET_S (4.0f * 3600.0f) /* AUTOTUNE_ENGINE_DEFAULT_MAX_DURATION_S */
#define SK_MAX_SAMPLES 1080u                   /* 3 h of stepping */

static uint32_t sk_rng_next(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s;
}

static float sk_gauss(uint32_t *s)
{
    float a = 0.0f;
    for (int i = 0; i < 12; i++) a += (float)(sk_rng_next(s) >> 8) / 16777216.0f;
    return a - 6.0f;
}

typedef struct {
    bool     stopped;
    uint32_t stop_n;       /* trace count at the stop */
    uint32_t onset_n;
    float    tau_est_s;    /* the estimator's value at the stop, or at the last estimate */
    float    max_tau_est_s;
    float    median_tau_est_s; /* median of this run's estimates (a single noisy estimate is not the measurement) */
    bool     ran;
} sk_result_t;

static sk_result_t sk_run(const sim_kiln_cfg_t *cfg_in, float duty, uint32_t seed, float threshold_s)
{
    sk_result_t r;
    memset(&r, 0, sizeof(r));
    sim_kiln_cfg_t cfg = *cfg_in;
    static sim_kiln_state_t st;
    static int16_t dc[SK_MAX_SAMPLES];
    sim_kiln_reset(&st, &cfg);
    float d[SIM_KILN_MAX_ZONES] = {0};
    d[0] = duty;
    uint32_t rng = seed * 2654435761u + 12345u;
    slow_kiln_state_t sk;
    memset(&sk, 0, sizeof(sk));
    float est[SK_MAX_SAMPLES / 30u + 2u];
    uint32_t n_est = 0, last_estimates = 0;
    for (uint32_t n = 1; n <= SK_MAX_SAMPLES; n++) {
        sim_kiln_step(&st, &cfg, d, 5.0f);
        sim_kiln_step(&st, &cfg, d, 5.0f);
        float v = sim_kiln_reading_c(&st, &cfg, 0) + 0.3f * sk_gauss(&rng);
        dc[n - 1] = (int16_t)lroundf(v * 10.0f);
        if (r.onset_n == 0u && n >= 6u) {
            /* the engine's onset rule: 6-sample windowed slope above 0.009 C/s */
            float slope = (float)(dc[n - 1] - dc[n - 6]) / 10.0f / (5.0f * (float)SK_PERIOD_S);
            if (slope > 0.009f) r.onset_n = n;
        }
        if (r.onset_n != 0u &&
            pid_autotune_slow_kiln_update(&sk, dc, n, r.onset_n, SK_PERIOD_S, INT16_MIN, threshold_s)) {
            r.stopped = true;
            r.stop_n = n;
            r.tau_est_s = sk.tau_est_s;
            break;
        }
        if (sk.estimates != last_estimates) {
            last_estimates = sk.estimates;
            if (sk.tau_est_s > 0.0f && n_est < sizeof(est) / sizeof(est[0])) est[n_est++] = sk.tau_est_s;
        }
        if (sk.tau_est_s > r.max_tau_est_s) r.max_tau_est_s = sk.tau_est_s;
        if (sk.tau_est_s > 0.0f) r.tau_est_s = sk.tau_est_s;
    }
    for (uint32_t i = 1; i < n_est; i++) { /* insertion sort, then the middle */
        float v = est[i];
        uint32_t j = i;
        while (j > 0 && est[j - 1] > v) { est[j] = est[j - 1]; j--; }
        est[j] = v;
    }
    r.median_tau_est_s = n_est ? est[n_est / 2] : 0.0f;
    r.ran = true;
    return r;
}

static bool sk_is_big_name(const char *n)
{
    return strncmp(n, "big_", 4) == 0;
}

void run_test_autotune_slow_kiln(void)
{
    TEST_SECTION("A0a slow-kiln estimator on sim traces");
    const bool full = getenv("KILN_SIM_FULL") != NULL;
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);

    /* 1. big presets: every one stopped by onset + 75 min, with a tau_est above the threshold */
    static const char *big[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_weak", "big_coupling_medium",
                                "big_coupling_strong", "big_coupling_vstrong", "big_underpowered_top",
                                "big_uneven_power70", "big_top_loss_x1p5", "big_dead_time_x2", "big_load_1x",
                                "big_load_1p5x", "big_load_3x"};
    int big_n = 0;
    for (size_t k = 0; k < sizeof(big) / sizeof(big[0]); k++) {
        sim_kiln_cfg_t c;
        TEST_CHECK(sk_is_big_name(big[k]) && sim_kiln_preset_by_name(big[k], &c), "big preset builds");
        const int seeds = full ? 20 : 3;
        int stopped = 0;
        for (int s = 1; s <= seeds; s++) {
            sk_result_t r = sk_run(&c, 1.0f, (uint32_t)s, thr);
            if (r.stopped && r.stop_n <= r.onset_n + 75u * 60u / SK_PERIOD_S) stopped++;
            if (getenv("KILN_SIM_TABLE"))
                printf("A0A_BIG %-22s seed %d onset %u stop_n %u (+%.0f min) tau_est %.0f s\n", big[k], s, r.onset_n,
                       r.stop_n, (double)((float)(r.stop_n - r.onset_n) * SK_PERIOD_S / 60.0f), (double)r.tau_est_s);
        }
        if (stopped != seeds) printf("  big preset %s stopped %d of %d seeds in time\n", big[k], stopped, seeds);
        TEST_CHECK(stopped == seeds, "big preset is stopped by onset + 75 min on every seed");
        big_n++;
    }
    TEST_CHECK(big_n == 14, "all 14 big presets ran");

    /* 2. small / medium sweep points (measured early tau under threshold/1.2): zero stops over 20 seeds */
    int small_n = 0, variants_seen = 0;
    float small60_run_med[40];
    int small60_n = 0;
    for (int k = 0; k < sim_kiln_size_point_count(); k++) {
        const char *name = "?";
        sim_kiln_size_params_t sp;
        sim_kiln_size_point(k, &name, &sp);
        float t300 = 0.0f;
        if (!sim_kiln_size_tau_at_s(&sp, 300.0f, &t300)) continue;
        sim_kiln_cfg_t c;
        TEST_CHECK(sim_kiln_preset_sized(&sp, &c), "size point builds");
        if (t300 <= thr / 1.2f) {
            const bool a0 = strncmp(name, "small_tau", 9) == 0;
            const int seeds = (a0 || full) ? 20 : 4;
            const float duties[2] = {1.0f, 0.5f};
            int stops = 0;
            for (int di = 0; di < ((a0 || full) ? 2 : 1); di++)
                for (int s = 1; s <= seeds; s++) {
                    sk_result_t r = sk_run(&c, duties[di], (uint32_t)s, thr);
                    if (r.stopped) stops++;
                    if (strcmp(name, "small_tau60") == 0 && small60_n < 40) small60_run_med[small60_n++] = r.median_tau_est_s;
                    if (getenv("KILN_SIM_TABLE") && s == 1)
                        printf("A0A_SMALL %-20s duty %.1f tau300 %.0f onset %u max tau_est %.0f s stops-so-far %d\n", name,
                               (double)duties[di], (double)t300, r.onset_n, (double)r.max_tau_est_s, stops);
                }
            if (stops != 0) printf("  small point %s: %d stops\n", name, stops);
            TEST_CHECK(stops == 0, "small/medium sweep point: zero slow-kiln stops over every seed");
            small_n++;
            if (a0 && strlen(name) > 11) variants_seen++;
        }
    }
    TEST_CHECK(small_n >= 9, "the sweep includes the A0 presets and their variants");
    TEST_CHECK(variants_seen == 6, "small_tau30/60 pwr0p7/pwr1p5 and small_tau15_b20 / small_tau30_b50 all ran");
    /* the MEASURED tau_est of small_tau60, not its label: the median over seeds and duties of each run's
     * median estimate stays at or under threshold / 1.2 */
    for (int i = 1; i < small60_n; i++) {
        float v = small60_run_med[i];
        int j = i;
        while (j > 0 && small60_run_med[j - 1] > v) { small60_run_med[j] = small60_run_med[j - 1]; j--; }
        small60_run_med[j] = v;
    }
    float small60_tau = small60_n ? small60_run_med[small60_n / 2] : 0.0f;
    TEST_CHECK(small60_n == 40 && small60_tau > 0.0f, "small_tau60 produced a tau_est on every run");
    TEST_CHECK(small60_tau <= thr / 1.2f, "small_tau60's MEASURED tau_est (median over runs) is at or under threshold / 1.2");
    TEST_CHECK(small60_tau > 0.5f * 3600.0f, "small_tau60's measured tau_est is the same order as its 60 min label (estimator sanity)");
    if (getenv("KILN_SIM_TABLE")) printf("A0A small_tau60 measured tau_est (median of run medians) %.0f s (limit %.0f s)\n", (double)small60_tau, (double)(thr / 1.2f));
}
