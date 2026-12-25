// test_current_sense_energy.c -- PICOPWR: the power/energy figure of a SWITCHED load.
//
// Drives the real current_sense.c at its real rate (5 ticks of 10 ms per 50 ms
// publish pass) with a synthetic front end: a 15 A RMS load, switched with a 60 s
// heater window, seen through the rectified peak envelope (instant attack, 1 s
// exponential decay, docs/CURRENT_SENSE.md section 3), plus ADC noise. Compares the
// reported energy counter and the reported 120 s average power with V x I x on-time.
//
// Two groups of checks:
//   1. accuracy: energy within 2 % of truth for on-times >= 3 s (5 % for 1 s pulses),
//      a constant load within 0.5 %; the table of ratios is printed.
//   2. unchanged fields: i_conducting_a, conduction_fraction, snapshot amps/present/
//      clipped over the same streams are pinned to values recorded from the code
//      before PICOPWR (they feed no safety rule today but must not move).
#include "test_common.h"
#include "test_pico_time_clock.h"

#include "fake_adc.h"
#include "hal_adc.h"

#include "../src/board/board_pins.h"
#include "../src/current_sense.h"

#define E_V           240.0
#define E_I           15.0
#define E_K_CT        0.1
#define E_GAIN        0.715
#define E_ZERO        100u
#define E_TICK_S      0.01
#define E_PASS_TICKS  5
#define E_WINDOW_S    60.0
#define E_FLUSH_S     130.0

static uint32_t s_rng = 12345u;
static double e_rand(void) // uniform -1..1
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return ((double)(s_rng >> 8) / 8388608.0) - 1.0;
}

static uint16_t e_counts(double amps)
{
    if (amps < 0.0) {
        amps = 0.0;
    }
    double c = (double)E_ZERO + amps * E_GAIN * 1.41421356 * E_K_CT * 4096.0 / 3.3;
    c += e_rand() * 1.0; // +-1 count of ADC dither
    if (c < 0.0) { c = 0.0; }
    if (c > 4095.0) { c = 4095.0; }
    return (uint16_t)(c + 0.5);
}

typedef struct {
    double energy_ratio;   // counter after flush / truth
    double power_ratio;    // mean reported p_total while the pattern ran / truth mean
    // pinned (unchanged) fields, accumulated over the run
    double sum_icond, sum_frac, sum_amps, sum_present, sum_clipped;
} e_result_t;

// pattern: nch channels, on-time on_s per 60 s window, channel k offset k*stagger_s.
static e_result_t run_pattern(unsigned nch, double on_s, double stagger_s, bool constant, double run_s)
{
    fake_adc_reset();
    hal_adc_init();
    current_sense_init();
    s_rng = 12345u;
    test_hw_clock_set_ms(0);

    current_sense_cal_t cal = {0};
    for (unsigned n = 0; n < 3; n++) {
        cal.gain[n] = (float)E_GAIN;
        cal.k_ct_v_per_a[n] = (float)E_K_CT;
        cal.zero_counts[n] = E_ZERO;
    }
    cal.i_present_a = 1.0f;
    cal.mains_voltage_v = (float)E_V;
    cal.calibrated = true;
    current_sense_set_cal(&cal);

    double env[3] = {0, 0, 0};
    const double decay = exp(-E_TICK_S / 1.0);
    const double total_s = run_s + E_FLUSH_S;
    const long passes = (long)(total_s / (E_TICK_S * E_PASS_TICKS) + 0.5);
    double on_energy_wh = 0.0;
    double psum = 0.0; long pn = 0;
    e_result_t r = {0};
    long t_tick = 0;

    for (long p = 0; p < passes; p++) {
        for (int t = 0; t < E_PASS_TICKS; t++, t_tick++) {
            double now = (double)t_tick * E_TICK_S;
            for (unsigned n = 0; n < 3; n++) {
                bool on = false;
                if (n < nch && now < run_s) {
                    if (constant) {
                        on = true;
                    } else {
                        double ph = fmod(now - (double)n * stagger_s + 10.0 * E_WINDOW_S, E_WINDOW_S);
                        on = (ph < on_s);
                    }
                }
                if (on) {
                    env[n] = E_I * (1.0 + 0.012 * e_rand()); // 1 % tick noise on the plateau
                    on_energy_wh += E_V * E_I * E_TICK_S / 3600.0;
                } else {
                    env[n] *= decay;
                }
                uint16_t discard[1] = { e_counts(env[n]) };
                uint16_t v[CURRENT_SENSE_OVERSAMPLE_N];
                for (unsigned i = 0; i < CURRENT_SENSE_OVERSAMPLE_N; i++) {
                    v[i] = e_counts(env[n]);
                }
                fake_adc_script_samples((int)n, discard, 1);
                fake_adc_script_samples((int)n, v, CURRENT_SENSE_OVERSAMPLE_N);
            }
        }
        test_hw_clock_set_ms((uint32_t)((p + 1) * 50));
        current_sense_sample();

        current_snapshot_t s;
        current_sense_power_t pw;
        current_sense_get_snapshot(&s);
        current_sense_get_power(&pw);
        for (unsigned n = 0; n < 3; n++) {
            r.sum_icond += pw.i_conducting_a[n];
            r.sum_frac += pw.conduction_fraction[n];
            r.sum_amps += s.amps[n];
            r.sum_present += s.present[n] ? 1 : 0;
            r.sum_clipped += s.clipped[n] ? 1 : 0;
        }
        double now_end = (double)(p + 1) * 0.05;
        if (now_end > E_WINDOW_S * 2.0 && now_end <= run_s && isfinite(pw.p_total_w)) {
            psum += pw.p_total_w;
            pn++;
        }
    }
    current_sense_power_t pw;
    current_sense_get_power(&pw);
    r.energy_ratio = (on_energy_wh > 0.0) ? pw.energy_wh / on_energy_wh : 0.0;
    // mean power truth over the measured span [2 windows, run_s]: on-energy rate of the pattern
    double true_mean_w = on_energy_wh * 3600.0 / run_s;
    r.power_ratio = (pn > 0 && true_mean_w > 0.0) ? (psum / (double)pn) / true_mean_w : 0.0;
    return r;
}

static const double k_on_s[]   = { 3.0, 6.0, 10.2, 15.0, 30.0, 45.0, 54.0, 60.0 };   // duty 0.05 .. 1.0
static const double k_duty[]   = { 0.05, 0.1, 0.17, 0.25, 0.5, 0.75, 0.9, 1.0 };
static const double k_short[]  = { 1.0, 3.0, 10.0, 20.0 };

#define RUN_S 1200.0

static void print_row(const char *label, unsigned nch, const char *mode, e_result_t r, double tol)
{
    printf("  %-14s ch=%u %-9s energy_ratio=%.4f power_ratio=%.4f\n", label, nch, mode, r.energy_ratio, r.power_ratio);
    char msg[160];
    snprintf(msg, sizeof msg, "%s ch=%u %s energy within tolerance (ratio %.4f)", label, nch, mode, r.energy_ratio);
    TEST_CHECK(fabs(r.energy_ratio - 1.0) <= tol, msg);
    snprintf(msg, sizeof msg, "%s ch=%u %s reported average power within tolerance (ratio %.4f)", label, nch, mode, r.power_ratio);
    TEST_CHECK(fabs(r.power_ratio - 1.0) <= tol, msg);
}

static void test_energy_accuracy(void)
{
    TEST_SECTION("PICOPWR: switched-load energy and 120 s average power vs V x I x on-time");

    for (unsigned c = 1; c <= 3; c++) {
        for (int st = 0; st < 2; st++) {
            if (c == 1 && st == 1) {
                continue;
            }
            const char *mode = st ? "staggered" : "in-phase";
            for (unsigned i = 0; i < sizeof k_duty / sizeof k_duty[0]; i++) {
                if (k_duty[i] >= 1.0) {
                    continue;
                }
                char lab[32];
                snprintf(lab, sizeof lab, "duty %.2f", k_duty[i]);
                print_row(lab, c, mode, run_pattern(c, k_on_s[i], st ? 20.0 : 0.0, false, RUN_S), 0.02);
            }
            for (unsigned i = 0; i < sizeof k_short / sizeof k_short[0]; i++) {
                char lab[32];
                snprintf(lab, sizeof lab, "on %.0f s", k_short[i]);
                print_row(lab, c, mode, run_pattern(c, k_short[i], st ? 20.0 : 0.0, false, RUN_S),
                          k_short[i] < 2.0 ? 0.05 : 0.02);
            }
        }
        print_row("constant", c, "-", run_pattern(c, 0.0, 0.0, true, RUN_S), 0.005);
    }
}

// Golden values of the unchanged fields recorded from the code before PICOPWR
// (3 channels in phase, 10 s on of every 60 s; and the constant load).
static void pin_check(const char *name, e_result_t r, double icond, double frac, double amps, double present, double clipped)
{
    char msg[120];
    snprintf(msg, sizeof msg, "%s: i_conducting_a unchanged", name);
    TEST_CHECK(fabs(r.sum_icond - icond) <= 1e-6 * icond, msg);
    snprintf(msg, sizeof msg, "%s: conduction_fraction unchanged", name);
    TEST_CHECK(fabs(r.sum_frac - frac) <= 1e-6 * frac, msg);
    snprintf(msg, sizeof msg, "%s: snapshot amps unchanged", name);
    TEST_CHECK(fabs(r.sum_amps - amps) <= 1e-6 * amps, msg);
    snprintf(msg, sizeof msg, "%s: snapshot present flags unchanged", name);
    TEST_CHECK(r.sum_present == present, msg);
    snprintf(msg, sizeof msg, "%s: snapshot clipped flags unchanged", name);
    TEST_CHECK(r.sum_clipped == clipped, msg);
}
static void test_unchanged_fields(void)
{
    TEST_SECTION("PICOPWR: i_conducting_a / conduction_fraction / snapshot fields unchanged");
    e_result_t a = run_pattern(3, 10.0, 0.0, false, 600.0);
    e_result_t b = run_pattern(2, 3.0, 20.0, false, 600.0);
    printf("  PIN A icond=%.6f frac=%.6f amps=%.6f present=%.1f clipped=%.1f\n", a.sum_icond, a.sum_frac, a.sum_amps, a.sum_present, a.sum_clipped);
    printf("  PIN B icond=%.6f frac=%.6f amps=%.6f present=%.1f clipped=%.1f\n", b.sum_icond, b.sum_frac, b.sum_amps, b.sum_present, b.sum_clipped);
    pin_check("3ch 10 s on", a, 135055.915249, 9962.374089, 98869.094489, 7620.0, 0.0);
    pin_check("2ch 3 s on staggered", b, 50450.624349, 3074.806674, 23948.611661, 2280.0, 0.0);
}

void run_test_current_sense_energy(void)
{
    test_energy_accuracy();
    test_unchanged_fields();
}
