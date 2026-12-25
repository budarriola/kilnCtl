// test_current_sense_energy.c -- PICOPWR: the power/energy figure of a SWITCHED load.
//
// Drives the real current_sense.c at its real rate (5 ticks of 10 ms per 50 ms
// publish pass) with a synthetic front end: a 15 A RMS load, switched with a 60 s
// heater window, seen through the rectified peak envelope (instant attack, 1 s
// exponential decay, docs/CURRENT_SENSE.md section 3), plus ADC noise. Compares the
// reported energy counter and the reported 120 s average power with V x I x on-time.
//
// Two groups of checks:
//   1. accuracy: energy within 2 % of truth for on-times >= 10 s, 5 % for 3 s, 12 % for 1 s,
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

#define RUN_S 900.0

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

    for (unsigned c = 1; c <= 3; c += 2) { // one and three channels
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
                print_row(lab, c, mode, run_pattern(c, k_on_s[i], st ? 20.0 : 0.0, false, RUN_S),
                          k_on_s[i] < 5.0 ? 0.05 : (k_on_s[i] < 8.0 ? 0.03 : 0.02));
            }
            for (unsigned i = 0; i < sizeof k_short / sizeof k_short[0]; i++) {
                char lab[32];
                snprintf(lab, sizeof lab, "on %.0f s", k_short[i]);
                print_row(lab, c, mode, run_pattern(c, k_short[i], st ? 20.0 : 0.0, false, RUN_S),
                          k_short[i] < 2.0 ? 0.12 : (k_short[i] < 5.0 ? 0.05 : 0.02));
            }
        }
        print_row("constant", c, "-", run_pattern(c, 0.0, 0.0, true, RUN_S), 0.005);
    }
}


// ---- realistic-noise cases ------------------------------------------------
// One published sample is a point sample: the 5 ticks of a pass are taken back to
// back, so the whole pass reads ONE envelope value, plus gaussian ADC noise
// (sigma counts per published sample) and the half-wave ripple droop of the peak
// detector (1.2 percent sawtooth at twice the mains frequency, phase jittered per pass).
typedef struct {
    const char *label;
    double plateau_counts_15a; // counts above zero at 15 A (sets the CT scale)
    double load_a;
    double ripple_hz;          // 50 or 60
    double i_present_a;
    double sigma_counts;
} noise_case_t;

static const noise_case_t k_noise_cases[] = {
    { "kiln 650c 50Hz ip7",  650.0, 15.0, 50.0, 7.0, 5.0 },
    { "kiln 650c 60Hz ip7",  650.0, 15.0, 60.0, 7.0, 5.0 },
    { "low 377c 50Hz ip7",   377.0, 15.0, 50.0, 7.0, 5.0 },
    { "low 188c 60Hz ip7",   188.0, 15.0, 60.0, 7.0, 5.0 },
    { "650c 60Hz ip1",       650.0, 15.0, 60.0, 1.0, 5.0 },
    // loads of 2 to 8 A on a sensor range matched to them: 650 counts at the load
    { "8 A 50Hz ip1",        1218.75, 8.0, 50.0, 1.0, 5.0 },
    { "4 A 60Hz ip1",        2437.5,  4.0, 60.0, 1.0, 5.0 },
    { "2 A 50Hz ip1",        4875.0,  2.0, 50.0, 1.0, 5.0 },
};

static double e_gauss(void)
{
    double a = 0.0;
    for (int i = 0; i < 12; i++) {
        a += (e_rand() + 1.0) * 0.5;
    }
    return a - 6.0;
}

static double run_noise(const noise_case_t *c, double on_s, bool constant, double run_s)
{
    fake_adc_reset();
    hal_adc_init();
    current_sense_init();
    s_rng = 777u;
    test_hw_clock_set_ms(0);

    const double k_ct = c->plateau_counts_15a * 3.3 / 4096.0 / (15.0 * E_GAIN * 1.41421356);
    current_sense_cal_t cal = {0};
    for (unsigned n = 0; n < 3; n++) {
        cal.gain[n] = (float)E_GAIN;
        cal.k_ct_v_per_a[n] = (float)k_ct;
        cal.zero_counts[n] = E_ZERO;
    }
    cal.i_present_a = (float)c->i_present_a;
    cal.mains_voltage_v = (float)E_V;
    cal.calibrated = true;
    current_sense_set_cal(&cal);

    const double counts_per_a = E_GAIN * 1.41421356 * k_ct * 4096.0 / 3.3;
    const double decay = exp(-E_TICK_S / 1.0);
    const long passes = (long)((run_s + E_FLUSH_S) / 0.05 + 0.5);
    double env = 0.0, on_wh = 0.0;
    long t_tick = 0;
    for (long p = 0; p < passes; p++) {
        for (int t = 0; t < E_PASS_TICKS; t++, t_tick++) {
            double now = (double)t_tick * E_TICK_S;
            bool on = (now < run_s) && (constant || fmod(now, E_WINDOW_S) < on_s);
            if (on) {
                env = c->load_a;
                on_wh += E_V * c->load_a * E_TICK_S / 3600.0;
            } else {
                env *= decay;
            }
        }
        double tp = (double)p * 0.05 + 0.001 * e_rand();
        double fr = fmod(tp * 2.0 * c->ripple_hz, 1.0);
        double amps = env * (1.0 + 0.012 * (0.5 - fr));
        double cnt = (double)E_ZERO + amps * counts_per_a + c->sigma_counts * e_gauss();
        if (cnt < 0.0) { cnt = 0.0; }
        if (cnt > 4095.0) { cnt = 4095.0; }
        uint16_t v = (uint16_t)(cnt + 0.5);
        uint16_t buf[CURRENT_SENSE_OVERSAMPLE_N + 1];
        for (unsigned i = 0; i < CURRENT_SENSE_OVERSAMPLE_N + 1; i++) {
            buf[i] = v;
        }
        for (unsigned n = 0; n < 3; n++) {
            for (unsigned t = 0; t < CURRENT_SENSE_TICKS_PER_SAMPLE; t++) {
                fake_adc_script_samples((int)n, buf, CURRENT_SENSE_OVERSAMPLE_N + 1);
            }
        }
        test_hw_clock_set_ms((uint32_t)((p + 1) * 50));
        current_sense_sample();
    }
    current_sense_power_t pw;
    current_sense_get_power(&pw);
    // channels 1 and 2 see the same count stream, so the counter holds 3 x one channel
    return pw.energy_wh / (3.0 * on_wh);
}

static void test_energy_noise_cases(void)
{
    TEST_SECTION("PICOPWR: energy under sensor noise, mains ripple, low signal, kiln presence threshold");
    static const double k_on[] = { 3.0, 10.0, 30.0 };
    for (unsigned ci = 0; ci < sizeof k_noise_cases / sizeof k_noise_cases[0]; ci++) {
        const noise_case_t *c = &k_noise_cases[ci];
        for (unsigned i = 0; i < sizeof k_on / sizeof k_on[0]; i++) {
            double r = run_noise(c, k_on[i], false, 600.0);
            printf("  NOISE %-20s on %4.0f s energy_ratio=%.4f\n", c->label, k_on[i], r);
            char msg[160];
            snprintf(msg, sizeof msg, "%s on %.0f s: energy ratio %.4f", c->label, k_on[i], r);
            TEST_CHECK(fabs(r - 1.0) <= (k_on[i] < 5.0 ? (c->plateau_counts_15a < 300.0 ? 0.06 : 0.05) : 0.02), msg);
        }
        double r = run_noise(c, 0.0, true, 600.0);
        printf("  NOISE %-20s constant   energy_ratio=%.4f\n", c->label, r);
        char msg[160];
        snprintf(msg, sizeof msg, "%s constant: energy ratio %.4f", c->label, r);
        TEST_CHECK(fabs(r - 1.0) <= (c->plateau_counts_15a < 300.0 ? 0.01 : 0.005), msg); // 188 counts: noise is 2.7 percent of the signal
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
    test_energy_noise_cases();
    test_unchanged_fields();
}
