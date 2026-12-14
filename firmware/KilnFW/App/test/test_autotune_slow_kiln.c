// A0a (docs/AUTOTUNE_ALL_ZONES_PLAN.md sec 1.2): the slow-kiln stop and the target-mode checkpoint on S1/S1b sim
// traces. A single-zone cold-start duty step (zone 0 at duty u, the other zones idle) is sampled every 10 s, 0.3 C
// gaussian noise, 0.1 C quantisation, then fed sample by sample to the same pure functions the engine calls
// (pid_autotune_slow_kiln_update(), pid_autotune_project_t_inf_lower(), the margin). Big presets must be stopped by
// onset + 75 min at the duties 1.0 / 0.5 / 0.3 (10 seeds). Every small/medium point whose MEASURED early tau is
// under threshold/1.2 must never stop (20 seeds, duties 1.0 ... 0.15) and, with the target = the asymptote at the
// identify duty, never abort at the checkpoint. A target well below the asymptote must still end at the checkpoint
// (or, on the fastest kilns, at the overrun backstop). KILN_SIM_FULL=1 runs 20 seeds everywhere.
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
#define SK_MAX_SAMPLES 1080u         /* 3 h of stepping */
#define SK_MAX_TEMP_C 1300.0f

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
    float duty;
    float pwm_window_s;   /* 0 = continuous duty; else on for duty * window, off for the rest, every window */
    float target_c;       /* 0 = plain duty step (no checkpoint / overrun) */
    float noise_c;
    float threshold_s;
    bool  probe_first;    /* a 600 s probe at 0.15, then 180 s idle, before the step (the target-mode identify start) */
} sk_cfg_t;

typedef struct {
    bool     stopped;
    uint32_t stop_n, onset_n;
    uint32_t cp_abort_n;   /* checkpoint abort sample, 0 = none */
    uint32_t cp_n;         /* sample at which a projection was computed, 0 = never */
    uint32_t overrun_n;    /* overrun backstop sample, 0 = none */
    float    median_tau_est_s;
    float    report_tau_s;
    float    peak_over_limit_c; /* after an overrun / checkpoint end: the coast peak minus (target + margin) */
} sk_result_t;

static sk_result_t sk_run(const sim_kiln_cfg_t *cfg_in, const sk_cfg_t *k, uint32_t seed)
{
    sk_result_t r;
    memset(&r, 0, sizeof(r));
    sim_kiln_cfg_t cfg = *cfg_in;
    static sim_kiln_state_t st;
    static int16_t dc[SK_MAX_SAMPLES];
    sim_kiln_reset(&st, &cfg);
    float d[SIM_KILN_MAX_ZONES] = {0};
    uint32_t rng = seed * 2654435761u + 12345u;
    if (k->probe_first) {
        d[0] = 0.15f;
        for (int i = 0; i < 120; i++) sim_kiln_step(&st, &cfg, d, 5.0f);
        d[0] = 0.0f;
        for (int i = 0; i < 36; i++) sim_kiln_step(&st, &cfg, d, 5.0f);
    }
    const float base_c = sim_kiln_reading_c(&st, &cfg, 0);
    slow_kiln_state_t sk;
    memset(&sk, 0, sizeof(sk));
    float est[SK_MAX_SAMPLES / 30u + 2u];
    uint32_t n_est = 0, last_estimates = 0;
    bool latched = false;
    for (uint32_t n = 1; n <= SK_MAX_SAMPLES; n++) {
        for (int sub = 0; sub < 2; sub++) {
            float u = k->duty;
            if (k->pwm_window_s > 0.0f) {
                float t = fmodf((float)((n - 1u) * SK_PERIOD_S + (uint32_t)sub * 5u), k->pwm_window_s);
                u = (t < k->duty * k->pwm_window_s) ? 1.0f : 0.0f;
            }
            d[0] = u;
            sim_kiln_step(&st, &cfg, d, 5.0f);
        }
        float v = sim_kiln_reading_c(&st, &cfg, 0) + k->noise_c * sk_gauss(&rng);
        dc[n - 1] = (int16_t)lroundf(v * 10.0f);
        if (r.onset_n == 0u && n >= 6u) {
            float slope = (float)(dc[n - 1] - dc[n - 6]) / 10.0f / (5.0f * (float)SK_PERIOD_S);
            if (slope > 0.009f) r.onset_n = n; /* the engine's onset rule */
        }
        if (r.onset_n != 0u && pid_autotune_slow_kiln_update(&sk, dc, n, r.onset_n, SK_PERIOD_S, INT16_MIN, k->threshold_s)) {
            r.stopped = true;
            r.stop_n = n;
            r.report_tau_s = sk.tau_report_s;
            break;
        }
        if (sk.estimates != last_estimates) {
            last_estimates = sk.estimates;
            if (sk.tau_est_s > 0.0f && n_est < sizeof(est) / sizeof(est[0])) est[n_est++] = sk.tau_est_s;
        }
        if (k->target_c > 0.0f) {
            const float rise = k->target_c - base_c;
            const float limit = k->target_c + pid_autotune_target_margin_c(rise);
            if (v > limit || pid_autotune_overrun_anticipated(dc, n, SK_PERIOD_S, INT16_MIN, v, limit, r.onset_n)) {
                r.overrun_n = n;
                break;
            }
            if (!latched && rise > 0.0f && (v - base_c) >= 0.75f * rise) {
                float t_inf = 0.0f, tau = 0.0f;
                if (pid_autotune_project_t_inf_lower(dc, n, SK_PERIOD_S, INT16_MIN, &t_inf, &tau)) {
                    latched = true;
                    r.cp_n = n;
                    if (t_inf > limit) {
                        r.cp_abort_n = n;
                        break;
                    }
                }
            }
        }
    }
    for (uint32_t i = 1; i < n_est; i++) {
        float v = est[i];
        uint32_t j = i;
        while (j > 0 && est[j - 1] > v) { est[j] = est[j - 1]; j--; }
        est[j] = v;
    }
    r.median_tau_est_s = n_est ? est[n_est / 2] : 0.0f;
    if ((r.overrun_n || r.cp_abort_n) && k->target_c > 0.0f) { /* heat off: how far does the reading coast? */
        float peak = sim_kiln_reading_c(&st, &cfg, 0);
        d[0] = 0.0f;
        for (int i = 0; i < 2160; i++) {
            sim_kiln_step(&st, &cfg, d, 5.0f);
            const float rd = sim_kiln_reading_c(&st, &cfg, 0);
            if (rd > peak) peak = rd;
        }
        r.peak_over_limit_c = peak - (k->target_c + pid_autotune_target_margin_c(k->target_c - base_c));
    }
    return r;
}

static const char *const k_big[] = {"big_uncoupled", "big_rad30", "big_rad60", "big_coupling_weak", "big_coupling_medium",
                                    "big_coupling_strong", "big_coupling_vstrong", "big_underpowered_top",
                                    "big_uneven_power70", "big_top_loss_x1p5", "big_dead_time_x2", "big_load_1x",
                                    "big_load_1p5x", "big_load_3x"};
#define N_BIG ((int)(sizeof(k_big) / sizeof(k_big[0])))

static bool sk_asymptote_c(const sim_kiln_cfg_t *c, float duty, float *asym)
{
    static sim_kiln_state_t st;
    sim_kiln_reset(&st, (sim_kiln_cfg_t *)c);
    float dd[SIM_KILN_MAX_ZONES] = {0};
    float rr[SIM_KILN_MAX_ZONES] = {0};
    dd[0] = duty;
    if (!sim_kiln_steady_state(c, &st, dd, NULL, rr)) return false;
    *asym = rr[0];
    return true;
}

static void test_big_presets_stop(void)
{
    const bool full = getenv("KILN_SIM_FULL") != NULL;
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    const float duties[3] = {1.0f, 0.5f, 0.3f};
    int bad = 0;
    for (int k = 0; k < N_BIG; k++) {
        sim_kiln_cfg_t c;
        TEST_CHECK(sim_kiln_preset_by_name(k_big[k], &c), "big preset builds");
        for (int di = 0; di < 3; di++) {
            int stopped = 0;
            for (int s = 1; s <= 10; s++) {
                sk_cfg_t cfg = {duties[di], 0.0f, 0.0f, 0.3f, thr, false};
                sk_result_t r = sk_run(&c, &cfg, (uint32_t)s);
                if (r.stopped && r.onset_n && r.stop_n <= r.onset_n + 75u * 60u / SK_PERIOD_S) stopped++;
                if (getenv("KILN_SIM_TABLE") && s == 1)
                    printf("A0A_BIG %-22s duty %.1f onset %u stop +%.0f min report tau %.0f s\n", k_big[k], (double)duties[di],
                           r.onset_n, (double)((float)(r.stop_n - r.onset_n) * SK_PERIOD_S / 60.0f), (double)r.report_tau_s);
            }
            if (stopped != 10) {
                printf("  big preset %s duty %.1f stopped %d of 10 seeds by onset + 75 min\n", k_big[k], (double)duties[di], stopped);
                bad++;
            }
        }
    }
    (void)full;
    TEST_CHECK(bad == 0, "every big preset is stopped by onset + 75 min at duties 1.0, 0.5 and 0.3 on all 10 seeds");
    /* PWM ripple: duty 0.5 chopped on a 60 s window, and a warm / still-moving start after the target-mode probe */
    for (int k = 0; k < N_BIG; k += 3) {
        sim_kiln_cfg_t c;
        sim_kiln_preset_by_name(k_big[k], &c);
        for (int s = 1; s <= 3; s++) {
            sk_cfg_t pwm = {0.5f, 60.0f, 0.0f, 0.3f, thr, false};
            sk_result_t r = sk_run(&c, &pwm, (uint32_t)s);
            TEST_CHECK(r.stopped && r.stop_n <= r.onset_n + 75u * 60u / SK_PERIOD_S, "big preset stopped by +75 min under 60 s PWM ripple");
            sk_cfg_t warm = {0.5f, 0.0f, 0.0f, 0.3f, thr, true};
            r = sk_run(&c, &warm, (uint32_t)s);
            TEST_CHECK(r.stopped && r.stop_n <= r.onset_n + 75u * 60u / SK_PERIOD_S, "big preset stopped by +75 min from the warm start after the probe");
        }
    }
}

static void test_small_kilns_never_stop(void)
{
    const bool full = getenv("KILN_SIM_FULL") != NULL;
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    const float duties[5] = {1.0f, 0.5f, 0.3f, 0.2f, 0.15f};
    int small_n = 0, variants_seen = 0, runs_without_estimate = 0, runs = 0;
    float small60_run_med[100];
    int small60_n = 0;
    for (int k = 0; k < sim_kiln_size_point_count(); k++) {
        const char *name = "?";
        sim_kiln_size_params_t sp;
        sim_kiln_size_point(k, &name, &sp);
        float t300 = 0.0f;
        if (!sim_kiln_size_tau_at_s(&sp, 300.0f, &t300) || t300 > thr / 1.2f) continue;
        sim_kiln_cfg_t c;
        TEST_CHECK(sim_kiln_preset_sized(&sp, &c), "size point builds");
        const bool a0 = strncmp(name, "small_tau", 9) == 0;
        const int seeds = (a0 || full) ? 20 : 4;
        const int nd = (a0 || full) ? 5 : 3;
        int stops = 0;
        for (int di = 0; di < nd; di++)
            for (int s = 1; s <= seeds; s++) {
                sk_cfg_t cfg = {duties[di], 0.0f, 0.0f, 0.3f, thr, false};
                sk_result_t r = sk_run(&c, &cfg, (uint32_t)s);
                if (r.stopped) stops++;
                runs++;
                if (r.median_tau_est_s <= 0.0f) runs_without_estimate++;
                if (strcmp(name, "small_tau60") == 0 && duties[di] >= 0.5f && small60_n < 100) small60_run_med[small60_n++] = r.median_tau_est_s;
            }
        /* PWM ripple (duty 0.5 on a 60 s window) and the warm start after the probe */
        for (int s = 1; s <= (a0 ? 8 : 2); s++) {
            sk_cfg_t pwm = {0.5f, 60.0f, 0.0f, 0.3f, thr, false};
            sk_cfg_t warm = {0.5f, 0.0f, 0.0f, 0.3f, thr, true};
            if (sk_run(&c, &pwm, (uint32_t)s).stopped) stops++;
            if (sk_run(&c, &warm, (uint32_t)s).stopped) stops++;
        }
        if (stops != 0) printf("  small point %s: %d stops\n", name, stops);
        TEST_CHECK(stops == 0, "small/medium sweep point: zero slow-kiln stops (duties 1.0 ... 0.15, PWM ripple, warm start)");
        small_n++;
        if (a0 && strlen(name) > 11) variants_seen++;
    }
    TEST_CHECK(small_n >= 9, "the sweep includes the A0 presets and their variants");
    TEST_CHECK(variants_seen == 6, "small_tau30/60 pwr0p7/pwr1p5 and small_tau15_b20 / small_tau30_b50 all ran");
    TEST_CHECK(runs_without_estimate == 0, "every sweep run produced a tau estimate (checked per run)");
    /* the MEASURED tau_est of small_tau60, not its label: the median over runs stays under threshold / 1.2 */
    for (int i = 1; i < small60_n; i++) {
        float v = small60_run_med[i];
        int j = i;
        while (j > 0 && small60_run_med[j - 1] > v) { small60_run_med[j] = small60_run_med[j - 1]; j--; }
        small60_run_med[j] = v;
    }
    float small60_tau = small60_n ? small60_run_med[small60_n / 2] : 0.0f;
    TEST_CHECK(small60_n == 40 && small60_tau > 0.0f, "small_tau60 runs all produced a tau_est");
    TEST_CHECK(small60_tau <= thr / 1.2f, "small_tau60's MEASURED tau_est (median over runs) is at or under threshold / 1.2");
    TEST_CHECK(small60_tau > 0.5f * 3600.0f, "small_tau60's measured tau_est is the same order as its 60 min label (estimator sanity)");
    if (getenv("KILN_SIM_TABLE")) printf("A0A small_tau60 measured tau_est (median of run medians) %.0f s (limit %.0f s), %d runs\n", (double)small60_tau, (double)(thr / 1.2f), runs);
}

/* Target = the asymptote at the identify duty: no checkpoint abort and no overrun on any small/medium point. A target
 * well below the asymptote (a real overshoot) must still end at the checkpoint, or at the overrun backstop on the
 * fastest kilns, on every seed. */
static void test_checkpoint_sweep(void)
{
    const bool full = getenv("KILN_SIM_FULL") != NULL;
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    const float duties[3] = {1.0f, 0.5f, 0.3f};
    int points = 0, cp_fired_overshoot = 0, cp_computed = 0;
    float worst_coast = -1.0e9f, worst_coast_low = -1.0e9f;
    for (int k = 0; k < sim_kiln_size_point_count(); k++) {
        const char *name = "?";
        sim_kiln_size_params_t sp;
        sim_kiln_size_point(k, &name, &sp);
        float t300 = 0.0f;
        if (!sim_kiln_size_tau_at_s(&sp, 300.0f, &t300) || t300 > 2.0f * thr) continue;
        const bool small = t300 <= thr / 1.2f;
        sim_kiln_cfg_t c;
        sim_kiln_preset_sized(&sp, &c);
        const bool a0 = strncmp(name, "small_tau", 9) == 0;
        const int seeds = (a0 || full) ? 20 : 8;
        for (int di = 0; di < 3; di++) {
            float asym = 0.0f;
            if (!sk_asymptote_c(&c, duties[di], &asym) || asym > SK_MAX_TEMP_C) continue; /* not a legal target for a 1300 C kiln */
            sim_kiln_state_t s0;
            sim_kiln_reset(&s0, &c);
            const float base = sim_kiln_reading_c(&s0, &c, 0);
            int cp_aborts = 0, overruns = 0, stops = 0, over_ok = 0;
            for (int s = 1; s <= seeds; s++) {
                sk_cfg_t on = {duties[di], 0.0f, asym, 0.3f, thr, false};
                sk_result_t r = sk_run(&c, &on, (uint32_t)s);
                if (r.cp_abort_n) cp_aborts++;
                if (r.overrun_n) overruns++;
                if (r.stopped) stops++;
                if (r.cp_n) cp_computed++;
                sk_cfg_t os = {duties[di], 0.0f, base + 0.7f * (asym - base), 0.3f, thr, false};
                r = sk_run(&c, &os, (uint32_t)s);
                if (r.stopped || r.cp_abort_n || r.overrun_n) over_ok++;
                if ((r.cp_abort_n || r.overrun_n) && r.peak_over_limit_c > worst_coast) worst_coast = r.peak_over_limit_c;
                if (r.cp_abort_n) cp_fired_overshoot++;
                /* a LOW target at fixed duty: the heat stays on far past the target, the worst coast case */
                sk_cfg_t lo = {duties[di], 0.0f, base + 0.3f * (asym - base), 0.3f, thr, false};
                r = sk_run(&c, &lo, (uint32_t)s);
                if ((r.cp_abort_n || r.overrun_n) && r.peak_over_limit_c > worst_coast_low) worst_coast_low = r.peak_over_limit_c;
            }
            if (cp_aborts || overruns || (small && stops) || over_ok != seeds)
                printf("  %s duty %.1f target %.0f: checkpoint aborts %d overruns %d stops %d, overshoot ended %d of %d\n", name,
                       (double)duties[di], (double)asym, cp_aborts, overruns, stops, over_ok, seeds);
            TEST_CHECK(cp_aborts == 0, "target = asymptote: zero checkpoint aborts");
            TEST_CHECK(overruns == 0, "target = asymptote: zero overrun aborts");
            if (small) TEST_CHECK(stops == 0, "target = asymptote: zero slow-kiln stops on a small kiln");
            TEST_CHECK(over_ok == seeds, "a real overshoot (target 70% of the way to the asymptote) always ends the step");
            points++;
        }
    }
    TEST_CHECK(points >= 20, "the checkpoint sweep covered every legal small and medium point at three duties");
    TEST_CHECK(cp_computed > 0, "the on-target runs reached a computed projection");
    if (getenv("KILN_SIM_TABLE")) printf("A0A_COAST worst peak over target+margin, 70%% targets: %+.1f C\n", (double)worst_coast);
    TEST_CHECK(worst_coast <= 15.0f, "after the abort the coast peak stays within 15 C of target + margin (70% targets, every point)");
    if (getenv("KILN_SIM_TABLE")) printf("A0A_COAST worst peak over target+margin, 30%% targets: %+.1f C\n", (double)worst_coast_low);
    TEST_CHECK(worst_coast_low <= 15.0f, "...and with the target at 30% of the rise (heat on far past it) the coast peak stays within 15 C");
    TEST_CHECK(cp_fired_overshoot > 40, "the checkpoint itself (not only the overrun backstop) fires on real overshoots");
    /* named slower kilns: the checkpoint is the only defence before the reading is past the margin */
    static const char *named[2] = {"small_tau30", "small_tau60"};
    for (int k = 0; k < 2; k++) {
        sim_kiln_cfg_t c;
        TEST_CHECK(sim_kiln_preset_by_name(named[k], &c), "named point builds");
        float asym = 0.0f;
        sk_asymptote_c(&c, 1.0f, &asym);
        sim_kiln_state_t s0;
        sim_kiln_reset(&s0, &c);
        const float base = sim_kiln_reading_c(&s0, &c, 0);
        int fired = 0;
        for (int s = 1; s <= 10; s++) {
            sk_cfg_t os = {1.0f, 0.0f, base + 0.7f * (asym - base), 0.3f, thr, false};
            sk_result_t r = sk_run(&c, &os, (uint32_t)s);
            if (r.cp_abort_n && !r.overrun_n) fired++;
        }
        TEST_CHECK(fired == 10, "the 75% checkpoint ends an overshooting step on every seed (before any overrun)");
    }
}

/* The worst coast case: the fastest kiln at fixed duty 1.0 with a low target (30% of a 1516 C asymptote). The
 * heat is on far past the target, so only the anticipatory overrun (measured slope x coast horizon) keeps the peak
 * near target + margin; before it the peak was 286 C over. */
static void test_fast_kiln_low_target_coast(void)
{
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    sim_kiln_cfg_t c;
    TEST_CHECK(sim_kiln_preset_by_name("small_tau15", &c), "small_tau15 builds");
    float asym = 0.0f;
    sk_asymptote_c(&c, 1.0f, &asym);
    sim_kiln_state_t s0;
    sim_kiln_reset(&s0, &c);
    const float base = sim_kiln_reading_c(&s0, &c, 0);
    float worst = -1.0e9f;
    int ended = 0;
    for (int s = 1; s <= 10; s++) {
        sk_cfg_t lo = {1.0f, 0.0f, base + 0.3f * (asym - base), 0.3f, thr, false};
        sk_result_t r = sk_run(&c, &lo, (uint32_t)s);
        if (r.overrun_n || r.cp_abort_n) {
            ended++;
            if (r.peak_over_limit_c > worst) worst = r.peak_over_limit_c;
        }
    }
    if (getenv("KILN_SIM_TABLE")) printf("A0A_COAST small_tau15 duty 1.0 target 30%%: ended %d of 10, worst peak over target+margin %+.1f C\n", ended, (double)worst);
    TEST_CHECK(ended == 10, "every seed ends (anticipatory overrun)");
    TEST_CHECK(worst <= 15.0f, "the coast peak stays within 15 C of target + margin on the fastest kiln at fixed duty 1.0");
}

/* An accelerating slope (an S-curve start: l <= 0) carries no decay information and must never count toward the stop,
 * and a single dip inside an agreeing run must not reset it. */
static void test_estimator_rules(void)
{
    static int16_t dc[SK_MAX_SAMPLES];
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    slow_kiln_state_t sk;
    memset(&sk, 0, sizeof(sk));
    bool stopped = false;
    for (uint32_t n = 1; n <= 600u; n++) {
        float t = (float)((n - 1u) * SK_PERIOD_S);
        dc[n - 1] = (int16_t)lroundf((25.0f + 0.0000008f * t * t + 0.02f * t) * 10.0f); /* slope grows with time */
        if (pid_autotune_slow_kiln_update(&sk, dc, n, 8u, SK_PERIOD_S, INT16_MIN, thr)) stopped = true;
    }
    TEST_CHECK(sk.estimates >= 3u, "the accelerating trace was evaluated at least three times");
    TEST_CHECK(!stopped && sk.agree == 0u, "an accelerating slope never counts toward the stop");
    /* a clean slow exponential (tau 6 h) stops, with a median-of-lower-bounds report in the right range */
    memset(&sk, 0, sizeof(sk));
    stopped = false;
    for (uint32_t n = 1; n <= 600u && !stopped; n++) {
        float t = (float)((n - 1u) * SK_PERIOD_S);
        dc[n - 1] = (int16_t)lroundf((25.0f + 2000.0f * (1.0f - expf(-t / 21600.0f))) * 10.0f);
        stopped = pid_autotune_slow_kiln_update(&sk, dc, n, 8u, SK_PERIOD_S, INT16_MIN, thr);
    }
    TEST_CHECK(stopped && sk.tau_report_s > 0.8f * 21600.0f && sk.tau_report_s < 1.1f * 21600.0f, "a 6 h exponential stops and reports about 6 h");
    /* one dip below the threshold between agreeing estimates keeps the run alive; two in a row reset it */
    memset(&sk, 0, sizeof(sk));
    sk.agree = 2u;
    sk.misses = 0u;
    for (uint32_t n = 1; n <= 400u; n++) {
        float t = (float)((n - 1u) * SK_PERIOD_S);
        dc[n - 1] = (int16_t)lroundf((25.0f + 300.0f * (1.0f - expf(-t / 1500.0f))) * 10.0f); /* a fast kiln: every estimate dips */
    }
    sk.next_eval_n = 300u;
    bool s1 = pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(!s1 && sk.agree == 2u && sk.misses == 1u, "a single dip keeps the agreeing run");
    bool s2 = pid_autotune_slow_kiln_update(&sk, dc, 330u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(!s2 && sk.agree == 0u, "a second dip in a row resets it");
}

/* ---- A0a round 3 (M-B): the pure estimator and projection against analytic truth ---- */
static void sk_exp_trace(int16_t *dc, uint32_t n, float k_c, float tau_s, float noise_c, uint32_t seed)
{
    uint32_t rng = seed * 2654435761u + 99u;
    for (uint32_t i = 0; i < n; i++) {
        float t = (float)(i * SK_PERIOD_S);
        float v = 25.0f + k_c * (1.0f - expf(-t / tau_s)) + ((noise_c > 0.0f) ? noise_c * sk_gauss(&rng) : 0.0f);
        dc[i] = (int16_t)lroundf(v * 10.0f);
    }
}

/* The conservative T_inf lower bound against the analytic T_inf = 425 C (exponential, K 400 C, tau 900 / 3000 /
 * 6000 s) at the 75% point of the rise. Two layers:
 *  - the band: never above T_inf (at most 5% of noisy seeds a hair above, none by more than 10% of the
 *    remaining rise), and the median noisy bound within half the remaining rise of T_inf;
 *  - a pin of the measured deficit (T_inf - bound) / remaining on the noise-free trace and its mean over 40 noisy
 *    seeds: the bound must be conservative (2-sigma, mid-window slope carried to the window end, short window
 *    first), and these tolerances fail when any of those is removed or its constant is changed (the sigma
 *    multiplier, the 12-sample floor, the slope lower bound, the carry). Re-measure them when the design changes. */
static void test_t_inf_lower_against_analytic(void)
{
    static int16_t dc[SK_MAX_SAMPLES];
    const float taus[3] = {900.0f, 3000.0f, 6000.0f};
    const float pin_nf[3] = {0.159f, 0.402f, 0.227f};   /* noise-free deficit / remaining */
    const float pin_mean[3] = {0.351f, 0.393f, 0.460f}; /* mean noisy deficit / remaining, seeds 1..40 */
    const float k_c = 400.0f, t_inf = 425.0f;
    for (int ti = 0; ti < 3; ti++) {
        const float tau = taus[ti];
        const uint32_t n = (uint32_t)(1.386f * tau / (float)SK_PERIOD_S) + 1u;
        sk_exp_trace(dc, n, k_c, tau, 0.0f, 1u);
        float lo = 0.0f, tl = 0.0f;
        TEST_CHECK(pid_autotune_project_t_inf_lower(dc, n, SK_PERIOD_S, INT16_MIN, &lo, &tl), "noise-free: a projection exists");
        float rem = t_inf - (float)dc[n - 1] / 10.0f;
        const float nf = (t_inf - lo) / rem;
        if (getenv("KILN_SIM_TABLE")) printf("A0A_TINF tau %.0f noise-free deficit/remaining %.3f\n", (double)tau, (double)nf);
        TEST_CHECK(nf >= 0.0f && nf <= 0.45f, "noise-free: the bound lies in [T_inf - 0.45 * remaining, T_inf]");
        TEST_CHECK(fabsf(nf - pin_nf[ti]) <= 0.03f, "noise-free: the deficit matches the designed conservatism (+-0.03)");
        float sum = 0.0f, defs[40];
        int above = 0, way_above = 0, cnt = 0;
        for (int sd = 1; sd <= 40; sd++) {
            sk_exp_trace(dc, n, k_c, tau, 0.3f, (uint32_t)sd);
            if (!pid_autotune_project_t_inf_lower(dc, n, SK_PERIOD_S, INT16_MIN, &lo, &tl)) continue;
            rem = t_inf - (float)dc[n - 1] / 10.0f;
            const float df = (t_inf - lo) / rem;
            defs[cnt++] = df;
            sum += df;
            if (df < 0.0f) above++;
            if (df < -0.1f) way_above++;
        }
        for (int i = 1; i < cnt; i++) {
            float v = defs[i];
            int j = i;
            while (j > 0 && defs[j - 1] > v) { defs[j] = defs[j - 1]; j--; }
            defs[j] = v;
        }
        const float mean = sum / (float)cnt, median = defs[cnt / 2];
        if (getenv("KILN_SIM_TABLE")) printf("A0A_TINF tau %.0f noisy: n %d mean %.3f median %.3f above %d\n", (double)tau, cnt, (double)mean, (double)median, above);
        TEST_CHECK(cnt == 40, "noisy: every seed produced a projection");
        TEST_CHECK(above <= 2 && way_above == 0, "noisy: the bound is under the analytic T_inf (at most 5% of seeds a hair over, none by 10% of the remaining rise)");
        TEST_CHECK(median <= 0.5f, "noisy: the median bound lies within half the remaining rise of T_inf");
        TEST_CHECK(fabsf(mean - pin_mean[ti]) <= 0.03f, "noisy: the mean deficit matches the designed conservatism (+-0.03)");
    }
}

/* Rules that only a synthetic trace can pin: the third agreeing estimate is needed, an l <= 0 estimate during an
 * agreeing run resets it (it is not a tolerated dip), and the report is the MEDIAN of the last three bounds. */
static void test_estimator_synthetic_rules(void)
{
    static int16_t dc[SK_MAX_SAMPLES];
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    sk_exp_trace(dc, 300u, 2000.0f, 21600.0f, 0.0f, 1u);
    slow_kiln_state_t sk;
    memset(&sk, 0, sizeof(sk));
    sk.next_eval_n = 300u;
    sk.agree = 1u;
    bool stop = pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(!stop && sk.agree == 2u, "two agreeing estimates are not enough to stop (three are needed)");
    sk.next_eval_n = 300u;
    stop = pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(stop && sk.agree == 3u, "the third agreeing estimate stops");
    /* the median of the last three lower bounds, not the last one */
    memset(&sk, 0, sizeof(sk));
    sk.next_eval_n = 300u;
    sk.agree = 1u;
    pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr); /* learn this trace's bound X */
    const float x = sk.hist[2];
    memset(&sk, 0, sizeof(sk));
    sk.next_eval_n = 300u;
    sk.agree = 2u;
    sk.hist[1] = 0.6f * x; /* history 0.6 X, 0.8 X, then X: the median is 0.8 X, the last estimate is X */
    sk.hist[2] = 0.8f * x;
    stop = pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(stop && fabsf(sk.tau_report_s - 0.8f * x) < 0.01f * x, "the report is the median of the last three bounds, not the last");
    /* an accelerating slope (l <= 0) inside an agreeing run RESETS it: it is not a dip */
    for (uint32_t n = 1; n <= 300u; n++) {
        float t = (float)((n - 1u) * SK_PERIOD_S);
        dc[n - 1] = (int16_t)lroundf((25.0f + 0.0000008f * t * t + 0.02f * t) * 10.0f);
    }
    memset(&sk, 0, sizeof(sk));
    sk.next_eval_n = 300u;
    sk.agree = 2u;
    sk.misses = 0u;
    sk.hist[1] = sk.hist[2] = 20000.0f;
    stop = pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(!stop && sk.agree == 0u && sk.misses == 0u && sk.tau_est_s == 0.0f,
               "an l <= 0 estimate during agreement resets the run (no tolerated dip, no stop)");
}

/* The not-slow LATCH (round 4): a 1-sigma upper bound of tau under threshold/1.2 on the 4th or later estimate, or a
 * true plateau whose preceding window was strongly sloped. A plateau after a weak slope, and a big kiln, never latch. */
static void sk_ramp_then_flat(int16_t *dc, uint32_t n, float slope_c_per_sample, uint32_t ramp_end, float noise_c, uint32_t seed)
{
    uint32_t rng = seed * 2654435761u + 7u;
    for (uint32_t i = 0; i < n; i++) {
        float v = 25.0f + slope_c_per_sample * (float)((i < ramp_end) ? i : ramp_end) + noise_c * sk_gauss(&rng);
        dc[i] = (int16_t)lroundf(v * 10.0f);
    }
}

static void test_not_slow_latch(void)
{
    static int16_t dc[SK_MAX_SAMPLES];
    const float thr = pid_autotune_slow_kiln_threshold_s(SK_BUDGET_S);
    slow_kiln_state_t sk;
    /* a true small-kiln plateau: ramp at 0.2 C/sample, flat from sample 240; the first estimate at 300 */
    int latched = 0;
    for (uint32_t sd = 1; sd <= 10; sd++) {
        sk_ramp_then_flat(dc, 300u, 0.2f, 240u, 0.3f, sd);
        memset(&sk, 0, sizeof(sk));
        sk.next_eval_n = 300u;
        (void)pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
        latched += sk.not_slow;
    }
    TEST_CHECK(latched == 10, "a plateau right after a strong slope latches not-slow on every seed");
    /* a plateau after a WEAK slope (about 6 sigma) is exactly what a big kiln's fast-path knee looks like: no latch */
    latched = 0;
    for (uint32_t sd = 1; sd <= 10; sd++) {
        sk_ramp_then_flat(dc, 300u, 0.013f, 240u, 0.3f, sd); /* about 6 sigma: under the 10-sigma bar */
        memset(&sk, 0, sizeof(sk));
        sk.next_eval_n = 300u;
        (void)pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
        latched += sk.not_slow;
    }
    TEST_CHECK(latched == 0, "a plateau after a weak slope never latches");
    /* a flat trace (no slope anywhere) never latches */
    sk_ramp_then_flat(dc, 300u, 0.0f, 0u, 0.3f, 1u);
    memset(&sk, 0, sizeof(sk));
    sk.next_eval_n = 300u;
    (void)pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(sk.not_slow == 0, "a flat trace does not latch");
    /* the regular path needs the 4th estimate */
    sk_exp_trace(dc, 400u, 400.0f, 1500.0f, 0.0f, 1u);
    memset(&sk, 0, sizeof(sk));
    sk.estimates = 2u;
    sk.next_eval_n = 300u;
    (void)pid_autotune_slow_kiln_update(&sk, dc, 300u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(sk.estimates == 3u && sk.not_slow == 0, "the third estimate does not latch");
    (void)pid_autotune_slow_kiln_update(&sk, dc, 330u, 8u, SK_PERIOD_S, INT16_MIN, thr);
    TEST_CHECK(sk.estimates == 4u && sk.not_slow == 1, "the fourth estimate of a 25 min kiln latches");
    /* the bound is the UPPER one: a 73 min kiln (its lower bound is under the threshold, its upper bound is far over)
     * must not latch, however many seeds */
    int any_mid = 0;
    for (uint32_t sd = 1; sd <= 10; sd++) {
        sk_exp_trace(dc, 400u, 60.0f, 4400.0f, 0.3f, sd);
        memset(&sk, 0, sizeof(sk));
        sk.estimates = 3u;
        sk.next_eval_n = 330u;
        (void)pid_autotune_slow_kiln_update(&sk, dc, 330u, 8u, SK_PERIOD_S, INT16_MIN, thr);
        any_mid += sk.not_slow;
    }
    TEST_CHECK(any_mid == 0, "a tau = 4400 s kiln (lower bound under threshold/1.2, upper bound over) never latches");
    /* a 6 h kiln never latches over a whole phase */
    sk_exp_trace(dc, SK_MAX_SAMPLES, 2000.0f, 21600.0f, 0.3f, 3u);
    memset(&sk, 0, sizeof(sk));
    int any = 0;
    for (uint32_t n = 1; n <= SK_MAX_SAMPLES; n++) {
        (void)pid_autotune_slow_kiln_update(&sk, dc, n, 8u, SK_PERIOD_S, INT16_MIN, thr);
        any |= sk.not_slow;
    }
    TEST_CHECK(!any, "a 6 h kiln never latches not-slow");
}

void run_test_autotune_slow_kiln(void)
{
    TEST_SECTION("A0a slow-kiln stop and checkpoint on sim traces");
    test_estimator_rules();
    test_estimator_synthetic_rules();
    test_t_inf_lower_against_analytic();
    test_not_slow_latch();
    test_big_presets_stop();
    test_small_kilns_never_stop();
    test_checkpoint_sweep();
    test_fast_kiln_low_target_coast();
}
