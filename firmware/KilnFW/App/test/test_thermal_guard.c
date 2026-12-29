#include <stdlib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test_common.h"
#include "../drivers/control/thermal_guard.h"
#include "../drivers/common/json_escape_ctl.h"
#define COOL_INBAND_TICK 246
#define G2B_RAMP_HF_TICK 43 /* measured: guard 1 trips 430 s in (second g2 window is skipped) */

static thermal_guard_input_t base_input(void)
{
    /* Zero-initialized, not just declared, so every field this function
     * doesn't set explicitly below (peer_c/peer_ok/peer_count/
     * peer_index_self, and now progress_rise_check_relaxed) reads as its
     * documented "off"/"not configured" value rather than whatever
     * garbage happened to be on the stack. Without this, an uninitialized
     * progress_rise_check_relaxed could read nonzero by pure stack-content
     * luck and silently relax guard 1 in tests that exist specifically to
     * prove it trips -- exactly the false-negative class this whole task
     * is about not shipping. */
    thermal_guard_input_t in = {0};
    in.g1_probe_ok = true; /* G1QUICK-M4 round 5: the tracker asks only for a zone the executor may probe; only the model hold duty switches the rule on (no test sets one by accident) */
    in.sensor_ok = true;
    in.measurement_c = 20.0f;
    in.setpoint_c = 20.0f;
    in.commanded_duty = 0.0f;
    in.dt_s = 10.0f;
    return in;
}


/* g4cool: guard 4 does not trip an above-band zone whose heat is off and which is falling (see thermal_guard.c). */
typedef struct {
    thermal_guard_state_t s;
    int trip_tick; /* 1-based tick of the trip, -1 none */
} g4c_run_t;

/* Settle at the setpoint, then drive `ticks` ticks of 10 s: temperature from t0 falling `fall_per_tick` per tick
 * (exponential toward 20 C with tau when tau > 0, else linear); natural = the model's natural cooling rate input. */
static void g4c_run(g4c_run_t *r, float t0, float fall_per_tick, float tau_s, float natural_c_per_min, float duty, float lead_c, int ticks)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_reset(&r->s);
    r->trip_tick = -1;
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 300.0f;
    in.measurement_c = 300.0f;
    in.commanded_duty = 0.5f;
    (void)thermal_guard_tick(&r->s, &cfg, &in); /* settled */
    in.commanded_duty = duty;
    in.lead_c = lead_c;
    float t = t0;
    for (int i = 1; i <= ticks && r->trip_tick < 0; i++) {
        in.measurement_c = t;
        in.natural_cool_rate_c_per_min = natural_c_per_min;
        if (thermal_guard_tick(&r->s, &cfg, &in)) r->trip_tick = i;
        t = tau_s > 0.0f ? 20.0f + (t - 20.0f) * expf(-10.0f / tau_s) : t - fall_per_tick;
    }
}


/* coolend: guard 4 below its switch point (model term under 0.5 C): judged by "not rising", two consecutive rising windows trip. */
static float s_tail_rate = 0.0f; /* natural_cool_rate_tail_c_per_min the helpers pass (0 = the producer supplies none) */
static int g4t_run(thermal_guard_state_t *s, float t0, float delta_per_tick, float rate_c_per_min, float setpoint_c, int ticks)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f}; /* guard 3 inert: this is guard 4 alone */
    thermal_guard_reset(s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = setpoint_c;
    in.measurement_c = setpoint_c;
    in.commanded_duty = 0.5f;
    (void)thermal_guard_tick(s, &cfg, &in); /* settled */
    in.commanded_duty = 0.0f;
    float t = t0;
    for (int i = 1; i <= ticks; i++) {
        in.measurement_c = t;
        in.natural_cool_rate_c_per_min = rate_c_per_min;
        in.natural_cool_rate_tail_c_per_min = s_tail_rate;
        if (thermal_guard_tick(s, &cfg, &in)) return i;
        t += delta_per_tick;
    }
    return -1;
}

/* WEBUNIT: guard detail texts carry unit markers; the web exit (kiln_json_escape_ctl) renders them in the user's unit,
 * every machine exit (log, stored record, kiln_json_escape_ctl_plain) reads plain Celsius, and a short buffer never
 * leaves half a number. */
static void webunit_check_text(const char *detail, const char *want_c, const char *want_f, const char *what)
{
    char c_out[160], f_out[160], plain[160];
    kiln_json_escape_ctl_mode(detail, c_out, sizeof(c_out), 0);
    kiln_json_escape_ctl_mode(detail, f_out, sizeof(f_out), 1);
    kiln_json_escape_ctl_plain(detail, plain, sizeof(plain));
    TEST_CHECK(strcmp(c_out, want_c) == 0 && strcmp(plain, want_c) == 0, what);
    TEST_CHECK(strcmp(f_out, want_f) == 0, what);
    TEST_CHECK(strchr(c_out, '\x01') == NULL && strchr(f_out, '\x02') == NULL && strstr(f_out, "u000") == NULL, "no marker byte survives a web render");
    /* the smallest buffers: always NUL-terminated, always a prefix of the full text, and never a number cut in the middle */
    const char *full[2] = {want_c, want_f};
    for (int u = 0; u < 2; u++) {
        for (size_t cap = 1; cap <= strlen(full[u]) + 2; cap++) {
            char small[160];
            memset(small, 'x', sizeof(small));
            kiln_json_escape_ctl_mode(detail, small, cap, u);
            size_t n = strlen(small);
            TEST_CHECK(n < cap && strncmp(small, full[u], n) == 0, "short buffer: a clean prefix, terminated");
            if (n > 0 && n < strlen(full[u]) && (small[n - 1] >= '0' && small[n - 1] <= '9')) {
                const char nx = full[u][n];
                TEST_CHECK(!((nx >= '0' && nx <= '9') || nx == '.' || nx == 'C' || nx == 'F'), "short buffer: no number cut in the middle");
            }
        }
    }
}

static void test_webunit_guard_texts(void)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f};
    thermal_guard_state_t s;
    thermal_guard_input_t in = base_input();
    thermal_guard_reset(&s);
    in.measurement_c = 1400.0f;
    TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) && s.reason == THERMAL_GUARD_TRIP_MAX_TEMP, "webunit: max temp trips");
    webunit_check_text(s.detail, "1400.0C >= max_temp_c 1300.0C", "2552.0F >= max_temp_c 2372.0F", "webunit: max temp text, C and F");
    thermal_guard_reset(&s);
    in.measurement_c = -30.0f;
    TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) && s.reason == THERMAL_GUARD_TRIP_MIN_TEMP, "webunit: min temp trips");
    webunit_check_text(s.detail, "-30.0C <= min_temp_c -20.0C", "-22.0F <= min_temp_c -4.0F", "webunit: min temp text (negative numbers), C and F");
    /* a difference converts without +32, a rate keeps its per-minute */
    char o[160];
    kiln_json_escape_ctl_mode("heating commanded but temperature falling 0.50\x02" "C/min (2nd window)", o, sizeof(o), 1);
    TEST_CHECK(strcmp(o, "heating commanded but temperature falling 0.90F/min (2nd window)") == 0, "webunit: rate converts x9/5 without +32");
    kiln_json_escape_ctl_mode("rose 12.5\x02" "C; reads 100.0\x01" "C; end", o, sizeof(o), 1);
    TEST_CHECK(strcmp(o, "rose 22.5F; reads 212.0F; end") == 0, "webunit: delta and abs in one text, one text");
    /* the drift texts (g4 cool window) fit the 96 B fault text behind 'zone N: ' with their markers */
    TEST_CHECK(g4t_run(&s, 60.0f, 0.0f, 0.201f, 20.0f, 180) == 60 && strstr(s.detail, "not falling") != NULL, "webunit: drift text produced");
    TEST_CHECK(strlen(s.detail) <= 87, "webunit: the marked 'not falling' text still fits behind a lead-in inside 96 B");
    kiln_json_escape_ctl_mode(s.detail, o, sizeof(o), 1);
    TEST_CHECK(strstr(o, "F over setpoint") != NULL && strchr(o, 'C') == NULL, "webunit: the drift text shows F only");
}

static void g4tail_tests(void)
{
    thermal_guard_state_t s;
    const float tail_rate = 0.1f; /* model term 0.25 C: under 0.5 C, the kiln cannot reliably fall a measurable amount here */
    TEST_CHECK(thermal_guard_g4_tail(tail_rate, 600.0f) && !thermal_guard_g4_tail(0.5f, 600.0f) && !thermal_guard_g4_tail(0.0f, 600.0f) &&
                   !thermal_guard_g4_tail(NAN, 600.0f) && !thermal_guard_g4_tail(-1.0f, 600.0f),
               "coolend: the switch point helper: small rate = tail, big rate / unknown rate = the fall rule");
    TEST_CHECK(g4t_run(&s, 60.0f, 0.0f, tail_rate, 20.0f, 360) < 0 && s.cool_exempt_windows >= 5 && s.cool_tail,
               "coolend: flat tail for 6 windows: no trip (a flat or slow window passes and restarts the clock)");
    TEST_CHECK(g4t_run(&s, 60.0f, -0.1f / 60.0f, tail_rate, 20.0f, 360) < 0, "coolend: slowly falling tail (0.1 C per window): no trip");
    TEST_CHECK(g4t_run(&s, 60.0f, 0.9f / 60.0f, tail_rate, 20.0f, 360) < 0, "coolend: rising 0.9 C per window (under the 1.0 C rise bar): no trip");
    int trip = g4t_run(&s, 60.0f, 1.2f / 60.0f, tail_rate, 20.0f, 360);
    TEST_CHECK(trip == 120 && s.reason == THERMAL_GUARD_TRIP_DRIFT && strstr(s.detail, "rose again"),
               "coolend: rising 1.2 C per window trips at the end of the SECOND rising window (tick 120) with the 'rose again' text");
    TEST_CHECK(strlen(s.detail) <= 87, "L3: the 'rose again' text fits behind a 'zone N: ' lead-in inside the 96 B fault text");
    {   /* one rising window then flat, then rising again after a passing window: never two in a row */
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 20.0f; in.measurement_c = 20.0f; in.commanded_duty = 0.5f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 0.0f;
        in.natural_cool_rate_c_per_min = tail_rate;
        float t = 60.0f;
        int tr = -1;
        for (int i = 1; i <= 600 && tr < 0; i++) {
            int win = (i - 1) / 60; /* windows 0..9: rise on windows 0, 2, 4, 6, 8 (alternating): never consecutive */
            t += (win % 2 == 0) ? 1.5f / 60.0f : -1.5f / 60.0f;
            in.measurement_c = t;
            if (thermal_guard_tick(&s, &cfg, &in)) tr = i;
        }
        TEST_CHECK(tr < 0, "coolend: alternating rising and falling windows never trip");
    }
    /* boundary: the model term exactly at 0.5 C stays on the fall rule; just under it is the tail */
    {
        const float m_at = 0.25f * 0.2f / 60.0f * 600.0f; /* the guard's own expression */
        TEST_CHECK(thermal_guard_g4_tail(0.2f, 600.0f) == (m_at < 0.5f), "coolend: boundary: rate 0.2 C/min is classified exactly by 'model term < 0.5 C'");
        TEST_CHECK(thermal_guard_g4_tail(0.199f, 600.0f) && !thermal_guard_g4_tail(0.201f, 600.0f), "coolend: boundary: 0.199 is the tail, 0.201 is not");
        TEST_CHECK(g4t_run(&s, 60.0f, 0.0f, 0.199f, 20.0f, 180) < 0, "coolend: boundary: flat at rate 0.199 passes (tail)");
        TEST_CHECK(g4t_run(&s, 60.0f, 0.0f, 0.201f, 20.0f, 180) == 60 && strstr(s.detail, "not falling"), "coolend: boundary: flat at rate 0.201 trips as on dev (fall rule, 60 ticks)");
    }
    /* no stored model: the default tau 43200 s puts the switch point at ambient + 144 C (164 C at ambient 20 C) */
    {
        float r163 = thermal_guard_natural_cool_rate(163.0f, 20.0f, 0.0f), r165 = thermal_guard_natural_cool_rate(165.0f, 20.0f, 0.0f);
        TEST_CHECK(g4t_run(&s, 163.0f, 0.0f, r163, 20.0f, 180) < 0 && s.cool_tail, "coolend: no model, flat at 163 C (below the switch point): passes");
        TEST_CHECK(g4t_run(&s, 165.0f, 0.0f, r165, 20.0f, 180) == 60 && !s.cool_tail && strstr(s.detail, "not falling"), "coolend: no model, flat at 165 C (above): trips at tick 60 exactly as on dev");
        TEST_CHECK(strlen(s.detail) <= 87, "L3: the 'not falling' text fits behind a 'zone N: ' lead-in inside the 96 B fault text");
    }
    /* with a stored model (tau 14600 s) the switch point is T - Ta = tau/300 = 48.7 C */
    {
        float r60 = thermal_guard_natural_cool_rate(60.0f, 20.0f, 14600.0f), r70 = thermal_guard_natural_cool_rate(70.0f, 20.0f, 14600.0f);
        TEST_CHECK(g4t_run(&s, 60.0f, 0.0f, r60, 20.0f, 180) < 0 && s.cool_tail, "coolend: model tau 14600 s, flat at 60 C (40 C over ambient): passes");
        TEST_CHECK(g4t_run(&s, 70.0f, 0.0f, r70, 20.0f, 180) == 60 && !s.cool_tail, "coolend: model tau 14600 s, flat at 70 C (50 C over ambient, above the switch point): trips at tick 60 as on dev");
    }
    /* above the switch point nothing changed: a weld-like rise trips at tick 60 (dev), below it at tick 120 */
    TEST_CHECK(g4t_run(&s, 300.0f, 1.0f / 6.0f, thermal_guard_natural_cool_rate(300.0f, 20.0f, 0.0f), 20.0f, 180) == 120 && !s.cool_tail,
               "coolend: above the switch point (real rate 0.39 C/min) a rising zone without a proven-live sensor trips at tick 120 (dev 60 plus the 10 minute grace, owner decision 2026-12-21)");
    TEST_CHECK(g4t_run(&s, 60.0f, 1.0f / 6.0f, tail_rate, 20.0f, 180) == 120, "coolend: below it a rising zone (10 C per window) trips at tick 120");
    /* a non-finite or unknown rate keeps the fall rule (never the tail) */
    TEST_CHECK(g4t_run(&s, 60.0f, 0.0f, 0.0f, 20.0f, 180) == 60, "coolend: an unknown rate (0) keeps the 0.5 C fall rule");
}

/* coolend review: sequence runner. meas[i] / duty[i] per 10 s tick; guard 3 inert. Returns the tripping tick (1-based) or -1. */
static int g4t_seq(thermal_guard_state_t *s, float rate, float setpoint_c, const float *meas, const float *duty, int n)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f};
    thermal_guard_reset(s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = setpoint_c;
    in.measurement_c = setpoint_c;
    in.commanded_duty = 0.5f;
    (void)thermal_guard_tick(s, &cfg, &in);
    for (int i = 0; i < n; i++) {
        in.measurement_c = meas[i];
        in.commanded_duty = duty ? duty[i] : 0.0f;
        in.natural_cool_rate_c_per_min = rate;
        in.natural_cool_rate_tail_c_per_min = s_tail_rate;
        if (thermal_guard_tick(s, &cfg, &in)) return i + 1;
    }
    return -1;
}

/* A kiln rising `r1` over the first window, `r2` over the second, `r3` over the third (linear, 10 s ticks). */
static int g4t_rises(thermal_guard_state_t *s, float t0, float r1, float r2, float r3)
{
    static float m[180];
    float t = t0;
    for (int i = 0; i < 180; i++) {
        float r = i < 60 ? r1 : (i < 120 ? r2 : r3);
        t += r / 60.0f;
        m[i] = t;
    }
    return g4t_seq(s, 0.1f, 20.0f, m, NULL, 180);
}

static void g4tail_review_tests(void)
{
    thermal_guard_state_t s;
    /* MED-4: catch-up decays, real heating does not */
    TEST_CHECK(g4t_rises(&s, 100.0f, 8.0f, 3.0f, 1.0f) < 0, "coolend MED-4: a decaying tube catch-up (8 C, then 3 C: under half of the first) never trips");
    TEST_CHECK(g4t_rises(&s, 100.0f, 8.0f, 5.0f, 5.0f) == 120, "coolend MED-4: 8 C then 5 C (over half) trips at the end of the second window");
    TEST_CHECK(g4t_rises(&s, 100.0f, 2.0f, 1.2f, 0.0f) == 120, "coolend MED-4: a slow steady rise (2 C, 1.2 C) trips: the bar is half, not equal");
    TEST_CHECK(g4t_rises(&s, 100.0f, 2.0f, 0.9f, 0.9f) < 0, "coolend MED-4: second window under the 1.0 C bar does not trip");
    TEST_CHECK(g4t_rises(&s, 100.0f, 8.0f, 3.9f, 0.0f) < 0 && g4t_rises(&s, 100.0f, 8.0f, 4.4f, 0.0f) == 120,
               "coolend MED-4: the keep fraction is 0.5 of the first window's rise (the means weigh 0.9 of the linear rise)");
    /* LOW-5: a heat-on tick or a band entry between two rising windows clears the first */
    {
        static float m[200], d[200];
        float t = 100.0f;
        for (int i = 0; i < 200; i++) { t += 1.5f / 60.0f; m[i] = t; d[i] = 0.0f; }
        TEST_CHECK(g4t_seq(&s, 0.1f, 20.0f, m, d, 180) == 120, "coolend LOW-5: base case, two rising windows trip at tick 120");
        TEST_CHECK(g4t_seq(&s, 0.1f, 20.0f, m, d, 70) < 0 && s.cool_rise_prev_c > 1.0f, "coolend LOW-5: base case, after one rising window the rise is remembered");
        d[65] = 0.3f; /* one heat-on tick inside the second window voids it and forgets the first rising window (the generic drift clock still runs, so the trip tick is not the witness: the state is) */
        TEST_CHECK(g4t_seq(&s, 0.1f, 20.0f, m, d, 70) < 0 && s.cool_rise_prev_c == 0.0f, "coolend LOW-5: a heat-on tick between two rising windows clears the first");
        d[65] = 0.0f;
        for (int i = 0; i < 200; i++) m[i] = 100.0f + (i + 1) * 1.5f / 60.0f;
        m[65] = 20.0f + 10.0f; /* one tick inside the band of the setpoint (25 C) */
        TEST_CHECK(g4t_seq(&s, 0.1f, 20.0f, m, d, 70) < 0 && s.cool_rise_prev_c == 0.0f, "coolend LOW-5: a band entry between two rising windows clears the first");
    }
    /* LOW-1: window ends are 60 s means, a one-sample spike at the end never counts */
    {
        static float m[600];
        for (int i = 0; i < 600; i++) m[i] = 100.0f + ((i % 60) == 59 ? 1.8f : 0.0f);
        TEST_CHECK(g4t_seq(&s, 0.1f, 20.0f, m, NULL, 600) < 0, "coolend LOW-1: a 1.8 C single-sample spike at every window end is averaged out: no trip");
    }
    /* LOW-7: a rising window is not an exempt window */
    {
        static float m[60];
        for (int i = 0; i < 60; i++) m[i] = 100.0f + 1.5f * (i + 1) / 60.0f;
        TEST_CHECK(g4t_seq(&s, 0.1f, 20.0f, m, NULL, 60) < 0 && s.cool_exempt_windows == 0 && !s.cool_exempt_now, "coolend LOW-7: a single rising window sets neither cool_exempt_now nor the exempt count");
    }
    /* MED-1: a stored tau above the no-model default cannot raise the switch point (the tail rate is clamped); the fall rule's rate is not */
    {
        float r_big = thermal_guard_natural_cool_rate(170.0f, 20.0f, 86400.0f), r_def = thermal_guard_natural_cool_rate(170.0f, 20.0f, 0.0f);
        float t_big = thermal_guard_natural_cool_rate_tail(170.0f, 20.0f, 86400.0f);
        TEST_CHECK(t_big == r_def && r_big < r_def * 0.51f, "coolend MED-1: tau 86400 s: the tail rate is clamped to the no-model default, the fall rule's rate is the stored tau's (half of it)");
        s_tail_rate = t_big;
        TEST_CHECK(g4t_run(&s, 170.0f, 0.0f, r_big, 20.0f, 180) == 60 && !s.cool_tail && fabsf(s.cool_need_c - 0.5f) < 0.001f,
                   "coolend MED-1: flat at 170 C with a stored tau of 86400 s is judged by the fall rule (trips at tick 60); its need is the unclamped 0.5 C");
        s_tail_rate = 0.0f;
        TEST_CHECK(g4t_run(&s, 170.0f, 0.0f, r_big, 20.0f, 180) < 0 && s.cool_tail, "coolend MED-1: a producer that supplies no tail rate gets the rate itself (no clamp: documented limit of the fallback)");
        TEST_CHECK(thermal_guard_natural_cool_rate_tail(300.0f, 20.0f, 86400.0f) > 0.38f, "coolend MED-1: at ambient + 280 C the clamped tail rate is the default's");
        /* the fall rule's need is exactly what it was before coolend: from the unclamped stored tau */
        float r_fall = thermal_guard_natural_cool_rate(400.0f, 20.0f, 86400.0f);
        s_tail_rate = thermal_guard_natural_cool_rate_tail(400.0f, 20.0f, 86400.0f);
        (void)g4t_run(&s, 400.0f, -1.0f, r_fall, 20.0f, 3);
        TEST_CHECK(fabsf(s.cool_need_c - (0.25f * r_fall / 60.0f * 600.0f)) < 0.001f, "coolend MED-1: need comes from the unclamped stored tau (no doubling)");
        s_tail_rate = 0.0f;
    }
    /* M1 part 2: the fall rule compares 60 s means, not single samples */
    {
        static float m[120];
        for (int i = 0; i < 120; i++) m[i] = 800.0f - ((i % 60) == 59 ? 1.5f : 0.0f); /* a flat kiln with one low sample at the end of each window */
        TEST_CHECK(g4t_seq(&s, 0.0f, 20.0f, m, NULL, 120) == 60, "coolend M1: a flat kiln above the band with one low end sample per window trips at tick 60 (a single-sample fall would have passed)");
        for (int i = 0; i < 120; i++) m[i] = 800.0f - (float)i * (0.7f / 60.0f); /* 0.7 C per window, over the 0.5 C bar on the means (0.63) */
        TEST_CHECK(g4t_seq(&s, 0.0f, 20.0f, m, NULL, 120) < 0, "coolend M1: a steady 0.7 C fall per window passes on the means");
    }
    /* L1: guard 4 exports 'in band this tick' */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .drift_hysteresis_c = 40.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 100.0f; in.measurement_c = 100.0f; in.commanded_duty = 0.0f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.drift_in_band, "coolend L1: in band at the setpoint");
        in.measurement_c = 135.0f; /* 35 C over: inside a configured 40 C band, outside the executor's 25 C line */
        (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.drift_in_band, "coolend L1: 35 C over with a configured 40 C band: guard 4 says in band");
        in.measurement_c = 145.0f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!s.drift_in_band, "coolend L1: 45 C over: out of band");
    }
    /* L4: cool_tail_live clears on band entry and on restart_windows (pause / resume) */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 20.0f; in.measurement_c = 20.0f; in.commanded_duty = 0.5f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 0.0f; in.measurement_c = 100.0f; in.natural_cool_rate_c_per_min = 0.1f;
        for (int i = 0; i < 5; i++) (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.cool_tail_live, "coolend L4: setup, tail window live");
        in.measurement_c = 30.0f; /* band entry */
        (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!s.cool_tail_live, "coolend L4: band entry clears cool_tail_live");
        in.measurement_c = 100.0f;
        for (int i = 0; i < 5; i++) (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.cool_tail_live, "coolend L4: live again");
        thermal_guard_restart_windows(&s);
        TEST_CHECK(!s.cool_tail_live && !s.cool_active, "coolend L4: restart_windows (pause / resume) clears cool_tail_live");
    }
    /* MED-3: at or below ambient is always the tail rule */
    {
        float r = thermal_guard_natural_cool_rate(20.0f, 20.0f, 0.0f), r2 = thermal_guard_natural_cool_rate(15.0f, 20.0f, 14600.0f);
        TEST_CHECK(r > 0.0f && r2 > 0.0f && thermal_guard_g4_tail(r, 600.0f) && thermal_guard_g4_tail(r2, 600.0f), "coolend MED-3: a finite reading at or below ambient has a tiny positive rate: the tail rule");
        TEST_CHECK(thermal_guard_natural_cool_rate(NAN, 20.0f, 0.0f) == 0.0f && thermal_guard_natural_cool_rate(50.0f, NAN, 0.0f) == 0.0f, "coolend MED-3: a non-finite input stays unknown (0)");
        TEST_CHECK(g4t_run(&s, 20.0f, 0.0f, r, -10.0f, 180) < 0 && s.cool_tail, "coolend MED-3: a target 30 C below a kiln flat at ambient: no guard 4 trip (tail rule)");
    }
}

static void g4c_tests(void)
{
    g4c_run_t r;
    const float nat = 60.0f * 780.0f / 6000.0f; /* natural rate at 800 C, tau 6000 s, ambient 20 C: 7.8 C/min */
    g4c_run(&r, 800.0f, 0.0f, 6000.0f, nat, 0.0f, 0.0f, 180);
    TEST_CHECK(r.trip_tick < 0, "g4cool: above band, off, falling at the natural rate for 3 drift periods: no trip");
    TEST_CHECK(r.s.cool_exempt_windows == 3 && r.s.cool_exempt_now, "g4cool: three passed windows counted, exemption flagged");
    g4c_run(&r, 800.0f, 0.0f, 0.0f, nat, 0.0f, 0.0f, 180);
    TEST_CHECK(r.trip_tick == 60 && r.s.reason == THERMAL_GUARD_TRIP_DRIFT && strstr(r.s.detail, "not falling"),
               "g4cool: plateau above the band trips after one drift period with the 'not falling' text");
    g4c_run(&r, 800.0f, 0.0f, 6000.0f * 10.0f, nat, 0.0f, 0.0f, 180);
    /* tau x10: falls 0.1 x natural; required 19.5 C per window, the fall is 7.7 C */
    TEST_CHECK(r.trip_tick == 60 && strstr(r.s.detail, "fell only") && !strstr(r.s.detail, "not falling"), "g4cool: falling at 0.1 x natural with a model trips with the 'fell only' text");
    g4c_run(&r, 800.0f, 0.4f / 60.0f, 0.0f, 0.0f, 0.0f, 0.0f, 180);
    TEST_CHECK(r.trip_tick == 60, "g4cool: 0.4 C per window without a model trips");
    g4c_run(&r, 800.0f, 0.6f / 60.0f, 0.0f, 0.0f, 0.0f, 0.0f, 180);
    TEST_CHECK(r.trip_tick < 0, "g4cool: 0.6 C per window without a model does not trip");
    g4c_run(&r, 800.0f, 5.0f, 0.0f, nat, 0.05f, 0.0f, 180);
    TEST_CHECK(r.trip_tick == 60 && !strstr(r.s.detail, "not falling"), "g4cool: duty 0.05 above the band is unchanged: normal text, normal time");
    g4c_run(&r, 300.0f - 100.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 180);
    TEST_CHECK(r.trip_tick == 60 && !strstr(r.s.detail, "not falling") && !r.s.cool_active, "g4cool: the cold side is unchanged");
    g4c_run(&r, 800.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 180);
    TEST_CHECK(r.trip_tick < 0, "g4cool: 1 C per tick falling off with no model is cooling");
    g4c_run(&r, 800.0f, 0.0f, 0.0f, 0.0f, 0.0f, -100.0f, 180);
    TEST_CHECK(r.trip_tick == 60, "g4cool: the sheath lead never enters the fall test (flat raw reading with a falling lead still trips)");

    /* heat re-commanded mid-window: normal timing restarts from there */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 300.0f;
        in.measurement_c = 300.0f;
        in.commanded_duty = 0.5f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 0.0f;
        float t = 800.0f;
        int trip = -1;
        for (int i = 1; i <= 200 && trip < 0; i++) {
            if (i == 90) in.commanded_duty = 0.05f; /* mid second window; temperature keeps falling */
            if (i == 100) in.commanded_duty = 0.0f;
            t -= 1.0f;
            in.measurement_c = t;
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        /* This pins that the drift clock does NOT restart when the heat comes back: it was reset at tick 60 (a passed window) and keeps
         * running through the commanded-on ticks 90..99, so it reaches 600 at tick 120 (a restart at 100 would trip at 160). The cool
         * window itself restarted at tick 100 and is only 21 ticks long then, so the plain drift text. */
        TEST_CHECK(trip == 120 && !strstr(s.detail, "not falling"), "g4cool: heat re-commanded mid-window restarts the cool window; normal timing applies");
    }
    /* INTBAND review 3: the zone leaves the band upward (a programmed cooling faster than the kiln can cool) while its last relay pulse is still on: the drift clock starts some seconds
     * before the heat-off window and must wait for it. Columns: ticks (10 s) the pulse outlives the exit, fall per tick, first tick of the trip (-1 none). */
    {
        static const struct { int on; float fall; int trip; const char *what; } k[] = {
            {3, 1.0f, -1, "a 30 s pulse tail, then falling: a kiln that cools slower than programmed is not a fault"},
            {3, 0.0f, 63, "a 30 s pulse tail, then flat: trips when the heat-off window ends, 30 s later"},
            {12, 1.0f, -1, "a 120 s pulse tail, then falling: still no fault"},
            {13, 1.0f, 60, "heat on for 130 s above the band: the clock does not wait"},
        };
        for (unsigned c = 0; c < sizeof(k) / sizeof(k[0]); c++) {
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f, in.measurement_c = 500.0f, in.commanded_duty = 0.25f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            float t = 800.0f;
            int trip = -1;
            for (int i = 1; i <= 200 && trip < 0; i++) {
                in.commanded_duty = i <= k[c].on ? 0.25f : 0.0f;
                t -= k[c].fall;
                in.measurement_c = t;
                if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
            }
            TEST_CHECK(trip == k[c].trip, k[c].what);
        }
    }
    /* COOLFIX review: a window the clock waited for gets no grace. A rising reading (0.5 C/min, a welded relay without a current sensor) with a 30 s pulse tail trips when the window ends; with no tail the
     * 10 minute grace is unchanged; a 10 s pulse every 650 s does not hide it. */
    {
        static const struct { int on, every, trip; const char *what; } k[] = {
            {3, 0, 63, "a pulse tail, then rising: trips when the awaited window ends, no grace"},
            {0, 0, 120, "no pulse tail, rising: the grace window is unchanged"},
            {1, 65, 61, "a pulse every 650 s, rising: still trips at the first awaited window"},
        };
        for (unsigned c = 0; c < sizeof(k) / sizeof(k[0]); c++) {
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f, in.measurement_c = 500.0f, in.commanded_duty = 0.25f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            float t = 526.0f;
            int trip = -1;
            for (int i = 1; i <= 400 && trip < 0; i++) {
                in.commanded_duty = (k[c].every ? (i - 1) % k[c].every : i - 1) < k[c].on ? 0.25f : 0.0f;
                t += 0.5f / 6.0f;
                in.measurement_c = t;
                if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
            }
            TEST_CHECK(trip == k[c].trip && s.reason == THERMAL_GUARD_TRIP_DRIFT, k[c].what);
        }
    }
    /* COOLFIX review: above the setpoint the band follows a downward correction (calibration + lead), capped at 30 C; below it and for an upward one it does not. */
    {
        static const struct { float cal, lead, err; bool in_band; const char *what; } k[] = {
            {-8.0f, 0.0f, 32.0f, true, "offset -8: 32 C over raw is 24 C over for the PID, in the band"},
            {-8.0f, 0.0f, 34.0f, false, "offset -8: 34 C over is out of the band"},
            {-5.0f, -3.0f, 32.0f, true, "offset -5 and lead -3 add up"},
            {8.0f, 0.0f, 26.0f, false, "offset +8: nothing is added here"},
            {-8.0f, 0.0f, -26.0f, false, "below the setpoint the band is unchanged"},
            {-50.0f, 0.0f, 54.0f, true, "offset -50: 30 C are added"},
            {-50.0f, 0.0f, 56.0f, false, "offset -50: never more than 30 C"},
        };
        for (unsigned c = 0; c < sizeof(k) / sizeof(k[0]); c++) {
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f, in.measurement_c = 500.0f + k[c].err, in.cal_offset_c = k[c].cal, in.lead_c = k[c].lead;
            (void)thermal_guard_tick(&s, &cfg, &in);
            TEST_CHECK(s.drift_in_band == k[c].in_band, k[c].what);
        }
    }

    /* non-finite reading: never a falling zone */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 300.0f;
        in.measurement_c = 300.0f;
        in.commanded_duty = 0.5f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 0.0f;
        in.measurement_c = NAN;
        int trip = -1;
        for (int i = 1; i <= 70 && trip < 0; i++) {
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        TEST_CHECK(trip == 60 && !s.cool_active && !strstr(s.detail, "not falling"), "g4cool: a non-finite reading never starts a cool window");

    /* the natural cooling rate helper: model, no model (slowest assumed tau), tiny / non-finite tau = no model, no rise = 0 */
    {
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(1020.0f, 20.0f, 600.0f), 100.0f, 1e-3f, "g4cool: helper: 60 x 1000 / 600 = 100 C/min");
        const float nm = 60.0f * 1000.0f / THERMAL_GUARD_TAU_MAX_S;
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(1020.0f, 20.0f, 0.0f), nm, 1e-4f, "g4cool: helper: no model (tau 0) uses the slowest assumed tau 43200 s");
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(1020.0f, 20.0f, 10.0f), nm, 1e-4f, "g4cool: helper: a tau under 60 s is no model (a tiny tau would demand an impossible fall)");
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(1020.0f, 20.0f, NAN), nm, 1e-4f, "g4cool: helper: a NaN tau is no model");
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(1020.0f, 20.0f, INFINITY), nm, 1e-4f, "g4cool: helper: an infinite tau is no model");
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(15.0f, 20.0f, 600.0f), 0.0f, 1e-6f, "g4cool: helper: not above ambient = 0");
        TEST_CHECK_NEAR(thermal_guard_natural_cool_rate(NAN, 20.0f, 600.0f), 0.0f, 1e-6f, "g4cool: helper: a non-finite temperature = 0");
    }

    /* the no-model requirement scales with the temperature: 0.25 x (T - Tamb) / 43200 s x 600 s = 4.27 C at 1250 C (not the flat 0.5 C) */
    {
        g4c_run_t r;
        const float nm = thermal_guard_natural_cool_rate(1250.0f, 20.0f, 0.0f);
        g4c_run(&r, 1250.0f, 3.0f / 60.0f, 0.0f, nm, 0.0f, 0.0f, 120); /* 2.95 C per window: over the old flat 0.5 C, under 4.27 C */
        TEST_CHECK(r.trip_tick == 60 && strstr(r.s.detail, "fell only"), "g4cool: no model at 1250 C: a 3 C fall per window trips (the requirement is 4.3 C, not the flat 0.5 C)");
        g4c_run(&r, 1250.0f, 6.0f / 60.0f, 0.0f, nm, 0.0f, 0.0f, 120); /* 5.9 C per window */
        TEST_CHECK(r.trip_tick < 0, "g4cool: no model at 1250 C: a 6 C fall per window passes");
        g4c_run(&r, 1250.0f, 3.0f / 60.0f, 0.0f, NAN, 0.0f, 0.0f, 120);
        TEST_CHECK(r.trip_tick < 0, "g4cool: a NaN rate input falls to the 0.5 C floor (a 3 C fall per window passes)");
    }
    /* DRIFT_COOL_FRAC from both sides: natural 78 C per window (7.8 C/min), requirement 0.25 x 78 = 19.5 C */
    {
        g4c_run_t r;
        g4c_run(&r, 800.0f, 0.26f, 0.0f, 7.8f, 0.0f, 0.0f, 120); /* 15.3 C per window = 0.2 x natural */
        TEST_CHECK(r.trip_tick == 60, "g4cool: a fall of 0.2 x natural trips (the factor is not below 0.2)");
        g4c_run(&r, 800.0f, 0.40f, 0.0f, 7.8f, 0.0f, 0.0f, 120); /* 23.6 C per window = 0.3 x natural */
        TEST_CHECK(r.trip_tick < 0, "g4cool: a fall of 0.3 x natural passes (the factor is not above 0.3)");
    }
    /* the requirement is fixed when the window starts: a rate input that jumps mid-window does not move it */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 300.0f, in.measurement_c = 300.0f, in.commanded_duty = 0.5f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 0.0f;
        float t = 800.0f;
        int trip = -1;
        for (int i = 1; i <= 60 && trip < 0; i++) {
            in.natural_cool_rate_c_per_min = i == 1 ? 7.8f : 1000.0f;
            in.measurement_c = t;
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
            t -= 0.40f;
        }
        TEST_CHECK(trip < 0 && s.cool_exempt_windows == 1, "g4cool: the requirement is fixed at the window start (a later rate jump does not raise it)");
    }
    /* band re-entry clears the window and the exemption flag; a real heat tick clears the flag */
    {
        g4c_run_t r;
        g4c_run(&r, 800.0f, 1.0f, 0.0f, 7.8f, 0.0f, 0.0f, 70);
        TEST_CHECK(r.s.cool_exempt_now && r.s.cool_exempt_windows == 1, "g4cool: after one passed window the exemption is flagged");
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 300.0f, in.measurement_c = 310.0f, in.commanded_duty = 0.0f;
        (void)thermal_guard_tick(&r.s, &cfg, &in);
        TEST_CHECK(!r.s.cool_active && !r.s.cool_exempt_now && r.s.at_setpoint_elapsed_s == 0.0f, "g4cool: coming back inside the band clears the cool window and the exemption flag");
        g4c_run(&r, 800.0f, 1.0f, 0.0f, 7.8f, 0.0f, 0.0f, 70);
        in.measurement_c = 700.0f, in.commanded_duty = 0.3f;
        (void)thermal_guard_tick(&r.s, &cfg, &in);
        TEST_CHECK(!r.s.cool_active && !r.s.cool_exempt_now, "g4cool: a commanded-on tick clears the cool window and the exemption flag");
    }
    /* dashclarity H1c: a trip clears the exemption flag (a tripped zone is not "cooling slower than programmed") */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        g4c_run(&r, 800.0f, 0.0f, 6000.0f, nat, 0.0f, 0.0f, 180);
        TEST_CHECK(r.s.cool_exempt_now && !r.s.is_tripped, "g4cool: setup, exemption flagged and not tripped");
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 300.0f, in.measurement_c = 1400.0f, in.commanded_duty = 0.0f;
        TEST_CHECK(thermal_guard_tick(&r.s, &cfg, &in) && r.s.is_tripped, "g4cool: an over-temperature reading trips");
        TEST_CHECK(!r.s.cool_exempt_now, "g4cool: trip() clears cool_exempt_now");
    }
    /* pause / resume: thermal_guard_restart_windows clears the cool window, so the first window after a resume measures its own fall */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 300.0f, in.measurement_c = 300.0f, in.commanded_duty = 0.5f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 0.0f;
        in.measurement_c = 800.0f;
        for (int i = 1; i <= 20; i++) (void)thermal_guard_tick(&s, &cfg, &in); /* a window opens at 800 C */
        TEST_CHECK(s.cool_active, "g4cool: a cool window is open before the pause");
        thermal_guard_restart_windows(&s);
        TEST_CHECK(!s.cool_active && s.cool_elapsed_s == 0.0f && s.cool_start_c == 0.0f && !s.cool_exempt_now, "g4cool: restart_windows clears the cool window state");
        in.measurement_c = 700.0f; /* the kiln cooled 100 C during the pause, then sits flat */
        int trip = -1;
        for (int i = 1; i <= 80 && trip < 0; i++) if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        TEST_CHECK(trip > 0 && strstr(s.detail, "not falling"), "g4cool: after a resume the first window measures its own fall (flat = trips; the pause's 100 C does not count)");
    }
    /* heat-off notion = guard 3's: a duty below the minimum on-time (relay_held_off) does not void the window; a real on pulse does */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        for (int variant = 0; variant < 2; variant++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 300.0f, in.measurement_c = 300.0f, in.commanded_duty = 0.5f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            float t = 800.0f;
            int trip = -1;
            for (int i = 1; i <= 240 && trip < 0; i++) {
                in.commanded_duty = (i % 60 == 30) ? 0.02f : 0.0f; /* a one-tick blip in the middle of every window */
                in.relay_held_off = variant == 0 && in.commanded_duty > 0.0f; /* variant 0: rendered OFF (below the minimum on-time); 1: a real on pulse */
                in.natural_cool_rate_c_per_min = 7.8f;
                in.measurement_c = t;
                if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
                t -= 1.0f;
            }
            if (variant == 0) TEST_CHECK(trip < 0 && s.cool_exempt_windows == 4, "g4cool: duty blips rendered OFF every 600 s during an honest cool: no trip, every window passes");
            else TEST_CHECK(trip == 60 && !strstr(s.detail, "not falling"), "g4cool: a real on pulse in the window voids it: the drift clock keeps running and trips at the normal time");
        }
    }
    }
}


/* g3gate: the ride-through CT-only tick (the real-entry path is in test_profile_executor_prestart.c). */
static void g3gate_tests(void)
{
    thermal_guard_state_t s;
    /* ride-through CT-only tick */
    for (int v = 0; v < 4; v++) {
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.sensor_ok = false;
        in.measurement_c = NAN;
        in.ct_evidence = (v != 1);
        in.ct_current_a = 15.0f;
        in.ct_weld_threshold_a = 3.8f;
        in.commanded_duty = (v == 2) ? 1.0f : 0.0f;
        in.on_off_zone = (v == 3);
        bool tripped = false;
        for (int tick = 1; tick <= 40 && !tripped; tick++) tripped = thermal_guard_ct_tick(&s, &in);
        TEST_CHECK(tripped == (v == 0), v == 0 ? "g3gate ride-through zone, relay off, CT current flowing: trips by current"
                                      : v == 1 ? "g3gate ride-through zone without CT evidence: no trip (no temperature path)"
                                      : v == 2 ? "g3gate ride-through zone with the relay commanded on: no trip"
                                               : "g3gate on/off zone: no trip");
    }
    {
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.sensor_ok = false;
        in.measurement_c = NAN;
        bool tripped = false;
        for (int tick = 1; tick <= 400 && !tripped; tick++) tripped = thermal_guard_ct_tick(&s, &in);
        TEST_CHECK(!tripped && !s.is_tripped, "g3gate ride-through CT tick never trips on a dead reading alone");
    }
}

/* szct: the single-zone relay's low half-cycle: commanded duty positive (0.15), relay actually written off. Only guard 3's CT path may open. */
static void szct_tests(void)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    int tick;
    bool tripped;
    /* (a) CT current while written off trips after the 30 s wait + 60 s sustain, by the CT rule, at positive commanded duty. */
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.commanded_duty = 0.15f;
    in.relay_written_off = true;
    in.ct_evidence = true;
    in.ct_current_a = 10.0f;
    in.ct_weld_threshold_a = 1.5f;
    tripped = false;
    for (tick = 1; tick <= 200 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg, &in);
    TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY && strstr(s.detail, "element current is flowing") != NULL, "szct (a) written-off relay + CT current trips by the CT rule at commanded duty 0.15");
    TEST_CHECK(tripped && tick - 1 >= 90 && tick - 1 <= 95, "szct (a) ...after the 30 s wait and 60 s sustain");
    /* (b) a single written-on tick inside the stretch restarts the wait. */
    thermal_guard_reset(&s);
    tripped = false;
    int first = -1;
    for (tick = 1; tick <= 400 && !tripped; tick++) {
        in.relay_written_off = (tick != 80);
        tripped = thermal_guard_tick(&s, &cfg, &in);
        if (tripped) first = tick;
    }
    TEST_CHECK(first > 80 + 88 && first <= 80 + 95, "szct (b) one written-on tick restarts the whole 90 s evidence time");
    /* (c) the temperature paths stay unarmed: a huge rise with no CT evidence and no CT current never trips guard 3. */
    thermal_guard_reset(&s);
    in = base_input();
    in.dt_s = 1.0f;
    in.commanded_duty = 0.15f;
    in.relay_written_off = true;
    tripped = false;
    for (tick = 1; tick <= 1500 && !tripped; tick++) {
        in.measurement_c = 20.0f + 0.5f * (float)tick;
        in.setpoint_c = in.measurement_c;
        tripped = thermal_guard_tick(&s, &cfg, &in);
    }
    TEST_CHECK(!tripped, "szct (c) no CT: the margin and rate paths stay unarmed in a written-off low half-cycle");
    /* (d) CT absent (ct_evidence false) with the flag set never trips on current. */
    thermal_guard_reset(&s);
    in = base_input();
    in.dt_s = 1.0f;
    in.commanded_duty = 0.15f;
    in.relay_written_off = true;
    in.ct_current_a = 10.0f;
    in.ct_weld_threshold_a = 1.5f;
    tripped = false;
    for (tick = 1; tick <= 400 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg, &in);
    TEST_CHECK(!tripped, "szct (d) no per-zone CT evidence: no trip");
    /* (e) stretch -> heat-off window -> stretch: nothing carries over and nothing trips early. */
    thermal_guard_reset(&s);
    in = base_input();
    in.dt_s = 1.0f;
    in.ct_evidence = true;
    in.ct_current_a = 10.0f;
    in.ct_weld_threshold_a = 1.5f;
    tripped = false;
    for (tick = 1; tick <= 60 && !tripped; tick++) { in.commanded_duty = 0.15f; in.relay_written_off = true; tripped = thermal_guard_tick(&s, &cfg, &in); }
    TEST_CHECK(!tripped && s.ct_stretch_active, "szct (e) 60 s into a stretch: no trip yet");
    /* a heat-off window (commanded 0) takes over, with CT at 0 A so only the wait is observed */
    in.ct_current_a = 0.0f;
    in.commanded_duty = 0.0f;
    for (tick = 1; tick <= 10 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg, &in);
    TEST_CHECK(!tripped && !s.ct_stretch_active && s.off_window_active, "szct (e) the heat-off window clears the stretch flag");
    /* back to a stretch with 10 A: the wait and the sustain start from zero (trip at about 90 s, not sooner) */
    in.ct_current_a = 10.0f;
    in.commanded_duty = 0.15f;
    in.relay_written_off = true;
    int back = -1;
    for (tick = 1; tick <= 200 && !tripped; tick++) { tripped = thermal_guard_tick(&s, &cfg, &in); if (tripped) back = tick; }
    TEST_CHECK(tripped && back >= 90 && back <= 95, "szct (e) a new stretch after a heat-off window needs the full wait and sustain again");
}


/* ATWIN H1: guard 7 judges the reading only while heat is delivered. A duty the relay cannot render (relay_held_off) delivered nothing, so an unchanged reading proves nothing;
 * a really frozen thermocouple is still found 600 s after the first real heat pulse. dt is 10 s here (base_input). */
static void test_atwin_frozen_pauses_while_held_off(void)
{
    TEST_SECTION("ATWIN H1: guard 7 pauses only while the relay is held off; trips 600 s after heat starts");
    for (int held_ticks = 0; held_ticks <= 1000; held_ticks += 500) { /* 0: heat from the start (control); 5000 s and 10000 s held off first */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.1f;
        in.measurement_c = 20.0f;
        bool tripped = false;
        int trip_tick = -1;
        for (int i = 0; i < held_ticks + 200 && !tripped; i++) {
            in.relay_held_off = i < held_ticks;
            tripped = thermal_guard_tick(&s, &cfg, &in);
            if (tripped) trip_tick = i;
        }
        char lbl[120];
        snprintf(lbl, sizeof lbl, "reading steady, relay held off for %d ticks, then heat: guard 7 trips 600 s (60 ticks) after the first pulse", held_ticks);
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN && trip_tick >= held_ticks + 58 && trip_tick <= held_ticks + 62, lbl);
    }
    {   /* a warm kiln with the relay held off cools: an unchanged reading there is a frozen thermocouple, no pause (a 120 C drying hold on a 60 s / 10 s zone) */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.1f;
        in.measurement_c = 120.0f;
        in.relay_held_off = true;
        int trip_tick = -1;
        for (int i = 0; i < 200 && trip_tick < 0; i++) if (thermal_guard_tick(&s, &cfg, &in)) trip_tick = i;
        TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_FROZEN && trip_tick >= 58 && trip_tick <= 62, "held off at 120 C, reading unchanged: guard 7 trips after 600 s");
    }
    for (int side = 0; side < 2; side++) {   /* the bound itself: 59 C still pauses, 61 C does not */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.1f;
        in.measurement_c = side == 0 ? 59.0f : 61.0f;
        in.relay_held_off = true;
        int trip_tick = -1;
        for (int i = 0; i < 200 && trip_tick < 0; i++) if (thermal_guard_tick(&s, &cfg, &in)) trip_tick = i;
        TEST_CHECK(side == 0 ? s.reason != THERMAL_GUARD_TRIP_FROZEN : (s.reason == THERMAL_GUARD_TRIP_FROZEN && trip_tick >= 58 && trip_tick <= 62), side == 0 ? "held off at 59 C, reading unchanged: the pause holds, guard 7 does not trip (another guard may)" : "held off at 61 C, reading unchanged: guard 7 trips after 600 s");
    }
    {   /* a pulse window in the middle only pauses the timer in the held-off ones: still found, after 600 s of real heat in total */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.1f;
        in.measurement_c = 20.0f;
        bool tripped = false;
        for (int i = 0; i < 300 && !tripped; i++) {
            in.relay_held_off = (i % 2) == 0;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN, "alternating pulse and held-off windows: a frozen reading is still found (heat is delivered half the time)");
    }
}

/* tcdrop L5: a held reading is not a measurement: guard 7 does not count it as a frozen sample, guard 3's rate path does not judge a window that contains one. */
static void test_tcdrop_l5_held_ticks(void)
{
    TEST_SECTION("tcdrop L5: guard 7 timer pauses on held ticks; guard 3 rate path skips a window with a held tick; the CT path and margin are unchanged");
    {   /* guard 7: 30 held ticks of a frozen value, then 40 live ones: 400 s of live freeze < 600 s, no trip */
        for (int held_mode = 0; held_mode < 2; held_mode++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.commanded_duty = 1.0f;
            in.measurement_c = 300.0f;
            bool tripped = false;
            for (int i = 0; i < 70 && !tripped; i++) {
                in.reading_held = (held_mode == 1) && i < 30;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (held_mode == 0) TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN, "L5 control: 70 live frozen ticks (700 s) trip guard 7");
            else TEST_CHECK(!tripped, "L5: the same 700 s with 300 s of it held does not trip guard 7 (held ticks are not frozen samples)");
        }
    }
    {   /* guard 3 rate path: a welded-looking climb with heat off; margin set out of reach so only the rate path can trip */
        for (int held_mode = 0; held_mode < 2; held_mode++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                       .off_settle_s = 30.0f, .runaway_rate_c_per_min = 10.0f, .runaway_margin_c = 5000.0f};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 100.0f;
            in.measurement_c = 100.0f;
            in.commanded_duty = 0.0f;
            bool tripped = false;
            for (int i = 0; i < 58 && !tripped; i++) {
                in.reading_held = (held_mode == 1) && (i % 3 == 0);
                if (!in.reading_held) in.measurement_c += 3.0f; /* a held tick repeats the last trusted value */
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (held_mode == 0) TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY, "L5 control: the rate path alone trips a live 18 C/min climb");
            if (held_mode == 1) TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY, "L5/M1: a held tick in every rate window does not switch the rate path off (windows end on live ticks, real elapsed time)");
        }
    }
}

/* tcdrop M1/LOW 2: a rate window is defined by LIVE end points. A held tick repeats the last trusted value (it does not rise), so a window that ended or started on a held
 * tick would carry a stale value: its own rate is understated and the next window's overstated. 15 s held runs (the longest the hold allows) every 60 s, at every offset against
 * the window ends: a weld just over the limit (10.14 C/min against 10) is still caught within about one window of the undisturbed time, and a slow healthy rise just under it (9.8 C/min)
 * never trips (an end on a held tick makes the next window read 9.8 + 2.45 C/min). */
static void test_tcdrop_m1_rate_window_live_end_points(void)
{
    TEST_SECTION("tcdrop M1: guard 3 rate path with 15 s held runs every 47 s at every offset -- a weld is still caught within one extra window; a slow healthy rise never trips");
    int trip_tick[14];
    for (int mode = 0; mode < 14; mode++) { /* 0 undisturbed weld, 1..12 weld with held runs at offsets 0,5..55 against the window ends, 13 slow healthy rise with held runs */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                   .off_settle_s = 30.0f, .runaway_rate_c_per_min = 10.0f, .runaway_margin_c = 5000.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 100.0f;
        in.commanded_duty = 0.0f;
        bool tripped = false;
        trip_tick[mode] = -1;
        const float step = (mode == 13) ? 0.1633f : 0.169f;
        for (int i = 0; i < 700 && !tripped; i++) {
            in.reading_held = (mode != 0) && ((i + 5 * (mode - 1)) % 47) < 15; /* a period that is not the window length, so the window ends drift against the held runs */
            if (!in.reading_held) in.measurement_c = 100.0f + step * (float)i; /* a held tick repeats the last trusted value */
            if (mode == 13) in.setpoint_c = in.measurement_c; /* the healthy rise follows its setpoint (guard 4 is not what this test is about) */
            tripped = thermal_guard_tick(&s, &cfg, &in);
            if (tripped) { trip_tick[mode] = i; if (mode == 13) printf("  note: slow healthy rise tripped at %d [%s]\n", i, s.detail); }
        }
    }
    TEST_CHECK(trip_tick[0] >= 0, "control: the undisturbed weld is caught by the rate path");
    for (int mode = 1; mode <= 12; mode++) {
        char msg[120];
        snprintf(msg, sizeof msg, "the weld with 15 s held runs at offset %d is caught within one extra window of the undisturbed time", 5 * (mode - 1));
        TEST_CHECK(trip_tick[mode] >= 0 && trip_tick[mode] <= trip_tick[0] + 60, msg);
    }
    TEST_CHECK(trip_tick[13] < 0, "a slow healthy rise (9.8 C/min against a 10 limit) with the same held runs does not trip");
}
/* G3NOISE: guard 3's rate path judges the slope over a sliding 180 s span (three 60 s windows), so uniform reading noise of N C peak to peak moves the verdict by N/3 C/min, not N C/min. */
static float g3n_uniform(uint32_t *rng)
{
    *rng = *rng * 1664525u + 1013904223u; /* deterministic LCG */
    return ((float)(*rng >> 8) / 16777216.0f) - 0.5f; /* uniform in [-0.5, 0.5) */
}

/* One heat-off run: true temperature flat (rise_c_per_min 0) or rising, reading noise of noise_pp C peak to peak; returns the 0-based tick of the trip, -1 for none. */
static int g3n_run(float rise_c_per_min, float noise_pp, uint32_t seed, int ticks, thermal_guard_state_t *keep)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .runaway_margin_c = 5000.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.no_setpoint = true;
    uint32_t rng = seed * 2654435761u + 12345u;
    int trip_at = -1;
    for (int i = 0; i < ticks && trip_at < 0; i++) {
        in.measurement_c = 120.0f + rise_c_per_min * (float)i / 6.0f + noise_pp * g3n_uniform(&rng);
        if (thermal_guard_tick(&s, &cfg, &in)) trip_at = i;
    }
    if (keep) *keep = s;
    return trip_at;
}

static void test_g3noise_span(void)
{
    TEST_SECTION("G3NOISE: guard 3 rate path over a 180 s span -- no false welded-relay fault under reading noise; a real weld is still caught; span history is reset with the rate state");
    for (int lv = 0; lv < 2; lv++) {
        const float noise = lv ? 3.0f : 2.0f;
        int false_trips = 0;
        for (uint32_t seed = 1; seed <= 20; seed++) false_trips += g3n_run(0.0f, noise, seed, 720, NULL) >= 0; /* 2 h of held-off windows */
        TEST_CHECK(false_trips == 0, lv ? "flat true temperature, 3.0 C peak-to-peak uniform noise, 2 h, 20 seeds: no trip" : "flat true temperature, 2.0 C peak-to-peak uniform noise, 2 h, 20 seeds: no trip");
    }
    /* a real rise of 1.5 C/min while held off: the slope over the span is the rise plus at most N/3 of noise; noise-free the third close is tick 48 (0-based 47). */
    int latest[2] = {0, 0};
    for (int lv = 0; lv < 2; lv++) {
        const float noise = lv ? 2.0f : 0.3f;
        int worst = -1, missed = 0;
        for (uint32_t seed = 1; seed <= 20; seed++) {
            const int at = g3n_run(1.5f, noise, seed, 400, NULL);
            if (at < 0) missed++; else if (at > worst) worst = at;
        }
        latest[lv] = worst;
        TEST_CHECK(missed == 0, lv ? "1.5 C/min real rise with 2.0 C noise: every one of 20 seeds trips" : "1.5 C/min real rise with 0.3 C noise: every one of 20 seeds trips");
    }
    printf("  g3noise latest trip tick (0-based): 0.3 C noise %d, 2.0 C noise %d\n", latest[0], latest[1]);
    TEST_CHECK(latest[0] >= 0 && latest[0] <= 54, "1.5 C/min with 0.3 C noise trips by tick 54 (noise-free 47: at most 70 s later)");
    TEST_CHECK(latest[1] >= 0 && latest[1] <= 66, "1.5 C/min with 2.0 C noise trips by tick 66 (at most 190 s later than noise-free)");
    /* the threshold itself (1.0 C/min) pinned from both sides, noise-free: 1.2 C/min over the span trips, 0.9 C/min never does */
    TEST_CHECK(g3n_run(1.2f, 0.0f, 1, 400, NULL) >= 0, "a noise-free 1.2 C/min rise while held off trips the rate path (threshold 1.0 C/min)");
    TEST_CHECK(g3n_run(0.9f, 0.0f, 1, 720, NULL) < 0, "a noise-free 0.9 C/min rise while held off does not trip the rate path");
    /* the reset pairing: every site that drops the rate state drops the span history */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .runaway_margin_c = 5000.0f};
        for (int site = 0; site < 4; site++) { /* 0 heat on, 1 on/off zone, 2 invalid sample, 3 thermal_guard_reset */
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.no_setpoint = true;
            in.measurement_c = 100.0f;
            bool tripped = false;
            for (int i = 0; i < 44 && !tripped; i++) { in.measurement_c += 0.1f; tripped = thermal_guard_tick(&s, &cfg, &in); } /* 0.6 C/min: history builds, no verdict */
            char msg[160];
            snprintf(msg, sizeof msg, "reset pairing site %d: two earlier windows held before the event", site);
            TEST_CHECK(!tripped && s.runaway_span_n == 2, msg);
            if (site == 0) in.commanded_duty = 1.0f;
            if (site == 1) in.on_off_zone = true;
            if (site == 2) in.sensor_ok = false;
            if (site == 3) thermal_guard_reset(&s); else (void)thermal_guard_tick(&s, &cfg, &in);
            snprintf(msg, sizeof msg, "reset pairing site %d: the span history and its decay memory are gone", site);
            TEST_CHECK(s.runaway_span_n == 0 && !s.runaway_span_prev_valid && s.runaway_span_dur_s[0] == 0.0f && s.runaway_span_dur_s[1] == 0.0f, msg);
        }
    }
    /* an invalid sample inside the span restarts it: a real 1.5 C/min weld, one invalid sample inside the span, trips a span-restart later than the undisturbed run */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .runaway_margin_c = 5000.0f};
        int trip_at[2] = {-1, -1};
        for (int bad = 0; bad < 2; bad++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.no_setpoint = true;
            for (int i = 0; i < 300 && trip_at[bad] < 0; i++) {
                in.measurement_c = 120.0f + 0.25f * (float)i;
                in.sensor_ok = !(bad && i == 40);
                if (thermal_guard_tick(&s, &cfg, &in)) trip_at[bad] = i;
            }
        }
        printf("  g3noise invalid sample: trip tick undisturbed %d, with one invalid sample at 40: %d\n", trip_at[0], trip_at[1]);
        TEST_CHECK(trip_at[0] >= 0 && trip_at[1] > trip_at[0] + 10, "one invalid sample at tick 40 (inside the span) restarts it: the weld verdict comes at least ten ticks later than undisturbed");
        TEST_CHECK(trip_at[1] >= 0 && trip_at[1] <= 40 + 1 + 18 + 2, "...and is still reached (no more than the restart plus three windows after the drop)");
    }
}

/* tcdrop LOW 4: guard 3's heat-off window takes no baseline on a held tick. A held value can sit above the true reading (the last trusted value): a baseline taken
 * on it would hide a real rise. The kiln heats at 1 C/s from 100 C with the heat off (a weld); the first tick's reading is held at a stale 140 C. */
static void test_tcdrop_low4_margin_baseline_not_taken_on_held_tick(void)
{
    TEST_SECTION("tcdrop LOW 4: no heat-off baseline on a held tick -- the welded rise is still caught by the margin at about 20 C above the live start");
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                               .off_settle_s = 30.0f, .runaway_rate_c_per_min = 5000.0f, .runaway_margin_c = 20.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 1000.0f;
    in.commanded_duty = 0.0f;
    int trip_at = -1;
    for (int i = 0; i < 120 && trip_at < 0; i++) {
        in.reading_held = (i == 0);
        in.measurement_c = in.reading_held ? 140.0f : 100.0f + (float)i;
        if (thermal_guard_tick(&s, &cfg, &in)) trip_at = i;
    }
    TEST_CHECK(trip_at >= 0 && trip_at <= 45, "the margin trips about 20 C above the first LIVE reading (a baseline of the stale 140 C would hide the first 40 C of the rise)");
}

/* G12 phase 2: guards 1 and 2 judge only while THIS tick's commanded duty is at least 0.85 of the zone's own rail (duty_rail). */
static bool g12_g1_dead_trips(float duty, float rail, int *tick_out)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f,
                               .progress_duty_min = 0.1f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.commanded_duty = duty;
    in.duty_rail = rail;
    in.setpoint_c = 500.0f;
    in.measurement_c = 100.0f; /* dead element: never rises */
    for (int i = 1; i <= 20; i++) {
        if (thermal_guard_tick(&s, &cfg, &in)) { if (tick_out) *tick_out = i; return s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED; }
    }
    return false;
}

static int g12_g2_run(float duty1, float duty2, int *armed_tick)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 600.0f;
    in.measurement_c = 599.5f;
    *armed_tick = -1;
    for (int i = 1; i <= 40; i++) {
        if (i > 1) in.measurement_c -= 0.06f;
        in.commanded_duty = (i <= 13) ? duty1 : duty2; /* ticks 1..13 = first window (it closes and arms on tick 13), 14.. = the armed second window */
        bool t = thermal_guard_tick(&s, &cfg, &in);
        if (s.g2_armed && *armed_tick < 0) *armed_tick = i;
        if (t) return (s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION) ? i : -2;
    }
    return -1;
}

/* WT-COOL-G12: guards 1 and 2 judge the reading against the setpoint's own fall. dt 10 s. */
static thermal_guard_input_t cool_in(float sp, float meas)
{
    thermal_guard_input_t in = base_input();
    in.setpoint_c = sp;
    in.measurement_c = meas;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    in.sp_cooling = true; /* the executor's flag: the current schedule segment is a falling one */
    return in;
}

/* G1 (zone 25 C below the setpoint, 300 s window = ticks 1..31): the setpoint falls sp_step per tick, the reading moves m_step per tick.
 * Returns the trip tick (1-based) or -1; reason in *why. nticks ticks. */
static int cool_g1_run_ex(float sp_step, float m_step, int nticks, bool nosp, bool cooling, thermal_guard_trip_t *why)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
    thermal_guard_reset(&s);
    float sp = 1285.0f, m = 1260.0f;
    for (int i = 1; i <= nticks; i++) {
        if (i > 1) { sp -= sp_step; m += m_step; }
        thermal_guard_input_t in = cool_in(sp, m);
        in.no_setpoint = nosp;
        in.sp_cooling = cooling;
        if (thermal_guard_tick(&s, &cfg, &in)) { if (why) *why = s.reason; return i; }
    }
    return -1;
}
static int cool_g1_run(float sp_step, float m_step, int nticks, thermal_guard_trip_t *why)
{
    return cool_g1_run_ex(sp_step, m_step, nticks, false, true, why);
}

/* a window of 900 s at dt_s: the setpoint falls 1 C/min only during the last fall_s seconds (or between fall_from_s and fall_to_s), the reading rises 2.0 C over the window */
static int cool_win_run_dt(float dt_s, float fall_from_s, float fall_to_s, bool nosp, bool cooling)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .climb_window_floor_s = 900.0f};
    thermal_guard_reset(&s);
    float sp = 1285.0f, m = 1260.0f;
    const int n = (int)(900.0f / dt_s) + 1;
    for (int i = 1; i <= n; i++) {
        const float t = (float)(i - 1) * dt_s;
        if (i > 1) { m += 2.0f * dt_s / 900.0f; if (t >= fall_from_s && t <= fall_to_s) sp -= dt_s / 60.0f; }
        thermal_guard_input_t in = cool_in(sp, m);
        in.dt_s = dt_s;
        in.no_setpoint = nosp;
        in.sp_cooling = cooling;
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}
static int cool_win_run(int fall_from, int fall_to, bool nosp)
{
    return cool_win_run_dt(10.0f, (float)(fall_from - 1) * 10.0f, (float)(fall_to - 1) * 10.0f, nosp, true);
}

static void test_cool_setpoint_drop(void)
{
    thermal_guard_trip_t why = THERMAL_GUARD_TRIP_NONE;
    /* guard 1: a weak zone that holds/rises 0.06 C/min while the setpoint falls 1.2 C/min is not a dead element ... */
    TEST_CHECK(cool_g1_run(0.2f, 0.01f, 31, &why) < 0, "cool G1: reading rises slowly while the setpoint falls 1.2 C/min: no trip");
    TEST_CHECK(cool_g1_run(0.2f, 0.0f, 31, &why) < 0, "cool G1: reading flat while the setpoint falls: no trip");
    /* ... the same rise with a CONSTANT setpoint is the old trip (base behaviour unchanged) */
    TEST_CHECK(cool_g1_run(0.0f, 0.01f, 31, &why) == 31 && why == THERMAL_GUARD_TRIP_HEATING_FAILED, "cool G1 control: same rise, constant setpoint: HEATING_FAILED at tick 31");
    /* falling 8 C in 30 ticks (setpoint fell 6 C, allowance 5 + 6 = 11 C): no trip; falling 13 C: trips at the same tick as base */
    TEST_CHECK(cool_g1_run(0.2f, -0.2667f, 31, &why) < 0, "cool G1: reading falls less than setpoint drop + 1 C/min: no trip");
    TEST_CHECK(cool_g1_run(0.2f, -0.4333f, 31, &why) == 31 && why == THERMAL_GUARD_TRIP_HEATING_FAILED, "cool G1: reading falls more than setpoint drop + 1 C/min (dead element in a cool): trips at tick 31, same as base");
    TEST_CHECK(cool_g1_run(0.0f, -0.4333f, 31, &why) == 31, "cool G1 control: dead element, constant setpoint: tick 31 as base");
    /* the bar moves smoothly with the drop (no jump at the first 0.01 C) and only for a FALLING setpoint */
    TEST_CHECK(cool_g1_run(-0.2f, 0.01f, 31, &why) == 31, "cool G1: a RISING setpoint never relaxes the bar (same rise trips at tick 31)");
    TEST_CHECK(cool_g1_run(0.001f, 0.0f, 31, &why) == 31, "cool G1: a setpoint creeping down 0.006 C/min does not excuse a flat reading at the rail (no jump)");
    TEST_CHECK(cool_g1_run(0.2f, -0.3167f, 31, &why) < 0, "cool G1: reading falls 9.5 C against a 6 C setpoint drop: inside wrong_dir_rate x minutes + drop (11 C), no trip");
    TEST_CHECK(cool_g1_run(0.2f, -0.3833f, 31, &why) == 31, "cool G1: reading falls 11.5 C against a 6 C setpoint drop: trips at tick 31");
    /* a zone whose setpoint is a placeholder (no_setpoint: autotune) or that is not in a falling schedule segment (sp_cooling false: the weak-zone back-off
     * sets a lead's setpoint from the laggard's reading, a live edit) gets no relaxation */
    TEST_CHECK(cool_g1_run_ex(0.2f, 0.01f, 31, false, false, &why) == 31, "cool G1: sp_cooling false (not a falling segment): no relaxation, trips at tick 31");
    TEST_CHECK(cool_g1_run_ex(0.2f, 0.01f, 31, true, true, &why) == 31, "cool G1: no_setpoint zone: no relaxation, the old bar trips at tick 31");
    TEST_CHECK(cool_g1_run_ex(0.05f, -0.05f, 31, true, true, &why) == 31, "cool G1: STEP autotune dead element (setpoint follows the falling reading): trips at tick 31");
    /* a 15-minute window (91 ticks): the setpoint falls 1 C/min only between ticks fall_from and fall_to, the reading rises 2.0 C over the window */
    TEST_CHECK(cool_win_run(80, 91, false) < 0, "cool G1: C10COOL60 shape (the last 2 min of a 15 min window at 1 C/min, reading rose 2.0 C): no trip (the setpoint's current fall relaxes the window)");
    TEST_CHECK(cool_win_run(80, 91, true) == 91, "cool G1: the same window with no_setpoint trips at tick 91");
    /* the same window at 1 Hz (dt-independent: the rate is a 60 s block rate over the real elapsed time) and the flags */
    TEST_CHECK(cool_win_run_dt(1.0f, 780.0f, 900.0f, false, true) < 0, "cool G1: C10COOL60 shape at 1 Hz: no trip");
    TEST_CHECK(cool_win_run_dt(1.0f, 780.0f, 900.0f, false, false) == 901, "cool G1: C10COOL60 shape at 1 Hz with sp_cooling false: trips at tick 901");
    TEST_CHECK(cool_win_run_dt(1.0f, 780.0f, 900.0f, true, true) == 901, "cool G1: C10COOL60 shape at 1 Hz with no_setpoint: trips at tick 901");
    /* a 1 Hz setpoint creeping down 0.006 C/min against a flat reading at the rail trips at the old time (a dt-wrong block rate would excuse it) */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        float sp = 1285.0f;
        int trip = -1;
        for (int i = 1; i <= 301 && trip < 0; i++) {
            if (i > 1) sp -= 0.0001f;
            thermal_guard_input_t in = cool_in(sp, 1260.0f);
            in.dt_s = 1.0f;
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        TEST_CHECK(trip == 301, "cool G1: 1 Hz setpoint creeping down 0.006 C/min, flat reading: trips at tick 301 (old time)");
    }
    /* a 1 Hz laggard-following setpoint with 0.1 C tick noise (and a creep so the window sees a drop): the 60 s block rate stays small, trips at the old time
     * inside a falling-flagged window too; a per-tick rate would read 6 C/min on a falling tick and excuse it */
    for (int cooling = 0; cooling < 2; cooling++) {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        int trip = -1;
        for (int i = 1; i <= 301 && trip < 0; i++) {
            float sp = 1270.0f - 0.0001f * (float)i + ((i % 2) ? -0.05f : 0.05f);
            thermal_guard_input_t in = cool_in(sp, 1260.0f);
            in.dt_s = 1.0f;
            in.sp_cooling = cooling != 0;
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        TEST_CHECK(trip == 301, "cool G1: 1 Hz noisy laggard-following setpoint (0.1 C tick noise) does not relax the bar: trips at tick 301");
    }
    TEST_CHECK(cool_win_run(2, 13, false) == 91, "cool G1: a 2 C setpoint drop early in the window that has stopped falling relaxes only by drop/allow (trips at tick 91)");
    /* window slide re-sets the start setpoint: window 1 (ticks 1..31) has the setpoint fall 12 C and no rise (no trip); window 2 has a
     * constant setpoint and no rise and must trip at tick 61 (a stale start setpoint of window 1 would excuse it) */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        float sp = 1285.0f;
        int trip = -1;
        for (int i = 1; i <= 61 && trip < 0; i++) {
            if (i > 1 && i <= 31) sp -= 0.4f;
            thermal_guard_input_t in = cool_in(sp, 1260.0f);
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        TEST_CHECK(trip == 61, "cool G1 slide: the second window re-sets the start setpoint (constant setpoint, flat reading trips at tick 61)");
    }
    /* guard 2 (inside the band, 120 s windows: first closes at tick 13, armed second window closes at tick 25). The reading starts 0.3 C
     * below the setpoint. m_step1/m_step2 are the reading step per tick in window 1 / 2, sp_step the setpoint step. */
    for (int k = 0; k < 6; k++) {
        const float sp_step[] = {0.2f, 0.0f, 0.2f, 0.2f, 0.2f, 0.0f};
        const float m1[]      = {0.2f, 0.2f, 0.4f, 0.4f, 0.2f, 0.2f};
        const float m2[]      = {0.2f, 0.2f, 0.4f, 0.2f, 0.4f, 0.2f};
        /* k0: reading and setpoint fall together (1.2 C/min): no arm, no trip.  k1: constant setpoint, same fall: arms at 13, trips at 25.
         * k2: reading falls 2.4 C/min vs setpoint 1.2 (relative 1.2 > 1.0): arms, trips at 25.  k3: window 1 relative 1.2 arms, window 2
         * together with the setpoint: armed but no trip.  k4: window 1 together (no arm until the next window closes at 25, trip 37).  k5: control as k1. */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        float sp = 600.0f, m = 599.7f;
        int armed = -1, trip = -1;
        for (int i = 1; i <= 40 && trip < 0; i++) {
            if (i > 1) { sp -= sp_step[k]; m -= (i <= 13) ? m1[k] : m2[k]; }
            thermal_guard_input_t in = cool_in(sp, m);
            bool t = thermal_guard_tick(&s, &cfg, &in);
            if (s.g2_armed && armed < 0) armed = i;
            if (t) trip = i;
        }
        const int want_armed[] = {-1, 13, 13, 13, 25, 13};
        const int want_trip[]  = {-1, 25, 25, -1, 37, 25};
        TEST_CHECK(armed == want_armed[k], "cool G2 window 1: arms only when the reading falls faster than the setpoint's own fall + 1 C/min");
        TEST_CHECK(trip == want_trip[k], "cool G2 window 2: trips only when the reading falls faster than the setpoint's own fall + 1 C/min (tick 25 as base)");
    }
    /* guard 2 follows the same two gates, at both sites: a reading falling with the setpoint (1.2 C/min) is excused only with sp_cooling and without no_setpoint */
    for (int v = 0; v < 2; v++) {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        float sp = 600.0f, m = 599.7f;
        int armed = -1, trip = -1;
        for (int i = 1; i <= 40 && trip < 0; i++) {
            if (i > 1) { sp -= 0.2f; m -= 0.2f; }
            thermal_guard_input_t in = cool_in(sp, m);
            if (v == 0) in.no_setpoint = true; else in.sp_cooling = false;
            bool t = thermal_guard_tick(&s, &cfg, &in);
            if (s.g2_armed && armed < 0) armed = i;
            if (t) trip = i;
        }
        TEST_CHECK(armed == 13 && trip == 25, "cool G2: no_setpoint or sp_cooling false: the setpoint's fall excuses nothing (arms at 13, trips at 25 as base)");
    }
    /* in-band dead element in a cool (setpoint 1.2 C/min, reading 2.0 C/min: relative 0.8 C/min, under the 1.0 bar): guards 1/2 do not see it,
     * guard 4 (drift) does, much later than the 4.2 min guard 2 needed before WT-COOL-G12 (pinned at its new time) */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        float sp = 600.0f, m = 599.7f;
        int trip = -1;
        for (int i = 1; i <= 600 && trip < 0; i++) {
            if (i > 1) { sp -= 0.2f; m -= 0.3333f; }
            thermal_guard_input_t in = cool_in(sp, m);
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        TEST_CHECK(trip == COOL_INBAND_TICK && s.reason == THERMAL_GUARD_TRIP_DRIFT, "cool G2 residual: in-band dead element falling 0.8 C/min faster than the setpoint is caught by guard 4 at the pinned tick");
    }
}


static void test_g12_at_rail(void)
{
    TEST_SECTION("G12 phase 2: guards 1/2 judge only at 0.85 of the zone's own rail, this tick");
    int t = -1;
    TEST_CHECK(!g12_g1_dead_trips(0.20f, 0.0f, &t), "g1: duty 0.2 with the rail unset (1.0) is not judged (needs 0.85)");
    TEST_CHECK(g12_g1_dead_trips(0.20f, 0.20f, &t), "g1: a zone capped at 0.2 that sits at its rail and does not rise is still caught");
    TEST_CHECK(!g12_g1_dead_trips(0.84f, 1.0f, &t) && g12_g1_dead_trips(0.85f, 1.0f, &t), "g1: the boundary is 0.85 of the rail (0.84 no, 0.85 yes)");
    TEST_CHECK(g12_g1_dead_trips(0.50f, 0.50f, &t), "g1: configured cap 0.5, duty at the cap: caught (a cap below 0.85 is judged at its own rail)");
    TEST_CHECK(g12_g1_dead_trips(0.43f, 0.50f, &t) && !g12_g1_dead_trips(0.42f, 0.50f, &t), "g1: cap 0.5: 0.425 of duty is the boundary");
    TEST_CHECK(!g12_g1_dead_trips(0.60f, 0.70f, &t) == (0.60f < 0.85f * 0.70f), "g1: cap 0.7, duty 0.6 is 0.857 of the rail: judged");
    TEST_CHECK(g12_g1_dead_trips(1.0f, NAN, &t) && g12_g1_dead_trips(1.0f, -1.0f, &t) && g12_g1_dead_trips(1.0f, 2.0f, &t), "g1: an unset, NaN, negative or above-1 rail reads as 1.0");
    TEST_CHECK(!g12_g1_dead_trips(NAN, 1.0f, &t), "g1: NaN duty is not at the rail");
    int armed = -1;
    TEST_CHECK(g12_g2_run(1.0f, 1.0f, &armed) == 25 && armed == 13, "g2 baseline: arms at tick 13, trips at tick 25 at the rail");
    TEST_CHECK(g12_g2_run(0.80f, 0.80f, &armed) == -1 && armed == -1, "g2: duty 0.8 never arms and never trips");
    TEST_CHECK(g12_g2_run(1.0f, 0.80f, &armed) == -1 && armed == 13, "g2: armed at the rail, but the second window needs it too: duty 0.8 then does not trip");
    TEST_CHECK(g12_g2_run(0.80f, 1.0f, &armed) != 13 && armed == 25, "g2: below the rail in the first window it does not arm at tick 13 (the next window, at the rail, arms at tick 25)");
    /* the CT must never relieve or delay guard 1: a frozen thermocouple (duty 1.0, reading flat) trips at the same tick with and without current evidence */
    for (int ct = 0; ct < 2; ct++) {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 300.0f;
        in.commanded_duty = 1.0f;
        if (ct) { in.ct_evidence = true; in.ct_veto = true; in.ct_current_a = 14.0f; in.ct_weld_threshold_a = 3.0f; }
        int trip = -1;
        for (int i = 1; i <= 120 && trip < 0; i++) {
            in.measurement_c = 300.0f + ((i % 2) ? 0.15f : -0.15f); /* frozen with small noise */
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
        }
        static int trip_no_ct = -2;
        if (!ct) trip_no_ct = trip;
        TEST_CHECK(trip > 0 && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, ct ? "frozen TC with CT current present: guard 1 still trips" : "frozen TC, no CT: guard 1 trips");
        if (ct) TEST_CHECK(trip == trip_no_ct, "current flowing never excuses a thermocouple that does not move: same trip tick with and without CT");
    }
}

/* M2: a guard 1 window is judged only if EVERY tick of it was at or above 0.85 of that tick's rail. Returns the tick guard 1 tripped (-1 none) for a dead
 * element whose duty is `low` on ticks 1..(lowticks) and 1.0 afterwards (rail 1.0). */
static int g12_m2_run(float low, int lowticks, int nticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.duty_rail = 1.0f;
    in.setpoint_c = 500.0f;
    in.measurement_c = 100.0f;
    for (int i = 1; i <= nticks; i++) {
        in.commanded_duty = (i <= lowticks) ? low : 1.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED ? i : -2;
    }
    return -1;
}

static void test_g12_phase2(void)
{
    /* M2 (measured, docs/sim/GUARD12_STUDY.md) judged a window only if EVERY tick was at the rail and delayed every real fault row by whole windows; the closing-tick gate (g12 phase 2) then
     * judged windows that were mostly below the rail and tripped a healthy autotune hold twice at 4.7 h (bias 1.0 owner rows). The shipped gate is the time-weighted AVERAGE duty fraction of
     * the guard's own window against 0.85. */
    int base = g12_m2_run(1.0f, 0, 100);
    TEST_CHECK(base > 0, "a dead element at the rail trips guard 1");
    TEST_CHECK(g12_m2_run(0.5f, base - 1, base) == -1 && g12_m2_run(0.5f, base - 1, 3 * base) > base, "a window spent at 0.5 that closes on one tick at the rail is NOT judged (window average 0.5); the next window at the rail is");
    TEST_CHECK(g12_m2_run(0.5f, base, base) == -1, "a window wholly at 0.5 (rail 1.0) is not judged");
    /* settle at the test temperature: moderate duty, slow rise, outside the band: no guard 1; the same zone with a dead element at the rail trips */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .progress_duty_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.duty_rail = 1.0f; /* executor producer: the rail is the controller's own upper limit */
        in.setpoint_c = 910.0f;
        bool tripped = false;
        for (int i = 1; i <= 360 && !tripped; i++) { /* 1 h at 10 s: reading rises 0.16 C/min at duty 0.5 */
            in.measurement_c = 880.0f + 0.16f / 6.0f * (float)i;
            in.commanded_duty = 0.5f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "settle at moderate duty rising slower than the required rate: no guard 1");
        thermal_guard_reset(&s);
        int t = -1;
        for (int i = 1; i <= 360 && t < 0; i++) {
            in.measurement_c = 880.0f + 0.16f / 6.0f * (float)i;
            in.commanded_duty = 1.0f;
            if (thermal_guard_tick(&s, &cfg, &in)) t = i;
        }
        TEST_CHECK(t > 0 && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "the same zone with a dead element at the rail: guard 1 as before");
    }
}

/* g12 window average: guard 1 window of 30 ticks (dt 1 s, progress_window_s 30): the first window is ticks 1..31 (tick 1 starts it); `n_hi` of its 30 accumulated ticks are at 1.0 and the rest at 0.5 (the 0.5 ticks come first, so a low-average window CLOSES on a rail tick), every later tick is at 1.0.
 * Returns the tick guard 1 tripped (-1 none within 130 ticks). */
static int g12_avg_g1_run(int n_hi, float rail)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.duty_rail = rail;
    in.setpoint_c = 500.0f;
    in.measurement_c = 100.0f; /* dead element */
    for (int i = 1; i <= 130; i++) {
        in.commanded_duty = (i > 31 || i == 1 || (i - 2) >= 30 - n_hi) ? 1.0f * rail : 0.5f * rail;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED ? i : -2;
    }
    return -1;
}

/* guard 2 (dt 10 s, 120 s windows): first window = ticks 2..13 (12 ticks), armed second window = ticks 14..25 (12 ticks); `n1` / `n2` of the 12 are at 1.0, the rest at 0.5; the 0.5 ticks come first, so a low-average window closes on a rail tick */
static int g12_avg_g2_run(int n1, int n2, int *armed_tick)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 600.0f;
    in.measurement_c = 599.5f;
    *armed_tick = -1;
    for (int i = 1; i <= 25; i++) {
        if (i > 1) in.measurement_c -= 0.06f;
        if (i <= 13) in.commanded_duty = (i == 1 || (i - 2) >= 12 - n1) ? 1.0f : 0.5f;
        else in.commanded_duty = ((i - 14) >= 12 - n2) ? 1.0f : 0.5f;
        bool t = thermal_guard_tick(&s, &cfg, &in);
        if (s.g2_armed && *armed_tick < 0) *armed_tick = i;
        if (t) return (s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION) ? i : -2;
    }
    return -1;
}

/* G1QUICK-M4: the below-rail PROBE. The guard never trips from this rule; it requests a probe (state.g1_probe) and the executor then commands the zone at its rail (here: duty_probe from the tick after the request).
 * Guard 1 window 600 s (dt 10 s, the tracker's window completes on tick 61), sanity rate `rate` C/min (the full required climb is rate x 10 min). duty / hold rail-normalised (rail 1.0); sp / meas0 the setpoint and the first
 * RAW reading; `slope` the reading's rise per tick before a probe (0 = a blind thermocouple), `slope_probe` after; `sp_fall` the setpoint's fall per tick; `step_c` a step of the reading from tick 30 on; `cal_off` the calibration offset
 * (calibrated minus raw) the guard is told. */
typedef struct {
    float duty, hold, sp, meas0, slope, sp_fall, rate, step_c, cal_off, duty_probe, slope_probe;
    int ticks, probe_hold_ticks; /* probe_hold_ticks > 0: set hold to 0 (model gone) that many ticks after the request */
} m4_case_t;
typedef struct { int probe_tick, probe_end_tick, trip_tick; thermal_guard_trip_t trip_reason; bool probe_on_end; } m4_res_t;

static m4_res_t m4_play(m4_case_t c)
{
    m4_res_t r = {-1, -1, -1, THERMAL_GUARD_TRIP_NONE, false};
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = c.rate, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 10.0f;
    in.model_hold_duty = c.hold;
    in.cal_offset_c = c.cal_off;
    float m = c.meas0;
    bool was = false;
    const int n = c.ticks > 0 ? c.ticks : 100;
    for (int i = 1; i <= n; i++) {
        const bool probing = s.g1_probe;
        in.commanded_duty = (probing && c.duty_probe > 0.0f) ? c.duty_probe : c.duty;
        m += (probing && c.slope_probe > 0.0f) ? c.slope_probe : c.slope;
        in.setpoint_c = c.sp - c.sp_fall * (float)i;
        in.measurement_c = m + (i >= 30 ? c.step_c : 0.0f) + ((i & 1) ? 0.3f : -0.3f); /* a +-0.3 C wiggle: an exactly flat reading is a different guard (frozen reading) */
        if (r.probe_tick > 0 && c.probe_hold_ticks > 0 && i >= r.probe_tick + c.probe_hold_ticks) in.model_hold_duty = 0.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) { r.trip_tick = i; r.trip_reason = s.reason; break; }
        if (s.g1_probe && !was) r.probe_tick = r.probe_tick < 0 ? i : r.probe_tick;
        if (!s.g1_probe && was && r.probe_end_tick < 0) r.probe_end_tick = i;
        was = s.g1_probe;
    }
    r.probe_on_end = s.g1_probe;
    return r;
}
/* the plain case: the duty is unchanged by the probe (no executor), so guard 1's own window never opens below 0.5. Returns the probe tick, -1 none, -2 a trip. */
static int m4_run(float duty, float hold, float sp, float meas0, float slope, float sp_fall, float rate, float step_c)
{
    m4_case_t c = {.duty = duty, .hold = hold, .sp = sp, .meas0 = meas0, .slope = slope, .sp_fall = sp_fall, .rate = rate, .step_c = step_c};
    const m4_res_t r = m4_play(c);
    return r.trip_tick >= 0 ? -2 : r.probe_tick;
}

static void test_g1_below_rail_rule(void)
{
    TEST_SECTION("G1QUICK-M4: guard 1 below-rail probe (model hold duty, control error >= 15 C, scaled climb, floor 0.25, minimum climb 2 C): requests a probe, never trips");
    /* a blind thermocouple at duty 0.45 (under both the 0.5 opening duty and the 0.85 rail) with model hold 0.2: scaled climb (0.45-0.2)/(1-0.2) = 0.3125 of 10 C = 3.1 C */
    TEST_CHECK(m4_run(0.45f, 0.20f, 200.0f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == 61, "blind reading, duty 0.45 over hold 0.2: a probe is requested on the first window (tick 61), no trip");
    TEST_CHECK(m4_run(0.45f, 0.0f, 200.0f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == -1, "no model (hold 0): the rule is off, a blind reading at duty 0.45 asks for no probe");
    TEST_CHECK(m4_run(0.45f, NAN, 200.0f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == -1 && m4_run(0.45f, 1.5f, 200.0f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == -1 && m4_run(0.45f, -0.2f, 200.0f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == -1,
               "a NaN, above-1 or negative model hold duty is no model: rule off (every autotune path feeds 0)");
    TEST_CHECK(m4_run(0.45f, 0.40f, 200.0f, 100.0f, 0.0f, 0.0f, 5.0f, 0.0f) == -1, "duty 0.45 under 1.25 x hold 0.40 = 0.5: no probe even with a large required climb (a zone near its hold is not failing)");
    TEST_CHECK(m4_run(0.51f, 0.40f, 200.0f, 100.0f, 0.0f, 0.0f, 2.0f, 0.0f) == 61, "duty 0.51 over 1.25 x hold 0.40 (scaled climb 3.7 C of 20 C): probe requested");
    /* error condition E_min = 15 C over the whole window, on the CONTROL error */
    TEST_CHECK(m4_run(0.45f, 0.20f, 115.4f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == 61, "error 15.1 C or more for the whole window (reading wiggles 0.3 C): probe requested");
    TEST_CHECK(m4_run(0.45f, 0.20f, 115.0f, 100.0f, 0.0f, 0.0f, 1.0f, 0.0f) == -1, "error down to 14.7 C inside the window: no probe (below E_min)");
    TEST_CHECK(m4_run(0.45f, 0.20f, 150.0f, 100.0f, 0.0f, 1.0f, 1.0f, 0.0f) == -1, "the setpoint falls so the error drops under 15 C inside the window: no probe");
    /* the reading steps up 0.8 C at tick 30 (error 14.3 C from then on): the whole window must stay at least 15 C (a flat blind reading with the same setpoint and room to spare is probed) */
    TEST_CHECK(m4_run(0.70f, 0.30f, 115.4f, 100.0f, 0.0f, 0.0f, 10.0f, 0.8f) == -1 && m4_run(0.70f, 0.30f, 117.0f, 100.0f, 0.0f, 0.0f, 10.0f, 0.8f) == 61, "error under E_min from mid-window: no probe; the same step with room to spare: probe");
    /* required climb scaled by the share of demand above hold: 3.1 C here */
    TEST_CHECK(m4_run(0.45f, 0.20f, 200.0f, 100.0f, 0.040f, 0.0f, 1.0f, 0.0f) == 61 && m4_run(0.45f, 0.20f, 200.0f, 100.0f, 0.060f, 0.0f, 1.0f, 0.0f) == -1,
               "a climb under the scaled requirement (2.4 C of 3.1 C) asks for a probe, one that meets it (3.6 C) does not");
    /* the floor: hold 0.10 gives 1.25 x hold = 0.125, the threshold is the floor 0.25 */
    TEST_CHECK(m4_run(0.24f, 0.10f, 200.0f, 100.0f, 0.0f, 0.0f, 3.0f, 0.0f) == -1 && m4_run(0.26f, 0.10f, 200.0f, 100.0f, 0.0f, 0.0f, 3.0f, 0.0f) == 61, "threshold floor 0.25: duty 0.24 no probe, 0.26 probe");
    /* the minimum required climb 2.0 C: duty 0.45 hold 0.20 scales 10 x rate by 0.3125; rate 0.6 gives 1.875 C (no probe), rate 0.7 gives 2.19 C (probe) */
    TEST_CHECK(m4_run(0.45f, 0.20f, 200.0f, 100.0f, 0.0f, 0.0f, 0.6f, 0.0f) == -1 && m4_run(0.45f, 0.20f, 200.0f, 100.0f, 0.0f, 0.0f, 0.7f, 0.0f) == 61, "minimum required climb 2.0 C: a scaled requirement of 1.9 C no probe, 2.2 C probe");
    TEST_CHECK(m4_run(0.45f, 0.20f, 118.0f, 100.0f, 0.0f, 0.0f, 3.0f, 0.0f) == 61, "error 18 C, scaled requirement 9.4 C (bounded by the setpoint gap less the band): a blind reading still asks for a probe");
    /* the cap binds: the setpoint ramps with the reading (error stays 20 C, every tick at least 15 C), the reading climbs 21 C in the window. Duty 0.55 over hold 0.2 scales the 100 C requirement (rate 10) to 43.8 C,
     * the cap is the start gap 20 C less the 3 C band = 17 C: the reading cleared the capped bar, so no probe. Without the cap the same window would ask for one (21 C < 43.8 C). */
    TEST_CHECK(m4_run(0.55f, 0.20f, 120.0f, 100.0f, 0.35f, -0.35f, 10.0f, 0.0f) == -1 && m4_run(0.55f, 0.20f, 120.0f, 100.0f, 0.10f, -0.10f, 10.0f, 0.0f) == 61,
               "the climb cap: a window that climbs 21 C with the setpoint (needs 43.8 C scaled, capped at 17 C) asks for no probe, the same ramp climbing only 6 C does");
    /* review H1 (case E1): the model hold 0.45 is too low, the true hold is higher: duty 0.60, error 20 C, no climb. A probe, never a trip; at full power the zone climbs, so nothing trips and the probe ends once the error is under 15 C */
    {
        m4_case_t c = {.duty = 0.60f, .hold = 0.45f, .sp = 120.0f, .meas0 = 100.0f, .slope = 0.0f, .rate = 1.0f, .duty_probe = 1.0f, .slope_probe = 0.05f, .ticks = 260};
        m4_res_t r = m4_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick == -1 && r.probe_end_tick > 61, "H1 (model hold too low, duty 0.60 over 0.45, error 20 C, no climb): a probe at tick 61, no trip, the probe ends when the zone climbs inside 15 C");
        c.sp = 200.0f; c.slope_probe = 0.0417f; c.ticks = 400; /* 0.25 C/min at full power: the at-rail rule's relief (duty >= 0.6, >= 0.2 C/min) keeps it healthy */
        r = m4_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick == -1 && r.probe_end_tick == 61 + 120, "a probe on a zone that climbs 0.25 C/min at full power: no trip, the probe ends after two guard windows (M1 cap, tick 181) with the error still >= 15 C");
        c.slope_probe = 0.0f; /* the thermocouple is blind: the at-rail rule judges at full power and trips */
        r = m4_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick > 61 && r.trip_reason == THERMAL_GUARD_TRIP_HEATING_FAILED && !r.probe_on_end, "a blind reading under the probe: the unchanged at-rail rule trips guard 1 (heating failed) a window later, the trip clears the probe");
    }
    /* the probe start restarts guard 1's own window fresh: duty 0.60 keeps the dev window open (opening duty 0.5) from tick 1; the probe is requested on tick 61 and the window must be closed on that very tick */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 10.0f; in.setpoint_c = 120.0f; in.model_hold_duty = 0.45f; in.commanded_duty = 0.60f;
        int probe_tick = -1;
        bool window_was_open = false;
        for (int i = 1; i <= 61 && probe_tick < 0; i++) {
            in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f);
            if (i == 60) window_was_open = s.progress_window_active;
            if (thermal_guard_tick(&s, &cfg, &in)) break;
            if (s.g1_probe) probe_tick = i;
        }
        /* round 5: the probe gets its OWN window; guard 1's window keeps running with the evidence it had (anchor 100 C, 610 s elapsed here, it slides on its own schedule) */
        TEST_CHECK(window_was_open && probe_tick == 61 && s.progress_window_active && s.progress_window_elapsed_s == 0.0f && s.g1_pr_w_elapsed_s == 0.0f && s.g1_probe_new, "a probe request leaves guard 1's own window running (open on tick 60 and after the request; it slid on its own schedule) and gives the probe its own window, flagged once");
    }
    /* review H2 (case A): near the peak a slow kiln at duty 0.8 climbing 0.175 C/min (1.75 C in the window, hold 0.4: scaled need 3.3 C): a probe, not a trip */
    TEST_CHECK(m4_run(0.80f, 0.40f, 900.0f, 870.0f, 0.0292f, 0.0f, 0.5f, 0.0f) == 61, "H2 (slow kiln near the peak, duty 0.8, 0.175 C/min): a probe is requested, guard 1 does not trip");
    /* review M1: a +20 C calibration offset: the raw reading is 20 C under the setpoint while the calibrated reading the PID uses sits on it. The control error is 0: no probe. Without the offset the same raw numbers do */
    {
        m4_case_t c = {.duty = 0.45f, .hold = 0.20f, .sp = 100.0f, .meas0 = 80.0f, .rate = 1.0f, .cal_off = 20.0f};
        TEST_CHECK(m4_play(c).probe_tick == -1, "M1: +20 C calibration offset, zone at its setpoint (raw error 20 C, control error 0): no probe");
        c.cal_off = 0.0f;
        TEST_CHECK(m4_play(c).probe_tick == 61, "the same raw numbers with no offset (a 20 C control error): probe requested");
        c.cal_off = 5.0f; c.sp = 98.0f; /* calibrated reading 85 C, control error 13 C: under E_min (the raw error is 18 C) */
        TEST_CHECK(m4_play(c).probe_tick == -1, "a +5 C offset leaving a 13 C control error: no probe (the test is on the calibrated reading)");
    }
    /* review M2: duty 1.0 with one 10 s dip to 0.45 and a healthy 0.25 C/min climb: guard 1 behaves exactly as without the rule (no trip, no probe) */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 10.0f; in.setpoint_c = 400.0f; in.model_hold_duty = 0.2f;
        bool trip = false, probe = false;
        for (int i = 1; i <= 400; i++) {
            in.commanded_duty = (i == 100) ? 0.45f : 1.0f;
            in.measurement_c = 100.0f + 0.0417f * (float)i + ((i & 1) ? 0.3f : -0.3f);
            if (thermal_guard_tick(&s, &cfg, &in)) { trip = true; break; }
            if (s.g1_probe) probe = true;
        }
        TEST_CHECK(!trip && !probe, "M2: duty 1.0 with a single 10 s dip to 0.45, a healthy 0.25 C/min climb: no trip and no probe (the guard 1 window is the dev window)");
    }
    /* the probe ends: model gone, heat not commanded, schedule cooling, error under E_min, run state cleared */
    {
        m4_case_t c = {.duty = 0.45f, .hold = 0.20f, .sp = 200.0f, .meas0 = 100.0f, .rate = 1.0f, .duty_probe = 0.45f, .ticks = 100, .probe_hold_ticks = 5};
        m4_res_t r = m4_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.probe_end_tick == 66 && !r.probe_on_end, "the probe ends when the model input goes away (tick 66)");
    }
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
        thermal_guard_input_t in = base_input();
        in.dt_s = 10.0f; in.setpoint_c = 200.0f; in.model_hold_duty = 0.2f;
        int ends = 0;
        for (int variant = 0; variant < 5; variant++) {
            thermal_guard_reset(&s);
            for (int i = 1; i <= 61; i++) {
                in.commanded_duty = 0.45f;
                in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f);
                (void)thermal_guard_tick(&s, &cfg, &in);
            }
            if (!s.g1_probe) continue;
            if (variant == 0) { in.commanded_duty = 0.0f; (void)thermal_guard_tick(&s, &cfg, &in); }                                 /* heat blocked / segment not heating */
            else if (variant == 1) { in.commanded_duty = 1.0f; in.sp_cooling = true; (void)thermal_guard_tick(&s, &cfg, &in); in.sp_cooling = false; } /* the schedule cools */
            else if (variant == 2) { in.commanded_duty = 1.0f; in.measurement_c = 190.0f; (void)thermal_guard_tick(&s, &cfg, &in); }  /* the error falls under 15 C */
            else if (variant == 3) { thermal_guard_restart_windows(&s); }                                                          /* resume after a pause */
            else { thermal_guard_clear(&s); }                                                                                        /* a clear / stop */
            if (!s.g1_probe && !s.g1_probe_new && !s.bq_active) ends++;
            in.measurement_c = 100.0f;
        }
        TEST_CHECK(ends == 5, "the probe and its tracker end together on: heat not commanded, a cooling schedule, the error under 15 C, thermal_guard_restart_windows (resume), thermal_guard_clear");
        thermal_guard_reset(&s);
        for (int i = 1; i <= 61; i++) { in.commanded_duty = 0.45f; in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f); (void)thermal_guard_tick(&s, &cfg, &in); }
        const bool was_on = s.g1_probe;
        thermal_guard_probe_clear(&s);
        TEST_CHECK(was_on && !s.g1_probe && !s.g1_probe_new && !s.bq_active && s.bq_elapsed_s == 0.0f, "thermal_guard_probe_clear (the run-end and ride-through hook) drops the probe, its start flag and the tracker");
        thermal_guard_reset(&s);
        in.on_off_zone = true;
        for (int i = 1; i <= 80; i++) { in.commanded_duty = 0.45f; in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f); (void)thermal_guard_tick(&s, &cfg, &in); }
        in.on_off_zone = false;
        TEST_CHECK(!s.g1_probe, "an on/off zone never requests a probe");
    }
}

/* G1QUICK-M4 round 4 (coordinator 2026-12-25, "convert only for a zone already proven alive"): a guard 1 window that fails with its minimum duty under 0.95, on a zone at least 15 C behind its setpoint, that
 * may be probed, has a stored model, and carries an ALIVE proof (g1_proof_s > 0: a probe in this run ended with the error under 15 C after the reading rose the at-rail requirement and at least 5 C,
 * not more than 3600 s ago) requests a probe instead of tripping. Without the proof the dev trip stands. Plays 10 s ticks, window 600 s. */
typedef struct { float sp_gap, dip_duty, proof_s; bool probe_ok; bool probed_at_rail; float after_gap; float probe_climb; bool no_model; int dip_phase; } sr_case_t;
typedef struct { int probe_tick, trip_tick, starts; bool win_active_after_end; float proof_after_end; } sr_res_t;
static sr_res_t sr_play(sr_case_t c, int ticks)
{
    sr_res_t r = {-1, -1, 0, true, -1.0f};
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
    thermal_guard_reset(&s);
    s.g1_proof_s = c.proof_s;
    thermal_guard_input_t in = base_input();
    in.dt_s = 10.0f;
    in.g1_probe_ok = c.probe_ok;
    in.model_hold_duty = c.no_model ? 0.0f : 0.3f;
    bool was = false;
    float climbed = 0.0f;
    g1_probe_starts = 0;
    for (int i = 1; i <= ticks; i++) {
        const bool at_rail = s.g1_probe && c.probed_at_rail;
        in.g1_pid_duty = at_rail ? (((i % 20) == c.dip_phase ? c.dip_duty : 1.0f) > 0.001f ? ((i % 20) == c.dip_phase ? c.dip_duty : 1.0f) : 0.001f) : 0.0f; /* round 6: the executor hands guard 1's window the PID duty while it forces the rail */
        in.commanded_duty = (!at_rail && (i % 20) == c.dip_phase) ? c.dip_duty : 1.0f; /* mostly at the rail, one dip tick in twenty (dip_phase 1: the window-closing tick 61 is one; 5: the closing tick is at the rail): window average above 0.85, minimum under 0.95 */
        if (s.g1_probe) climbed += c.probe_climb; /* a zone that answers the full-power probe climbs */
        in.measurement_c = 100.0f + climbed + ((i & 1) ? 0.3f : -0.3f); /* flat unless a probe climbs it */
        in.setpoint_c = in.measurement_c + (c.after_gap > 0.0f && i > 150 ? c.after_gap : c.sp_gap);
        if (thermal_guard_tick(&s, &cfg, &in)) { r.trip_tick = i; break; }
        if (s.g1_probe && !was && r.probe_tick < 0) r.probe_tick = i;
        if (was && !s.g1_probe) { r.win_active_after_end = s.progress_window_active; r.proof_after_end = s.g1_proof_s; }
        was = s.g1_probe;
    }
    r.starts = g1_probe_starts;
    return r;
}
/* model-based tracker probe: duty 0.6 (above 1.25 x hold 0.3 = 0.375, under the at-rail fraction), flat reading, error 25 C; the probe climbs the zone by `climb` per 10 s tick toward a fixed setpoint
 * until the error falls under 15 C. Returns with the probe ended; the state keeps whatever proof the end earned. */
static bool sr_earn(thermal_guard_state_t *s, thermal_guard_input_t *in, const thermal_guard_cfg_t *cfg, float climb, float stop_reading)
{
    thermal_guard_reset(s);
    float reading = 100.0f;
    bool started = false;
    in->dt_s = 10.0f; in->g1_probe_ok = true; in->model_hold_duty = 0.3f; in->setpoint_c = 125.0f;
    for (int i = 1; i <= 400; i++) {
        in->commanded_duty = s->g1_probe ? 1.0f : 0.6f;
        if (s->g1_probe) { started = true; reading += climb; if (reading > stop_reading) reading = stop_reading; }
        in->measurement_c = reading + ((i & 1) ? 0.1f : -0.1f); /* noise: a perfectly flat reading is a frozen thermocouple */
        if (thermal_guard_tick(s, cfg, in)) return false;
        if (started && !s->g1_probe) return true;
    }
    return false;
}
static void test_g1_subrail_probe(void)
{
    TEST_SECTION("G1QUICK-M4 round 4: a sub-rail guard 1 failure with control error >= 15 C requests a full-power probe only for a zone with an ALIVE proof; otherwise it trips as on dev");
    sr_case_t c = {.sp_gap = 20.0f, .dip_duty = 0.6f, .proof_s = 1800.0f, .probe_ok = true, .probed_at_rail = true, .dip_phase = 1};
    sr_res_t r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick > 0 && r.probe_tick <= 62 && r.starts >= 1, "sub-rail failure (min duty 0.6, error 20 C) with an alive proof: a probe is requested at the first judged window, no trip on that tick");
    TEST_CHECK(r.trip_tick > r.probe_tick, "the probe's own at-rail window (flat reading at duty 1.0) trips guard 1 as on dev, one window after the probe");
    c.dip_phase = 5; /* the proven zone's PID is at the rail on the closing tick: still converted (a refusal tripped a healthy sag and probe cycle) */
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick > 0 && r.probe_tick <= 62, "a proven zone commanded at its rail on the closing tick is still converted into a probe");
    c.dip_phase = 1;
    c.proof_s = 0.0f;
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick < 0 && r.trip_tick > 0 && r.trip_tick <= 62, "the same failure without the proof trips at the first window as on dev, no probe");
    c.proof_s = 595.0f; /* expires 5 s... the window closes at 610 s: the proof is gone */
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick < 0 && r.trip_tick > 0 && r.trip_tick <= 62, "a proof that ran out before the window closed (595 s of 610 s) does not convert: trips as on dev");
    c.proof_s = 3600.0f;
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick > 0, "a proof 3600 s old (full hold) converts");
    c.proof_s = 1800.0f; c.sp_gap = 10.0f;
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick < 0 && r.trip_tick > 0 && r.trip_tick <= 62, "the same failure with error 10 C and a proof trips at the first window as on dev, no probe");
    c.sp_gap = 20.0f; c.probe_ok = false;
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick < 0 && r.trip_tick > 0 && r.trip_tick <= 62, "a zone that may not be probed (autotune producer, ride-through, heat blocked, not running) trips as on dev");
    c.probe_ok = true; c.dip_duty = 0.97f;
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick < 0 && r.trip_tick > 0 && r.trip_tick <= 62, "a window whose minimum duty is at the rail (0.97, over 0.95) is the dev rule: trips, no probe");
    c.dip_duty = 0.6f; c.no_model = true;
    r = sr_play(c, 200);
    TEST_CHECK(r.probe_tick < 0 && r.trip_tick > 0 && r.trip_tick <= 62, "no stored model: trips as on dev, no probe");
    /* the probe's end (error falls under 15 C) restarts guard 1's window and, after a rise of at least the requirement and 5 C, renews the proof */
    c.no_model = false; c.probed_at_rail = false; c.after_gap = 10.0f; c.probe_climb = 0.25f;
    r = sr_play(c, 400);
    TEST_CHECK(r.probe_tick > 0 && r.win_active_after_end, "round 6: the probe's end (error under 15 C) keeps guard 1's own window (it counted the PID duty all along)");
    TEST_CHECK(r.proof_after_end > 3000.0f, "a converted probe that ended alive renews the proof (full hold less the ticks since)");
    /* earning the proof: a model-based probe that ends alive; a probe with a 2 C rise earns none; a probe whose rise is under the at-rail requirement earns none */
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
    thermal_guard_input_t in = base_input();
    TEST_CHECK(sr_earn(&s, &in, &cfg, 0.5f, 1.0e9f) && s.g1_proof_s > 3000.0f, "a model-based probe that rises >= 10 C and ends with the error under 15 C earns the alive proof");
    TEST_CHECK(sr_earn(&s, &in, &cfg, 0.5f, 102.0f + 0.0f) == false || s.g1_proof_s == 0.0f, "a probe capped at a 2 C rise earns no proof");
    {
        thermal_guard_reset(&s);
        in.dt_s = 10.0f; in.g1_probe_ok = true; in.model_hold_duty = 0.3f; in.setpoint_c = 125.0f;
        float reading = 100.0f;
        bool started = false, ended = false;
        for (int i = 1; i <= 120 && !ended; i++) { /* the probe starts, climbs 2 C, then the error jumps under 15 C (a setpoint step down): ended with error < 15 but only 2 C of rise */
            in.commanded_duty = s.g1_probe ? 1.0f : 0.6f;
            if (s.g1_probe) { started = true; if (reading < 102.0f) reading += 0.5f; else in.setpoint_c = reading + 5.0f; }
            in.measurement_c = reading + ((i & 1) ? 0.1f : -0.1f);
            (void)thermal_guard_tick(&s, &cfg, &in);
            if (started && !s.g1_probe) ended = true;
        }
        TEST_CHECK(started && ended && s.g1_proof_s == 0.0f, "a probe that ended on the error with only a 2 C rise earns no proof");
    }
    {   /* a probe that ends for another reason (heat not commanded) earns no proof, even after a big rise */
        thermal_guard_reset(&s);
        in.dt_s = 10.0f; in.g1_probe_ok = true; in.model_hold_duty = 0.3f; in.setpoint_c = 150.0f;
        float reading = 100.0f;
        bool started = false, ended = false;
        for (int i = 1; i <= 200 && !ended; i++) {
            in.commanded_duty = s.g1_probe ? 1.0f : 0.6f;
            if (s.g1_probe) { started = true; reading += 0.5f; if (reading > 115.0f) in.commanded_duty = 0.0f; }
            in.measurement_c = reading + ((i & 1) ? 0.1f : -0.1f);
            (void)thermal_guard_tick(&s, &cfg, &in);
            if (started && !s.g1_probe) ended = true;
        }
        TEST_CHECK(started && ended && s.g1_proof_s == 0.0f, "a probe that ended with heat not commanded earns no proof");
    }
    /* paired state: every reset path of the probe state drops the proof too, except the ordinary probe end */
    for (int path = 0; path < 6; path++) {
        TEST_CHECK(sr_earn(&s, &in, &cfg, 0.5f, 1.0e9f) && s.g1_proof_s > 0.0f, "proof earned for the reset-path check");
        if (path == 0) thermal_guard_reset(&s);
        else if (path == 1) thermal_guard_restart_windows(&s);
        else if (path == 2) thermal_guard_clear(&s);
        else if (path == 3) { in.sp_cooling = true; in.commanded_duty = 0.6f; (void)thermal_guard_tick(&s, &cfg, &in); in.sp_cooling = false; }
        else if (path == 4) { in.sensor_ok = false; (void)thermal_guard_tick(&s, &cfg, &in); in.sensor_ok = true; }
        else { in.measurement_c = 1400.0f; (void)thermal_guard_tick(&s, &cfg, &in); } /* a trip */
        TEST_CHECK(s.g1_proof_s == 0.0f || path == 4, "reset, restart_windows (resume), clear, a cooling segment and a trip each drop the alive proof");
    }
    /* paired state: reset and clear drop the probe request and its flag */
    thermal_guard_reset(&s);
    in = base_input();
    in.dt_s = 10.0f; in.g1_probe_ok = true; in.model_hold_duty = 0.3f;
    for (int i = 1; i <= 70 && !s.g1_probe; i++) { in.commanded_duty = 0.6f; in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f); in.setpoint_c = in.measurement_c + 20.0f; (void)thermal_guard_tick(&s, &cfg, &in); }
    const bool on = s.g1_probe;
    thermal_guard_reset(&s);
    TEST_CHECK(on && !s.g1_probe && !s.g1_probe_new && !s.bq_active && s.bq_elapsed_s == 0.0f && !s.progress_window_active && s.g1_pr_elapsed_s == 0.0f, "thermal_guard_reset drops a probe, its start flag, the tracker and the window");
    for (int path = 0; path < 3; path++) {
        thermal_guard_reset(&s);
        for (int i = 1; i <= 70 && !s.g1_probe; i++) { in.commanded_duty = 0.6f; in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f); in.setpoint_c = in.measurement_c + 20.0f; (void)thermal_guard_tick(&s, &cfg, &in); }
        const bool was_on = s.g1_probe;
        if (path == 0) thermal_guard_probe_clear(&s); else if (path == 1) thermal_guard_restart_windows(&s); else thermal_guard_clear(&s);
        TEST_CHECK(was_on && !s.g1_probe && !s.g1_probe_new && !s.bq_active, "a run end, a resume and a clear each drop the probe, its flag and the tracker");
    }
    /* a repeated sag and probe cycle with a proof: the probe climbs the zone, the error falls under 15 C (probe ends alive, proof renewed, window restarts), the sag returns: a second probe, no trip */
    {
        thermal_guard_reset(&s);
        s.g1_proof_s = 3000.0f;
        g1_probe_starts = 0;
        float reading = 100.0f;
        bool tripped = false;
        in.g1_probe_ok = true;
        for (int i = 1; i <= 400 && !tripped; i++) {
            const bool probe = s.g1_probe;
            in.commanded_duty = probe ? 1.0f : 0.6f; /* the sag: the PID sits at 0.6, under the rail (round 6: a PID at the rail with a flat reading is guard 1's own failure, as on dev) */
            in.g1_pid_duty = probe ? 0.6f : 0.0f; /* the PID duty the executor hands over while it forces the rail */
            reading += (probe || ((i / 100) % 2 == 1)) ? 0.25f : 0.0f; /* the probe and the near-setpoint phase both climb (a healthy zone) */
            in.measurement_c = reading + ((i & 1) ? 0.1f : -0.1f);
            in.setpoint_c = ((i / 100) % 2 == 1) ? reading + 8.0f : reading + 20.0f; /* every other 100 ticks the zone is within 8 C of its setpoint */
            if (thermal_guard_tick(&s, &cfg, &in)) tripped = true;
        }
        in.g1_pid_duty = 0.0f;
        TEST_CHECK(!tripped && g1_probe_starts >= 2, "a repeated sag and probe cycle with a proof: at least two probes, guard 1 never trips");
    }
    /* probe_ok false: dev behaviour, no probe at all */
    {
        thermal_guard_reset(&s);
        s.g1_proof_s = 3000.0f;
        in.g1_probe_ok = false;
        bool tripped = false, probed = false;
        for (int i = 1; i <= 70 && !tripped; i++) { in.commanded_duty = (i % 20) == 5 ? 0.6f : 1.0f; in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f); in.setpoint_c = in.measurement_c + 20.0f; if (thermal_guard_tick(&s, &cfg, &in)) tripped = true; if (s.g1_probe) probed = true; }
        TEST_CHECK(tripped && !probed, "g1_probe_ok false: the sub-rail window trips as on dev, no probe");
    }
}

/* G1QUICK-M4 round 5 (fix round): the probe has its OWN window and never discards guard 1's; M1 a probe ends on g1_defer / finish_short and after two guard windows; M2 no probe while the zone may not be probed
 * (relay load cap, heat block: g1_probe_ok false) and none for a command already at the rail; the mutation pins for the proof and the request (lead compensation, rate x minutes, commanded duty). dt 10 s, window 600 s (60 ticks),
 * sanity rate 1 C/min, model hold 0.3: a duty of 0.6 is over 1.25 x hold and under the at-rail fraction; the scaled climb is (0.6 - 0.3) / 0.7 x 10 C = 4.3 C. */
typedef struct {
    float duty_pre, hold, sp, climb_pre, climb_probe, lead_pre_slope, lead_probe_slope, zero_duty_at_reading, probe_duty; /* probe_duty 0 = the full rail the executor commands */
    int hold_from, defer_from, fshort_from, ok_until, ticks, rail_tick; /* rail_tick > 0: the command is 1.0 on that one tick */
} r5_case_t;
typedef struct { int probe_tick, end_tick, trip_tick, win_elapsed_at_probe, win_active_at_probe; float proof_after_end, win_start_at_probe, win_start_before; thermal_guard_trip_t reason; } r5_res_t;
static r5_res_t r5_play(r5_case_t c)
{
    r5_res_t r = {-1, -1, -1, -1, -1, -1.0f, 0.0f, 0.0f, THERMAL_GUARD_TRIP_NONE};
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 10.0f; in.setpoint_c = c.sp; in.g1_probe_ok = true;
    float reading = 100.0f, lead = 0.0f;
    bool was = false;
    for (int i = 1; i <= c.ticks; i++) {
        const bool probing = s.g1_probe;
        in.model_hold_duty = (i >= c.hold_from) ? c.hold : 0.0f;
        in.commanded_duty = probing ? (c.probe_duty > 0.0f ? c.probe_duty : 1.0f) : c.duty_pre;
        reading += probing ? c.climb_probe : c.climb_pre;
        lead += probing ? c.lead_probe_slope : c.lead_pre_slope;
        if (c.rail_tick > 0 && i == c.rail_tick) in.commanded_duty = 1.0f;
        if (c.zero_duty_at_reading > 0.0f && reading >= c.zero_duty_at_reading) in.commanded_duty = 0.0f;
        in.g1_defer = c.defer_from > 0 && i >= c.defer_from;
        in.finish_short = c.fshort_from > 0 && i >= c.fshort_from;
        in.g1_probe_ok = !(c.ok_until > 0 && i > c.ok_until);
        in.lead_c = lead;
        in.measurement_c = reading + ((i & 1) ? 0.3f : -0.3f);
        if (!probing) r.win_start_before = s.progress_window_start_c;
        if (thermal_guard_tick(&s, &cfg, &in)) { r.trip_tick = i; r.reason = s.reason; break; }
        if (s.g1_probe && !was && r.probe_tick < 0) { r.probe_tick = i; r.win_elapsed_at_probe = (int)s.progress_window_elapsed_s; r.win_active_at_probe = s.progress_window_active ? 1 : 0; r.win_start_at_probe = s.progress_window_start_c; }
        if (!s.g1_probe && was && r.end_tick < 0) { r.end_tick = i; r.proof_after_end = s.g1_proof_s; }
        was = s.g1_probe;
    }
    return r;
}
/* flat noisy reading 25 C under the setpoint, duty ramping from d0 by slope per second up to 1.0, the executor commands 1.0 while a probe is set; the trip second, -1 none. hold 0 = no model = the rule as on ee0f05363. */
static int r5_ramp_trip(float d0, float slope, float hold, float win_s)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .climb_window_floor_s = win_s};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f; in.setpoint_c = 725.0f; in.duty_rail = 1.0f; in.model_hold_duty = hold;
    for (int t = 1; t < 20000; t++) {
        float d = d0 + slope * (float)t;
        if (d > 1.0f) d = 1.0f;
        in.commanded_duty = s.g1_probe ? 1.0f : d;
        in.measurement_c = 700.0f + ((t & 1) ? 0.15f : -0.15f);
        if (thermal_guard_tick(&s, &cfg, &in)) return t;
    }
    return -1;
}
static void test_g1_probe_round5(void)
{
    TEST_SECTION("G1QUICK-M4 round 5: the probe's own window beside guard 1's untouched one, the probe's end (defer, finish short, two windows, load cap), the not-at-rail request, the proof and request mutation pins");
    /* item 1: guard 1's window is untouched. The model arrives at tick 21 (the tracker starts then), so the probe is requested at tick 81 while guard 1's own window (it slid at tick 61) is 200 s old, not restarted */
    {
        r5_case_t c = {.duty_pre = 0.5f, .hold = 0.3f, .sp = 125.0f, .hold_from = 21, .ticks = 400};
        r5_res_t r = r5_play(c);
        TEST_CHECK(r.probe_tick == 81 && r.win_active_at_probe == 1 && r.win_elapsed_at_probe == 200 && r.win_start_at_probe == r.win_start_before, "a probe request leaves guard 1's own window running (open, 200 s old, same anchor)");
        TEST_CHECK(r.trip_tick == 141 && r.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "the probe's own window (a blind reading at full power) trips heating failed one window after the request (tick 141), before guard 1's own mixed window could (tick 181)");
    }
    /* never later than without a model: ramping PID duty, the stuck reading */
    {
        int later = 0, n = 0;
        const float d0s[] = {0.30f, 0.45f, 0.60f, 0.75f, 0.85f};
        const float sls[] = {0.0f, 0.00005f, 0.0002f, 0.0006f};
        for (size_t a = 0; a < 5; a++) for (size_t b = 0; b < 4; b++) for (int w = 0; w < 2; w++) {
            const int t0 = r5_ramp_trip(d0s[a], sls[b], 0.0f, w ? 1800.0f : 900.0f), t1 = r5_ramp_trip(d0s[a], sls[b], 0.35f, w ? 1800.0f : 900.0f);
            if (t0 < 0 || t1 < 0) continue;
            n++;
            if (t1 > t0 + 1) later++;
        }
        TEST_CHECK(n >= 30 && later == 0, "a stuck reading 25 C low under a ramping duty trips no later with a stored model (probe requested) than without one (the rule as on ee0f05363), in every case");
    }
    /* M1: the cap and the ends */
    {
        r5_case_t c = {.duty_pre = 0.6f, .hold = 0.3f, .sp = 400.0f, .climb_probe = 0.0417f, .hold_from = 1, .ticks = 400}; /* alive, climbing 0.25 C/min at full power: the 0.6 relief keeps guard 1 quiet, the error stays over 15 C */
        r5_res_t r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick == -1 && r.end_tick == 61 + 120, "a probe ends after two guard windows (tick 181) and hands back to the PID");
        c.defer_from = 100;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick == 100, "a probe ends the tick guard 1 defers (g1_defer)");
        c.defer_from = 0; c.fshort_from = 90;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick == 90, "a probe ends the tick the run finishes short (finish_short)");
        c.fshort_from = 0; c.ok_until = 110;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick == 111, "M2: a probe ends the tick the zone may no longer be probed (relay load cap clipping it, heat block: g1_probe_ok false)");
        c.ok_until = 0; c.defer_from = 40;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick < 0 && r.trip_tick < 0, "the tracker requests no probe while guard 1 defers (g1_defer)");
        c.defer_from = 0; c.fshort_from = 40;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick < 0, "the tracker requests no probe while the run finishes short (finish_short)");
        c.fshort_from = 0; c.ok_until = 40;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick < 0 && r.trip_tick < 0, "M2: the tracker requests no probe for a zone the load cap or a heat block holds back (g1_probe_ok false)");
        c.ok_until = 0; c.duty_pre = 1.0f;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick < 0, "no probe is requested for a zone already commanded at its rail");
        { /* the command is at the rail on the tick the tracker window closes (its average is far under the rail): the probe adds nothing and is not requested; one tick later it is */
            r5_case_t b = {.duty_pre = 0.6f, .hold = 0.3f, .sp = 125.0f, .hold_from = 1, .rail_tick = 61, .ticks = 70};
            r = r5_play(b);
            TEST_CHECK(r.probe_tick < 0, "no probe is requested on the tick the zone's command is at its rail");
            b.rail_tick = 62;
            r = r5_play(b);
            TEST_CHECK(r.probe_tick == 61, "the same zone commanded under the rail on that tick is probed");
        }
        { /* a blind reading, the probe held under the rail by a cap (bootstrap): the probe's own window is not an at-rail window and is not judged */
            r5_case_t b = {.duty_pre = 0.6f, .hold = 0.3f, .sp = 125.0f, .probe_duty = 0.6f, .hold_from = 1, .ticks = 175};
            r = r5_play(b);
            TEST_CHECK(r.probe_tick == 61 && r.trip_tick == -1, "the probe's own window is judged only at the rail: a blind zone whose probe is held at 0.6 does not trip on it");
        }
    }
    /* M3: the proof needs the at-rail requirement (rate x minutes), not only ALIVE_MIN_C; and a probe's end with no heat commanded earns none */
    {
        r5_case_t c = {.duty_pre = 0.6f, .hold = 0.3f, .sp = 125.0f, .climb_probe = 0.1f, .hold_from = 1, .ticks = 400}; /* 10 C in 100 ticks = 16.7 min, needs 16.7 C at 1 C/min */
        r5_res_t r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick > 0 && r.proof_after_end == 0.0f, "a probe that rose 10 C in 16.7 min (under the 1 C/min requirement, over 5 C) ends with no proof");
        c.climb_probe = 0.25f; /* 10 C in 40 ticks = 6.7 min */
        r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick > 0 && r.proof_after_end > 3000.0f, "a probe that rose 10 C in 6.7 min earns the proof");
        c.zero_duty_at_reading = 110.0f; /* the heat is switched off the tick the error falls under 15 C */
        r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick > 0 && r.proof_after_end == 0.0f, "a probe that ends with no heat commanded earns no proof");
        c.zero_duty_at_reading = 0.0f; c.lead_probe_slope = -0.125f; /* the sheath lead falls 5 C over the probe: the compensated rise is 5 C of the 6.7 required */
        r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick > 0 && r.proof_after_end == 0.0f, "lead compensation counts in the proof: a raw rise of 10 C with the lead falling 5 C earns none");
    }
    /* M3: lead compensation in the request: the raw reading rose 6 C (over the 4.3 C scaled requirement), the compensated one 3 C */
    {
        r5_case_t c = {.duty_pre = 0.6f, .hold = 0.3f, .sp = 140.0f, .climb_pre = 0.1f, .lead_pre_slope = -0.05f, .hold_from = 1, .ticks = 70};
        r5_res_t r = r5_play(c);
        TEST_CHECK(r.probe_tick == 61, "lead compensation counts in the request: raw rise 6 C, compensated 3 C against 4.3 C asks for a probe");
        c.lead_pre_slope = 0.0f;
        r = r5_play(c);
        TEST_CHECK(r.probe_tick < 0, "the same raw rise without a falling lead asks for none");
    }
}

/* G1QUICK-M4 round 6: the probe window's verdict and sums pinned one mutation at a time, the own window fed the PID duty, the seed of the minimum duty, a probe's end keeping guard 1's window and clearing guard 2's check.
 * dt 10 s, window 600 s (60 ticks), sanity rate 1 C/min, model hold 0.3. A PID duty of 0.5 flat 60 ticks under a 60 C error requests a probe at tick 61; from then the command is forced to 1.0 and g1_pid_duty carries the PID duty.
 * At full power the verdict at tick 121 trips unless the relief (minimum duty 0.6 and 0.2 C/min = 2 C per window), the CT relief, the slow-climb floor or the relaxed flag excuses it. */
typedef struct {
    float base_c, climb_probe, lead_probe_slope, climb_until_tick, cmd2, pid_late, pid_dip, hold, duty_pre;
    bool ct, slow_ok;
    int relaxed_from, cmd2_from, hold_off_from, g2_arm_tick, ticks;
    float proof_s;
} r6_case_t;
typedef struct { int probe_tick, trip_tick, end_tick; thermal_guard_trip_t reason; bool g2_armed_at_end, win_active_at_end, win_active_p5; float win_duty_s, win_cmd_duty_s, win_min_duty, idle_s; } r6_res_t;
static r6_res_t r6_play(r6_case_t c)
{
    r6_res_t r = {-1, -1, -1, THERMAL_GUARD_TRIP_NONE, true, false, true, 0.0f, 0.0f, 1.0f, 0.0f};
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
    thermal_guard_reset(&s);
    s.g1_proof_s = c.proof_s;
    thermal_guard_input_t in = base_input();
    float peers[3] = {c.base_c, c.base_c + 5.0f, c.base_c - 5.0f};
    bool peer_ok[3] = {true, true, true};
    in.dt_s = 10.0f; in.g1_probe_ok = true;
    in.slow_climb_ok = c.slow_ok;
    if (c.ct) { in.ct_evidence = true; in.ct_current_a = 10.0f; in.ct_g4_threshold_a = 5.0f; in.peer_c = peers; in.peer_ok = peer_ok; in.peer_count = 3; in.peer_index_self = 0; }
    float reading = c.base_c, lead = 0.0f;
    bool was = false;
    for (int i = 1; i <= c.ticks; i++) {
        const bool probing = s.g1_probe;
        float pid = c.duty_pre > 0.0f ? c.duty_pre : 0.5f;
        if (i > 60 && c.pid_late > 0.0f) pid = (c.pid_dip > 0.0f && (i % 20) == 5) ? c.pid_dip : c.pid_late;
        in.model_hold_duty = (c.hold_off_from > 0 && i >= c.hold_off_from) ? 0.0f : (c.hold > 0.0f ? c.hold : 0.3f);
        in.commanded_duty = probing ? ((c.cmd2_from > 0 && i >= c.cmd2_from) ? c.cmd2 : 1.0f) : pid;
        in.g1_pid_duty = probing ? pid : 0.0f;
        if (probing && (c.climb_until_tick <= 0.0f || (float)i <= c.climb_until_tick)) reading += c.climb_probe;
        if (probing) lead += c.lead_probe_slope;
        in.lead_c = lead;
        in.progress_rise_check_relaxed = c.relaxed_from > 0 && i >= c.relaxed_from;
        in.measurement_c = reading + ((i & 1) ? 0.3f : -0.3f);
        in.setpoint_c = c.base_c + 60.0f;
        if (c.g2_arm_tick > 0 && i == c.g2_arm_tick) { s.g2_armed = true; s.g2_elapsed_s = 0.0f; s.g2_duty_s = 0.0f; s.g2_start_c = in.measurement_c; s.g2_start_lead_c = lead; s.g2_start_sp_c = in.setpoint_c; }
        if (thermal_guard_tick(&s, &cfg, &in)) { r.trip_tick = i; r.reason = s.reason; break; }
        if (s.g1_probe && !was && r.probe_tick < 0) r.probe_tick = i;
        if (probing && r.probe_tick > 0 && i == r.probe_tick + 5) { r.win_duty_s = s.progress_window_duty_s; r.win_cmd_duty_s = s.progress_window_cmd_duty_s; r.win_min_duty = s.progress_window_min_duty; r.win_active_p5 = s.progress_window_active; }
        if (!s.g1_probe && was && r.end_tick < 0) { r.end_tick = i; r.g2_armed_at_end = s.g2_armed; r.win_active_at_end = s.progress_window_active; }
        was = s.g1_probe;
    }
    r.idle_s = s.idle_elapsed_s;
    return r;
}
static void test_g1_probe_round6(void)
{
    TEST_SECTION("G1QUICK-M4 round 6: the probe window's verdict and sums one mutation at a time, guard 1's own window fed the PID duty, the minimum duty seed, a probe's end");
    {
        r6_case_t c = {.base_c = 100.0f, .ticks = 130};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick == 121 && r.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "baseline: a blind reading at full power: probe at tick 61, the probe's own window trips at tick 121");
        c.climb_probe = 0.05f; /* 3 C in the window = 0.3 C/min */
        r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick < 0, "0.3 C/min at full power from a PID duty of 0.5 earns the relief: the probe's window minimum duty starts at the rail (seed 1.0), not at the PID duty");
        c.lead_probe_slope = -2.0f / 60.0f; /* the sheath lead falls 2 C over the window: the compensated rise is 1 C */
        r = r6_play(c);
        TEST_CHECK(r.trip_tick == 121, "lead compensation counts in the probe window's verdict (raw 3 C, compensated 1 C, under the 2 C relief)");
    }
    {
        r6_case_t c = {.base_c = 700.0f, .ct = true, .ticks = 130};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick < 0, "CT relief on the probe window: a blind reading with current at least half the duty seconds and a corroborating peer is not tripped (needs the relief AND the CT seconds counted)");
        c.ct = false;
        r = r6_play(c);
        TEST_CHECK(r.trip_tick == 121, "the same window without current evidence trips");
    }
    {
        r6_case_t c = {.base_c = 950.0f, .slow_ok = true, .climb_probe = 1.7f / 60.0f, .ticks = 130};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick < 0, "the slow-climb floor (0.15 C/min above 900 C at the rail) on the probe window: 1.7 C in 10 min passes");
        c.slow_ok = false;
        r = r6_play(c);
        TEST_CHECK(r.trip_tick == 121, "the same rise without the slow-climb permission trips");
    }
    {
        r6_case_t c = {.base_c = 100.0f, .relaxed_from = 100, .ticks = 130};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick < 0, "progress_rise_check_relaxed excuses the probe window's verdict");
        c.relaxed_from = 0;
        r = r6_play(c);
        TEST_CHECK(r.trip_tick == 121, "the same window without the flag trips");
    }
    { /* window 1 climbs and passes; window 2 is commanded 0.5 (a cap): not an at-rail window, its duty sum must not carry window 1's seconds */
        r6_case_t c = {.base_c = 100.0f, .climb_probe = 0.05f, .climb_until_tick = 121.0f, .cmd2 = 0.5f, .cmd2_from = 100, .ticks = 185};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick < 0, "the probe's duty sum restarts with its second window (window 1 at the rail, window 2 held at 0.5: not judged)");
    }
    { /* conversion is for guard 1's window of a proven zone with NO probe running: with one running, guard 1's own failed window trips */
        r6_case_t c = {.base_c = 100.0f, .pid_late = 0.9f, .pid_dip = 0.5f, .proof_s = 3600.0f, .ticks = 130};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.trip_tick == 121 && r.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "a proven zone whose own window (the PID duty, 0.88 average, minimum 0.5) fails while a probe runs trips at once; it does not restart the probe window");
    }
    { /* a probe's end keeps guard 1's window, clears guard 2's armed check */
        r6_case_t c = {.base_c = 100.0f, .hold_off_from = 80, .g2_arm_tick = 80, .ticks = 90};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.end_tick == 80 && !r.g2_armed_at_end, "a probe's end drops guard 2's armed second check");
        TEST_CHECK(r.win_active_at_end, "a probe's end keeps guard 1's own window");
    }
    { /* guard 1's own window counts the PID duty, not the forced rail */
        r6_case_t c = {.base_c = 100.0f, .ticks = 70};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && r.win_cmd_duty_s - r.win_duty_s > 20.0f && r.win_min_duty <= 0.5f, "while a probe forces the rail, guard 1's window sums the PID duty (0.5) and guard 2's sum the forced 1.0");
    }
    { /* a PID duty under the window minimum (0.5): guard 1's window stays closed under a probe, as it is without one, and guard 4's arming clock keeps counting */
        r6_case_t c = {.base_c = 100.0f, .duty_pre = 0.4f, .hold = 0.2f, .ticks = 70};
        r6_res_t r = r6_play(c);
        TEST_CHECK(r.probe_tick == 61 && !r.win_active_p5, "a PID duty of 0.4 (under the window minimum 0.5) keeps guard 1's own window closed while the probe forces the rail");
        TEST_CHECK(r.idle_s > 690.0f, "guard 4's idle arming clock counts the PID duty (0.4, 70 ticks of 10 s) through the probe's forced rail ticks");
    }
}

static void test_g1_probe_round7(void)
{
    TEST_SECTION("G1QUICK-M4 round 7: guard 2's window sums the forced duty; the tracker pauses while another zone holds the schedule");
    { /* raw reading 1 C under the setpoint (guard 2's branch), calibrated error 21 C (the probe keeps running), falling 1 C/min at the forced 1.0, PID duty 0.6 */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .wrong_dir_window_s = 120.0f, .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        s.g1_probe = true;
        thermal_guard_input_t in = base_input();
        in.dt_s = 10.0f; in.setpoint_c = 500.0f; in.measurement_c = 499.0f; in.cal_offset_c = -20.0f;
        in.commanded_duty = 1.0f; in.g1_pid_duty = 0.6f; in.model_hold_duty = 0.3f; in.g1_probe_ok = true;
        bool armed = false;
        for (int i = 1; i <= 14; i++) {
            (void)thermal_guard_tick(&s, &cfg, &in);
            armed = armed || s.g2_armed;
            in.measurement_c -= 10.0f / 60.0f;
        }
        TEST_CHECK(s.g1_probe && armed, "guard 2 arms on the forced 1.0 of a probe (the PID duty's 0.6 average is under the 0.85 it needs)");
    }
    for (int pidd = 0; pidd < 2; pidd++) { /* L1: guard 1's slow-climb floor reads the duty its window sums count (the PID duty under a probe's forced rail) */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.3f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 10.0f; in.setpoint_c = 1100.0f; in.slow_climb_ok = true; in.commanded_duty = 1.0f; in.g1_pid_duty = pidd ? 0.9f : 0.0f;
        bool tripped = false;
        for (int i = 1; i <= 130 && !tripped; i++) {
            in.measurement_c = 950.0f + 0.18f * 10.0f / 60.0f * (float)i; /* 0.18 C/min: over the 0.15 floor, under the 0.2 relief */
            tripped = thermal_guard_tick(&s, &cfg, &in) && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED;
        }
        TEST_CHECK(tripped == (pidd == 1), "the slow-climb floor needs the window's duty (the PID's 0.9 under a forced 1.0 does not get it, a plain 1.0 does)");
    }
    for (int mode = 0; mode < 3; mode++) { /* 0 never held, 1 held throughout, 2 held on every second tick */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .progress_window_s = 600.0f, .progress_duty_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 10.0f; in.setpoint_c = 160.0f; in.commanded_duty = 0.5f; in.model_hold_duty = 0.3f; in.g1_probe_ok = true;
        int probe = -1;
        for (int i = 1; i <= 130 && probe < 0; i++) {
            in.measurement_c = 100.0f + ((i & 1) ? 0.3f : -0.3f);
            in.g1_held_by_peer = mode == 1 || (mode == 2 && (i & 1) == 0);
            (void)thermal_guard_tick(&s, &cfg, &in);
            if (s.g1_probe) probe = i;
        }
        TEST_CHECK(probe == (mode == 0 ? 61 : mode == 1 ? -1 : 121), "a still reading: probe after 60 counted ticks; none while a peer holds the schedule; a held tick is skipped, it does not restart the window");
    }
}

static void test_g12_window_average(void)
{
    TEST_SECTION("g12: guards 1/2 judge a window on its average duty fraction (0.85 of the rail), not on the closing tick");
    int armed = -1;
    /* guard 1: both sides of 0.85, and the stated example (1.0 for 60 % and 0.5 for 40 % of the window is not judged) */
    TEST_CHECK(g12_avg_g1_run(30, 1.0f) == 31, "g1: a window at the rail throughout trips on the closing tick (31)");
    TEST_CHECK(g12_avg_g1_run(18, 1.0f) > 31, "g1: 1.0 for 60 % and 0.5 for 40 % (average 0.8) is not judged in its window (the next window at the rail trips later)");
    TEST_CHECK(g12_avg_g1_run(22, 1.0f) == 31, "g1: average 0.867 (22 of 30 ticks at 1.0, the rest at 0.5) is judged");
    TEST_CHECK(g12_avg_g1_run(20, 1.0f) > 31, "g1: average 0.833 (20 of 30 ticks at 1.0, the rest at 0.5) is not judged");
    TEST_CHECK(g12_avg_g1_run(22, 0.6f) == 31 && g12_avg_g1_run(20, 0.6f) > 31, "g1: the average is taken against the zone's own rail (rail 0.6): same split, same verdict");
    /* guard 2: the first window arms only on its own average, the armed second window trips only on its own average */
    TEST_CHECK(g12_avg_g2_run(12, 12, &armed) == 25 && armed == 13, "g2 baseline: arms at tick 13 and trips at tick 25 with both windows at the rail");
    TEST_CHECK(g12_avg_g2_run(9, 9, &armed) == 25 && armed == 13, "g2: both windows at average 0.875 (9 of 12 ticks at 1.0): arms at 13 and trips at 25");
    TEST_CHECK(g12_avg_g2_run(7, 12, &armed) != 25 && armed != 13, "g2 arm: a first window at average 0.79 (7 of 12 at 1.0, 5 at 0.5) does not arm at tick 13");
    TEST_CHECK(g12_avg_g2_run(12, 7, &armed) == -1 && armed == 13, "g2 second check: armed at the rail, a second window at average 0.79 does not trip");
    /* the closing tick alone no longer decides: a window at 0.5 whose last tick is at the rail is not judged (guard 2 second window too) */
    TEST_CHECK(g12_avg_g2_run(12, 0, &armed) == -1, "g2: a second window that is at 0.5 until its closing tick is not judged");
    {   /* a tick above its rail counts as 1.0 of the rail: rail 0.4, 29 ticks at 0.8 of it and one tick commanded 1.0 (2.5 of the rail, uncapped it would lift the average to 0.88) is not judged */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 1.0f; in.duty_rail = 0.4f; in.setpoint_c = 500.0f; in.measurement_c = 100.0f;
        bool judged = false;
        for (int i = 1; i <= 31; i++) {
            in.commanded_duty = (i == 5) ? 1.0f : 0.32f;
            if (thermal_guard_tick(&s, &cfg, &in)) judged = true;
        }
        TEST_CHECK(!judged, "g12: one tick above the rail counts as 1.0 of the rail, it cannot lift a mostly-low window over 0.85");
    }
    {   /* the armed window's sum restarts at each arming: arm at 13, an armed window at 0.5 (not judged), re-arm at 37, a second window at 0.5 is still not judged (a stale sum from the first armed window would read 1.0) */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 599.5f;
        int arms = 0, trip = -1;
        bool was = false;
        for (int i = 1; i <= 49 && trip < 0; i++) {
            if (i > 1) in.measurement_c -= 0.06f;
            in.commanded_duty = ((i >= 14 && i <= 25) || i >= 38) ? 0.5f : 1.0f;
            if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
            if (s.g2_armed && !was) arms++;
            was = s.g2_armed;
        }
        TEST_CHECK(trip < 0 && arms == 2, "g2: the armed window's duty sum restarts at each arming (armed twice, the 0.5 second windows are never judged)");
    }
    /* the average restarts wherever the window does (every reset path) */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.duty_rail = 1.0f;
        in.setpoint_c = 500.0f;
        in.measurement_c = 100.0f;
        in.commanded_duty = 0.5f;
        for (int i = 0; i < 6; i++) (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.progress_window_duty_s > 2.0f && s.progress_window_duty_s < 3.0f, "the window keeps its duty sum (5 accumulated ticks at 0.5 x 1 s)");
        in.commanded_duty = 0.0f; /* below progress_duty_min: the window ends */
        (void)thermal_guard_tick(&s, &cfg, &in);
        in.commanded_duty = 1.0f; /* window start */
        (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.progress_window_active && s.progress_window_elapsed_s == 0.0f && s.progress_window_duty_s == 0.0f, "reset at window start: a new window starts with an empty duty sum");
        for (int i = 0; i < 40 && !s.is_tripped; i++) (void)thermal_guard_tick(&s, &cfg, &in); /* closes (trips: dead element at the rail) */
        thermal_guard_reset(&s);
        TEST_CHECK(s.progress_window_duty_s == 0.0f && s.g2_duty_s == 0.0f, "reset: thermal_guard_reset clears both duty sums");
    }
    {   /* slide: a window that closes satisfied slides to a fresh one with an empty sum */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.duty_rail = 1.0f;
        in.setpoint_c = 500.0f;
        in.commanded_duty = 1.0f;
        for (int i = 1; i <= 31; i++) {
            in.measurement_c = 100.0f + 0.2f * (float)i; /* rises 6 C in the window: healthy */
            (void)thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.is_tripped && s.progress_window_elapsed_s == 0.0f && s.progress_window_duty_s == 0.0f, "slide: a satisfied window restarts the duty sum with its elapsed time");
    }
    {   /* relay-branch slide: the relay-cycling discriminator slides its window too */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.duty_rail = 1.0f;
        in.setpoint_c = 500.0f;
        in.commanded_duty = 1.0f;
        in.relay_min_swing_c = 2.0f;
        for (int i = 1; i <= 301; i++) { /* the relay branch uses the 300 s default window */
            in.measurement_c = 100.0f + ((i % 2) ? 3.0f : 0.0f); /* swings 3 C: the relay is cycling */
            (void)thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!s.is_tripped && s.progress_window_elapsed_s == 0.0f && s.progress_window_duty_s == 0.0f, "relay-branch slide: the relay discriminator's window restart also empties the duty sum");
    }
    {   /* restart_windows and the armed second window */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 599.5f;
        in.commanded_duty = 1.0f;
        int arm = -1;
        for (int i = 1; i <= 16; i++) {
            if (i > 1) in.measurement_c -= 0.06f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            if (s.g2_armed && arm < 0) arm = i;
        }
        TEST_CHECK(arm == 13 && s.g2_duty_s > 0.0f && s.progress_window_duty_s > 0.0f, "the armed second window keeps its own duty sum (arms at 13, accumulating after it)");
        thermal_guard_restart_windows(&s);
        TEST_CHECK(s.progress_window_duty_s == 0.0f && s.g2_duty_s == 0.0f && !s.g2_armed, "restart_windows empties both duty sums with the windows");
    }
}


/* g4below: guard 4's below-band drift clock restarts when the zone was at its rail (duty / rail >= 0.85) on every tick of one drift period and its reading rose
 * at least G4_BELOW_RISE_C (6 C, 60 s means) over it. Settle at 300 C, drop the reading to 200 C (100 C below, past the band), 10 s ticks, 60 ticks = one period. */
typedef struct {
    float slope;        /* reading rise per tick after the exit */
    float duty;         /* commanded duty on every tick (the pre-band tick too, unless pre_duty >= 0) */
    float pre_duty;     /* duty on the last in-band tick, < 0 = same as duty */
    float duty_rail;    /* 0 = base_input's */
    int low_tick;       /* one tick at duty 0.8 of that duty (or held off / NaN, below) */
    int low_kind;       /* 0 duty 0.8, 1 relay held off, 2 NaN reading */
    int resume_tick;    /* thermal_guard_restart_windows before this tick, 0 = none */
    bool healthy;       /* true: the setpoint runs away from a flat-then-climbing reading; false: the reading itself falls out of the band */
    bool no_relief;     /* the executor flag: the hold timer waits on this zone with no bounded wait */
    int ticks;
} g4b_opt_t;

/* One zone, guard 4 alone (guards 1, 3 and 7 masked), setpoint 300 once settled; tick 0 is in band, the exit is tick 1. Returns the trip tick or -1. */
static int g4b_go(const g4b_opt_t *o, thermal_guard_trip_t *reason)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f}; /* guards 1, 3 and 7 inert: guard 4 alone */
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    if (o->duty_rail > 0.0f) in.duty_rail = o->duty_rail;
    const float start = o->healthy ? 200.0f : 300.0f;
    in.setpoint_c = start;
    in.measurement_c = start;
    in.commanded_duty = o->pre_duty >= 0.0f ? o->pre_duty : o->duty;
    (void)thermal_guard_tick(&s, &cfg, &in); /* settled, in band */
    float t = 200.0f;
    for (int i = 1; i <= o->ticks; i++) {
        if (o->resume_tick == i) thermal_guard_restart_windows(&s);
        in.setpoint_c = 300.0f;
        in.measurement_c = t;
        in.commanded_duty = o->duty;
        in.relay_held_off = false;
        in.g4_no_relief = o->no_relief;
        if (i == o->low_tick) {
            if (o->low_kind == 0) in.commanded_duty = 0.8f * (o->duty_rail > 0.0f ? o->duty_rail : 1.0f);
            else if (o->low_kind == 1) in.relay_held_off = true;
            else in.measurement_c = NAN;
        }
        if (thermal_guard_tick(&s, &cfg, &in)) {
            if (reason) *reason = s.reason;
            return i;
        }
        t += o->slope;
    }
    return -1;
}

/* finshort: the guard's own part of the "finished short" decision. A below-band drift trip sets g4f_end_ok only when the zone sat at its rail through the whole drift
 * period (no tick off the rail, none held off) with its own current sensor proven live this run and showing current at or above the absolute threshold. Returns the trip
 * tick (-1 none) and *end_ok. mode bits: 1 one tick off the rail, 2 no current ever, 4 sensor not proven live this run, 8 no evidence at all, 16 zone above its setpoint (heating on), 32 the element or contactor died 400 s before the trip, 64 died 50 s before it (inside the allowed age). */
typedef struct {
    unsigned mode;       /* the mode bits above, plus 128: ct_evidence false on the trip tick only */
    float period_s;      /* cfg.drift_period_s (0 = the default 600 s); ticks are 10 s */
    float climb_c;       /* reading rise from the first drift tick to the trip tick (linear) */
    int   die_ticks;     /* >0: the current stops this many ticks before the trip tick (overrides modes 32/64) */
    int   npeer;         /* peers besides the zone itself (slot 0 is the zone, peers follow) */
    float peer_c[2];     /* peer readings */
    bool  peer_ok[2];
    bool  nan_start;     /* the reading is NaN on the first drift tick */
    bool  peer_onoff[2]; /* peer k is an on/off zone */
    int   step_tick;     /* >0: from this tick the reading is step_c lower (a late false-low step, credited by guard 4 below-band) */
    float step_c;
} g4f_opt_t;

static bool g_g4f_follow; /* g4follow: g4f_follow_ok of the last trip g4f_go2 returned */
static int g4f_go2(const g4f_opt_t *o, bool *end_ok, thermal_guard_trip_t *reason)
{
    const unsigned mode = o->mode;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
    cfg.drift_period_s = o->period_s;
    const int ntrip = (int)((o->period_s > 0.0f ? o->period_s : 600.0f) / 10.0f);
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    float peers[3];
    bool pok[3];
    bool ponoff[3];
    in.setpoint_c = 200.0f; in.measurement_c = 200.0f; in.commanded_duty = 1.0f;
    (void)thermal_guard_tick(&s, &cfg, &in); /* settled, in band */
    for (int i = 1; i <= 130; i++) {
        in.setpoint_c = 300.0f;
        in.measurement_c = (mode & 16u) ? 400.0f : 200.0f + o->climb_c * (float)(i - 1) / (float)(ntrip - 1);
        if (o->nan_start && i == 1) in.measurement_c = NAN;
        if (o->step_tick > 0 && i >= o->step_tick) in.measurement_c -= o->step_c;
        in.commanded_duty = 1.0f;
        if ((mode & 1u) && i == 30) in.commanded_duty = 0.5f;
        in.ct_evidence = !(mode & 8u) && !((mode & 128u) && i == ntrip);
        in.ct_g4_threshold_a = 2.0f;
        in.ct_current_a = ((mode & 2u) || ((mode & 32u) && i > 20) || ((mode & 64u) && i > 55) || (o->die_ticks > 0 && i > ntrip - o->die_ticks)) ? 0.0f : 14.0f; /* 32: the element died at tick 20 (of 60), 64: at tick 55 (50 s before the trip) */
        in.ct_live_run = !(mode & 4u);
        if (o->npeer > 0) {
            peers[0] = in.measurement_c; pok[0] = true; /* slot 0 is the zone itself */
            for (int k = 0; k < o->npeer && k < 2; k++) { peers[k + 1] = o->peer_c[k]; pok[k + 1] = o->peer_ok[k]; }
            in.peer_c = peers; in.peer_ok = pok; in.peer_count = (uint8_t)(o->npeer + 1); in.peer_index_self = 0;
            ponoff[0] = false; ponoff[1] = o->peer_onoff[0]; ponoff[2] = o->peer_onoff[1]; in.peer_is_on_off = ponoff;
        }
        if (thermal_guard_tick(&s, &cfg, &in)) {
            if (reason) *reason = s.reason;
            if (end_ok) *end_ok = s.g4f_end_ok;
            g_g4f_follow = s.g4f_follow_ok;
            return i;
        }
    }
    if (end_ok) *end_ok = false;
    return -1;
}

static int g4f_go(unsigned mode, bool *end_ok, thermal_guard_trip_t *reason)
{
    g4f_opt_t o = {.mode = mode, .climb_c = 3.0f};
    return g4f_go2(&o, end_ok, reason);
}

static void test_g4_finshort_guard(void)
{
    bool ok = false;
    thermal_guard_trip_t r = THERMAL_GUARD_TRIP_NONE;
    TEST_CHECK(g4f_go(0u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && ok, "finshort: a below-band drift trip at the rail with proven live current is eligible (and still trips at tick 60)");
    TEST_CHECK(g4f_go(1u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: one tick off the rail in the drift period is not eligible");
    TEST_CHECK(g4f_go(2u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: no current on any tick (dead element, open contactor) is not eligible");
    TEST_CHECK(g4f_go(4u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: a sensor not proven live this run is not eligible");
    TEST_CHECK(g4f_go(8u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: no current evidence at all is not eligible");
    TEST_CHECK(g4f_go(32u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: an element or contactor that died 400 s before the trip is not eligible");
    TEST_CHECK(g4f_go(64u, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && ok, "finshort: current last seen 50 s before the trip is still recent enough (the age limit is 75 s)");
    int t = g4f_go(16u, &ok, &r);
    TEST_CHECK(t > 0 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: a zone above its setpoint is never eligible");
    { /* review rework (finshort2): the period, the recent-current age, the climb and the peer conditions */
        g4f_opt_t o = {.mode = 2u, .period_s = 60.0f, .climb_c = 1.0f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 6 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: drift_period_s 60 with no current seen is not eligible");
        o = (g4f_opt_t){.mode = 0u, .period_s = 60.0f, .climb_c = 2.1f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 6 && r == THERMAL_GUARD_TRIP_DRIFT && ok, "finshort: drift_period_s 60 with current and a climb of 2.1 C is eligible (the 2 C floor is above 0.2 C/min scaled to 60 s)");
        o.climb_c = 1.9f;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 6 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: drift_period_s 60 and a climb of 1.9 C is not eligible (the 2 C floor: noise-sized climbs do not qualify)");
        o = (g4f_opt_t){.mode = 128u, .climb_c = 3.0f, .die_ticks = 3};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: current until 30 s before the trip with ct_evidence false on the trip tick only is not eligible");
        o = (g4f_opt_t){.mode = 0u, .climb_c = 3.0f, .die_ticks = 7};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok, "finshort: current age 70 s is eligible");
        o.die_ticks = 8;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok, "finshort: current age 80 s is not eligible");
        o = (g4f_opt_t){.climb_c = 1.9f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok, "finshort: a climb of 1.9 C over the 600 s drift period is not eligible");
        o.climb_c = 2.1f;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok, "finshort: a climb of 2.1 C over the 600 s drift period is eligible");
        o = (g4f_opt_t){.climb_c = 0.0f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok, "finshort: a reading that does not climb (sensor, dead stall) keeps the fault");
        o = (g4f_opt_t){.period_s = 300.0f, .climb_c = 1.1f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 30 && !ok, "finshort: period 300 s, climb 1.1 C (rate bar 1.0 C, but the floor is 2.0 C) is not eligible");
        o.climb_c = 2.1f;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 30 && ok, "finshort: period 300 s, climb 2.1 C is eligible");
        o = (g4f_opt_t){.period_s = 1200.0f, .climb_c = 3.9f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 120 && !ok, "finshort: period 1200 s, climb 3.9 C (bar 4.0 C, above the floor) is not eligible");
        o.climb_c = 4.1f;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 120 && ok, "finshort: period 1200 s, climb 4.1 C is eligible");
        o = (g4f_opt_t){.climb_c = 3.0f, .npeer = 1, .peer_c = {203.0f - 151.0f}, .peer_ok = {true}};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok, "finshort: a valid peer 151 C below keeps the fault (this zone reads wrong)");
        o.peer_c[0] = 203.0f - 149.0f;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok, "finshort: a peer 149 C below is eligible");
        o.peer_c[0] = 200.0f - 400.0f; o.peer_ok[0] = false;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok, "finshort: an invalid peer reading far below does not block eligibility");
        o.peer_c[0] = NAN; o.peer_ok[0] = true;
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok, "finshort: a NaN peer reading does not block eligibility");
        o = (g4f_opt_t){.climb_c = 3.0f, .npeer = 1, .peer_c = {203.0f - 151.0f}, .peer_ok = {true}, .peer_onoff = {true}};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok, "finshort: an on/off peer 151 C below is not a peer (its reading is not on the zone's scale): eligible");
        o = (g4f_opt_t){.climb_c = 20.0f, .step_tick = 59, .step_c = 8.0f};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 61 && r == THERMAL_GUARD_TRIP_DRIFT && !ok, "finshort: a false-low step confirmed just after a period restart credits a whole period (trip at 61); the earlier period is not a climb of this clock: not eligible");
        o = (g4f_opt_t){.climb_c = 3.0f, .nan_start = true};
        TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok, "finshort: a NaN reading on the first drift tick is not eligible (fail closed)");
    }
}

/* g4follow (owner 2026-12-23): the guard's part of the hand-off. g4f_follow_ok is the finshort conditions without the climb clause; the hand-off needs follow_ok and not end_ok. */
static void test_g4_follow_guard(void)
{
    bool ok = false;
    thermal_guard_trip_t r = THERMAL_GUARD_TRIP_NONE;
    g4f_opt_t o = {.climb_c = 0.0f};
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT && !ok && g_g4f_follow, "g4follow: a reading that does not climb at its rail with proven live current: not finished short, follow_ok set (the trip tick is unchanged: 60)");
    o.climb_c = 3.0f;
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && ok && g_g4f_follow, "g4follow: a climbing zone is finished short (end_ok), follow_ok is also set but the executor only hands off when end_ok is false");
    o = (g4f_opt_t){.climb_c = 0.0f, .mode = 1u};
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && !g_g4f_follow, "g4follow: one tick off the rail: no hand-off");
    o.mode = 2u;
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && !g_g4f_follow, "g4follow: no current on any tick (dead element or contactor): no hand-off");
    o.mode = 4u;
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && !g_g4f_follow, "g4follow: a sensor not proven live this run: no hand-off");
    o.mode = 8u;
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && !g_g4f_follow, "g4follow: no current evidence at all: no hand-off");
    o.mode = 32u;
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && !g_g4f_follow, "g4follow: an element or contactor that died 400 s before the trip: no hand-off");
    o.mode = 16u;
    TEST_CHECK(g4f_go2(&o, &ok, &r) > 0 && !ok && !g_g4f_follow, "g4follow: a zone above its setpoint: no hand-off");
    o = (g4f_opt_t){.climb_c = 0.0f, .npeer = 1, .peer_c = {200.0f - 151.0f}, .peer_ok = {true}};
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && !g_g4f_follow, "g4follow: a valid peer 151 C below (this zone is the odd one out): no hand-off");
    o.peer_c[0] = 200.0f - 149.0f;
    TEST_CHECK(g4f_go2(&o, &ok, &r) == 60 && !ok && g_g4f_follow, "g4follow: a peer 149 C below: hand-off eligible");
}

/* g4follow item 4: a momentary invalid reading around the drift clock start or the trip tick cannot add a hand-off, a fault or an end. dt 1 s so 1, 3, 10 and 20 s are real durations.
 * kind 0: sensor_ok false for d ticks (the guard skips them); kind 1: the reading is NaN for d ticks with sensor_ok true. Returns the trip tick (-1 none) and sets *follow and *reason. */
static int g4f_drop_go(float climb_c, int drop_from, int drop_len, int kind, bool *follow, bool *end_ok, thermal_guard_trip_t *reason)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 200.0f; in.measurement_c = 200.0f; in.commanded_duty = 1.0f;
    (void)thermal_guard_tick(&s, &cfg, &in);
    for (int i = 1; i <= 1500; i++) {
        in.setpoint_c = 300.0f;
        in.measurement_c = 200.0f + climb_c * (float)(i - 1) / 599.0f;
        in.commanded_duty = 1.0f;
        in.ct_evidence = true; in.ct_g4_threshold_a = 2.0f; in.ct_current_a = 14.0f; in.ct_live_run = true;
        in.sensor_ok = true;
        if (drop_len > 0 && i >= drop_from && i < drop_from + drop_len) { if (kind == 0) in.sensor_ok = false; else in.measurement_c = NAN; }
        if (thermal_guard_tick(&s, &cfg, &in)) { *reason = s.reason; *follow = s.g4f_follow_ok; *end_ok = s.g4f_end_ok; return i; }
    }
    return -1;
}

static void test_g4_follow_momentary_drop(void)
{
    static const int dur[4] = {1, 3, 10, 20};
    bool f = false, e = false;
    thermal_guard_trip_t r = THERMAL_GUARD_TRIP_NONE;
    const int base = g4f_drop_go(0.0f, 0, 0, 0, &f, &e, &r);
    TEST_CHECK(base > 0 && r == THERMAL_GUARD_TRIP_DRIFT && f && !e, "g4follow drop: the baseline (no drop) is a drift trip with follow_ok");
    for (int k = 0; k < 4; k++) {
        for (int pos = 0; pos < 2; pos++) { /* 0: around the drift-clock start, 1: around the trip tick */
            for (int kind = 0; kind < 2; kind++) {
                const int from = pos == 0 ? 1 : base - dur[k] / 2;
                char msg[260];
                const char *what = kind ? "NaN reading" : "sensor_ok false";
                bool follow = false, endok = false;
                thermal_guard_trip_t reason = THERMAL_GUARD_TRIP_NONE;
                const int t = g4f_drop_go(0.0f, from, dur[k], kind, &follow, &endok, &reason);
                bool f2 = false, e2 = false;
                thermal_guard_trip_t r2 = THERMAL_GUARD_TRIP_NONE;
                const int t2 = g4f_drop_go(40.0f, from, dur[k], kind, &f2, &e2, &r2);
                const bool brief = dur[k] < 3; /* guard 6 debounces 3 invalid reads (SENSOR_FAULT_DEBOUNCE_TICKS, dt 1 s here) */
                if (kind == 0) {
                    /* sensor_ok false, the only form the executor produces (sensor_ok = valid from thermo_combine, profile_executor.c:1887). Exact guard answers, measured 2026-12-29:
                     * a 1 s drop changes nothing but delays the baseline's drift trip by the skipped tick (base + 1, hand-off kept) and a climbing zone does not trip; a drop of 3 s or more is guard 6
                     * SENSOR_INVALID on its 3rd invalid read (tick from + 2), no hand-off. The guard alone does NOT keep a 3 s drop from tripping: the executor bridges it. escalate_guard_trip
                     * (profile_executor_relay_io.c:1763-1776) turns SENSOR_INVALID into a ride-through: ridethru_try_enter (profile_executor_ridethru.c:164) when another heating zone's thermocouple works,
                     * for any length; else ridethru_solo_enter (profile_executor_ridethru.c:129-154) holds the zone's own mean duty for RT_SOLO_HOLD_S = 100 s (RT_SOLO_HOLD_J7_S = 30 s on the safety board's own
                     * thermocouple; profile_executor_internal.h:2358-2360), then the next guard 6 trip faults. 1, 3, 10 and 20 s are inside both holds. */
                    snprintf(msg, sizeof msg, "g4follow drop %d s %s %s: %s", dur[k], pos ? "at the trip tick" : "at the clock start", what,
                             brief ? "drift trip one tick late (base + 1), hand-off kept, no end" : "guard 6 SENSOR_INVALID on the 3rd invalid read, no hand-off");
                    if (brief) {
                        TEST_CHECK(t == base + 1 && reason == THERMAL_GUARD_TRIP_DRIFT && follow && !endok, msg);
                    } else {
                        TEST_CHECK(t == from + 2 && reason == THERMAL_GUARD_TRIP_SENSOR_INVALID && !follow && !endok, msg);
                    }
                    snprintf(msg, sizeof msg, "g4follow drop %d s %s %s on a zone that climbs 40 C per period: %s", dur[k], pos ? "at the trip tick" : "at the clock start", what,
                             brief ? "no trip at all" : "guard 6 SENSOR_INVALID on the 3rd invalid read (the executor rides through), never a drift hand-off");
                    if (brief) {
                        TEST_CHECK(t2 < 0, msg);
                    } else {
                        TEST_CHECK(t2 == from + 2 && r2 == THERMAL_GUARD_TRIP_SENSOR_INVALID && !f2 && !e2, msg);
                    }
                } else {
                    /* FINDING (TESTAUDIT-7 fix): a NaN reading with sensor_ok true is not producible by the executor, but the guard answers it with a drift trip at tick 600 even for a zone that climbs
                     * 40 C per period (the climb relief is refused on that tick, g4below). Safe direction (a trip, never a hand-off or a finished-short end). Pinned exactly so a change shows. */
                    snprintf(msg, sizeof msg, "g4follow drop %d s %s %s: drift trip at the baseline tick, no hand-off, no finished-short end", dur[k], pos ? "at the trip tick" : "at the clock start", what);
                    TEST_CHECK(t == base && reason == THERMAL_GUARD_TRIP_DRIFT && !follow && !endok, msg);
                    snprintf(msg, sizeof msg, "g4follow drop %d s %s %s on a zone that climbs 40 C per period: the same drift trip, no hand-off, no finished-short end", dur[k], pos ? "at the trip tick" : "at the clock start", what);
                    TEST_CHECK(t2 == base && r2 == THERMAL_GUARD_TRIP_DRIFT && !f2 && !e2, msg);
                }
            }
        }
    }
}

/* PAUSELIM: guard 4's post-pause allowance. Settle at 200 C against a setpoint of 200, then the setpoint is 300 and the zone reads 200 (100 C under, past the band) at its rail: the drift clock trips at tick 60 unless
 * the resume armed the allowance (pre-pause reading 220). mode: 1 no allowance, 2 no current on any tick (a proven sensor), 4 the reading falls 1 C per tick (30 C under its first reading after 25 ticks), 8 pre-pause reading 201 (back within 3 C),
 * 16 a valid peer 160 C below, 32 no current sensor at all (the rail alone decides), 64 pre-pause reading 290 (90 C lost: arms nothing), 128 the reading climbs to 215 and then falls to 185 (30 C under its highest). 512 pre-pause reading 200 (fully back). Returns the trip tick or -1 (130 ticks). */
static int pa_go(unsigned mode)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    float peers[2];
    bool pok[2] = {true, true};
    in.setpoint_c = 200.0f; in.measurement_c = 200.0f; in.commanded_duty = 1.0f;
    (void)thermal_guard_tick(&s, &cfg, &in); /* settled, in band */
    thermal_guard_restart_windows(&s);
    if (!(mode & 1u)) thermal_guard_pause_allowance(&s, (mode & 8u) ? 201.0f : (mode & 64u) ? 290.0f : (mode & 256u) ? 250.0f : (mode & 512u) ? 200.0f : 220.0f);
    for (int i = 1; i <= 130; i++) {
        in.setpoint_c = 300.0f;
        in.measurement_c = 200.0f - ((mode & 4u) ? (float)i : 0.0f);
        if (mode & 128u) in.measurement_c = i <= 15 ? 200.0f + (float)i : 185.0f;
        in.commanded_duty = 1.0f;
        in.ct_evidence = !(mode & 32u);
        in.ct_g4_threshold_a = 2.0f;
        in.ct_current_a = (mode & 2u) ? 0.0f : 14.0f;
        in.ct_live_run = true;
        in.cal_offset_c = (mode & 256u) ? 30.0f : 0.0f;
        if (mode & 16u) { peers[0] = in.measurement_c; peers[1] = in.measurement_c - 160.0f; in.peer_c = peers; in.peer_ok = pok; in.peer_count = 2; in.peer_index_self = 0; }
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

static void test_pause_allowance(void)
{
    TEST_CHECK(pa_go(1u) == 60, "pause allowance: without it a zone at its rail 100 C under its setpoint trips guard 4 at the unchanged tick (60)");
    TEST_CHECK(pa_go(0u) == -1, "pause allowance: armed by a resume, a zone at its rail with current that was 20 C hotter before the pause does not trip");
    TEST_CHECK(pa_go(2u) >= 0, "pause allowance: a proven sensor that shows no current at the rail (a dead element) still trips");
    TEST_CHECK(pa_go(4u) >= 0, "pause allowance: a reading that falls 25 C under its first reading after the resume loses the allowance");
    TEST_CHECK(pa_go(8u) == -1, "pause allowance: a zone 1 C under its pre-pause reading and still outside the band keeps it after the first 20 minutes");
    TEST_CHECK(pa_go(512u) == 120, "pause allowance: a zone back at its pre-pause reading keeps it for the first 20 minutes (the sag follows a short pause) and has none left after that");
    { /* calibrated readings: the reference is one; and the 6 h are time since the resume, inside the band too */
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
        for (int off = -10; off <= 10; off += 20) {
            thermal_guard_state_t s; thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 200.0f; in.measurement_c = 200.0f; in.commanded_duty = 1.0f; in.cal_offset_c = (float)off;
            (void)thermal_guard_tick(&s, &cfg, &in);
            thermal_guard_restart_windows(&s);
            thermal_guard_pause_allowance(&s, 200.0f + (float)off + 8.0f); /* calibrated: 8 C hotter before the pause */
            for (int i = 0; i < 200; i++) (void)thermal_guard_tick(&s, &cfg, &in);
            TEST_CHECK(s.g4r_left_s > 0.0f && s.g4r_left_s < 21600.0f - 1900.0f, "pause allowance: 8 C under the calibrated reference it stays, and its time runs inside the band");
            in.measurement_c = 206.0f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            TEST_CHECK(s.g4r_left_s == 0.0f, "pause allowance: 2 C under the calibrated reference it is spent, inside the band too");
        }
    }
    TEST_CHECK(pa_go(256u) == -1, "pause allowance: with a calibration offset of +30 C the recovery floor and the reading both are calibrated: 20 C under the calibrated reference, no trip");
    TEST_CHECK(pa_go(16u) >= 0, "pause allowance: a valid peer far below makes this zone the odd one out: it trips");
    TEST_CHECK(pa_go(32u) == -1, "pause allowance: with no current sensor the rail alone decides (the documented no-sensor behaviour)");
    TEST_CHECK(pa_go(64u) == 60, "pause allowance: a zone that lost 90 C in the pause (over the 70 C limit) arms nothing");
    TEST_CHECK(pa_go(128u) >= 0, "pause allowance: the floor follows the highest reading since the resume: a zone that climbed to 215 and fell to 185 is no longer recovering");
    { /* a NaN reading: the allowance is neither spent nor refreshed */
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
        thermal_guard_state_t s; thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 200.0f; in.measurement_c = 200.0f; in.commanded_duty = 1.0f;
        (void)thermal_guard_tick(&s, &cfg, &in);
        thermal_guard_restart_windows(&s);
        thermal_guard_pause_allowance(&s, 220.0f);
        in.setpoint_c = 300.0f; (void)thermal_guard_tick(&s, &cfg, &in); /* first reading after the resume */
        TEST_CHECK(s.g4r_left_s > 0.0f, "pause allowance: armed and live after the first reading");
        in.measurement_c = NAN;
        (void)thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.g4r_left_s > 0.0f, "pause allowance: a NaN reading does not end it");
    }
}

static void test_g4below(void)
{
    thermal_guard_trip_t r = THERMAL_GUARD_TRIP_NONE;
    const float rise6 = 6.02f / 54.0f, rise59 = 5.9f / 54.0f; /* the 60 s means at the two ends are 54 ticks apart */
    g4b_opt_t o = {.slope = 0.0f, .duty = 1.0f, .pre_duty = -1.0f, .healthy = true, .ticks = 130};
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: a dead element at the rail (no rise) still trips guard 4 at the unchanged tick (60)");
    o.slope = rise6;
    r = THERMAL_GUARD_TRIP_NONE;
    int t = g4b_go(&o, &r);
    TEST_CHECK(t < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4below: at the rail on every tick and a rise of 6.0 C restarts the drift clock (two periods, no drift trip)");
    o.low_tick = 30; o.low_kind = 0;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: one tick below 0.85 of the rail refuses the relief");
    o.low_kind = 1;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: one tick with the relay held off refuses the relief");
    o.low_tick = 0;
    o.slope = rise59;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: a rise of 5.9 C refuses the relief");
    o.slope = rise6; o.duty = 0.86f;
    t = g4b_go(&o, &r);
    TEST_CHECK(t < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4below: a duty just over 0.85 of the rail on every tick counts as at the rail");
    /* a lowered rail (duty_rail < 1): the test is against the rail, not against 1.0 */
    o.duty_rail = 0.5f; o.duty = 0.45f;
    t = g4b_go(&o, &r);
    TEST_CHECK(t < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4below: with the rail lowered to 0.5 a duty of 0.45 is at the rail and is relieved");
    o.duty = 0.40f;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: with the rail lowered to 0.5 a duty of 0.40 is not at the rail and gets no relief");
    /* a NaN reading on one tick refuses the relief (the period restarts) */
    o.duty_rail = 0.0f; o.duty = 1.0f; o.low_tick = 30; o.low_kind = 2;
    t = g4b_go(&o, &r);
    TEST_CHECK(t >= 0, "g4below: a NaN reading on one tick refuses the relief (guard 4 or another guard ends the run)");
    o.low_tick = 0;
    /* the last in-band tick (the one before the exit) is not at the rail: no relief for the whole excursion even if the zone is at the rail afterwards */
    o.pre_duty = 0.3f;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: the zone was not at its rail on the tick before it left the band: no relief");
    o.pre_duty = -1.0f;
    /* the excursion began with the reading falling (a step down out of the band): no relief although the zone is at the rail and the reading then climbs 6 C per period */
    o.healthy = false;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: a reading that fell out of the band gets no relief, even at the rail with a 6 C rise");
    o.healthy = true;
    /* a resume (restart_windows) in the middle of a climbing period, then a flat reading: nothing from before the pause is carried into the first period after it */
    o.resume_tick = 30; o.slope = rise6;
    t = g4b_go(&o, &r);
    TEST_CHECK(t >= 0 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: after a resume the first period holds no pre-pause samples and no relief is granted until the zone is back in band");
    o.resume_tick = 0; o.slope = rise6;
    o.no_relief = true;
    TEST_CHECK(g4b_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4below: a hold timer frozen waiting on this zone with no bounded wait (g4_no_relief) refuses the relief");
    o.no_relief = false;
}

/* g4below H1 (second review): once relief is granted, a false-low step later in the excursion must end it for the rest of the excursion, wherever the step falls against a period
 * boundary. Setpoint 300, the reading climbs from 200 at the rail (relieved), optional step down at one tick, optional alternating noise. Returns the trip tick or -1. */
static int g4h1_go(float base, float slope, int step_tick, float step_c, float noise, int enter_tick, int ticks)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = base;
    in.measurement_c = base;
    in.commanded_duty = 1.0f;
    (void)thermal_guard_tick(&s, &cfg, &in);
    for (int i = 1; i <= ticks; i++) {
        float m = base + slope * (float)i + ((i & 1) ? noise : -noise);
        if (step_tick > 0 && i >= step_tick) m -= step_c;
        if (enter_tick > 0 && i == enter_tick) m = 290.0f; /* back into the band for one tick, at the rail */
        in.setpoint_c = 300.0f;
        in.measurement_c = m;
        in.commanded_duty = 1.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

static void test_g4below_h1(void)
{
    const float climb = 1.2f * 6.02f / 54.0f; /* a healthy climb a little over 6 C per period */
    TEST_CHECK(g4h1_go(200.0f, climb, 0, 0.0f, 0.0f, 0, 250) < 0, "g4below H1: a healthy relieved climb with no step never trips guard 4");
    TEST_CHECK(g4h1_go(200.0f, climb, 0, 0.0f, 1.0f, 0, 250) < 0, "g4below H1: a healthy noisy climb (1 C noise) keeps its relief");
    TEST_CHECK(g4h1_go(200.0f, climb, 0, 0.0f, 0.3f, 0, 250) < 0, "g4below H1: a healthy noisy climb (0.3 C noise) keeps its relief");
    /* a step on both sides of the first period boundary (tick 60), and in the first seconds after the exit */
    TEST_CHECK(g4h1_go(200.0f, climb, 59, 60.0f, 0.0f, 0, 250) == 60, "g4below H1: a 60 C false-low step at tick 59 trips at tick 60");
    TEST_CHECK(g4h1_go(200.0f, climb, 61, 60.0f, 0.0f, 0, 250) == 120, "g4below H1: a 60 C false-low step at tick 61 (period 2 of a relieved excursion) trips at tick 120");
    TEST_CHECK(g4h1_go(200.0f, climb, 2, 60.0f, 0.0f, 0, 250) == 60, "g4below H1: a 60 C step in the first seconds after the exit trips at tick 60");
    /* the sweep: step time over two periods x three sizes: no escape, the trip comes by the end of the period holding the step */
    int escapes = 0;
    static const float sizes[3] = {200.0f, 60.0f, 30.0f};
    for (int k = 0; k < 3; k++) {
        for (int st = 1; st < 120; st++) {
            int t = g4h1_go(200.0f, climb, st, sizes[k], 0.0f, 0, 250);
            const int lim = st < 60 ? 60 : 120;
            if (t < 0 || t > lim) escapes++;
        }
    }
    TEST_CHECK(escapes == 0, "g4below H1: step time swept over two periods for 200, 60 and 30 C: no escape (each trips by the end of its period)");
    /* a zone hovering at the band edge with noise, then a step */
    TEST_CHECK(g4h1_go(275.0f, 0.0f, 0, 0.0f, 0.3f, 0, 250) < 0, "g4below H1: a zone hovering at the band edge with 0.3 C noise does not trip");
    { int t = g4h1_go(275.0f, 0.0f, 100, 60.0f, 0.3f, 0, 260); TEST_CHECK(t > 100 && t <= 170, "g4below H1: a 60 C step in a band-edge hover trips within one period of the step"); }
    /* re-entering the band clears the relief: the next exit is decided afresh (here by a fall) */
    { int t = g4h1_go(200.0f, climb, 40, 20.0f, 0.0f, 30, 250); TEST_CHECK(t > 30 && t <= 120, "g4below: back in the band then a fall out of it: no relief carried over"); }
}

/* g4below third review LOW-noise: the fall test needs G4_BELOW_FELL_TICKS (3) consecutive ticks more than 5 C under the 20 s average.
 * g4sw_go: one zone at its rail (guard 4 alone), setpoint always `lead` C above the TRUE (noise- and ripple-free) reading, which climbs `rate` C/min from 200 C; the in-band tick 0
 * precedes it. The reading = true + ripple + gaussian noise - a persistent step of `step_c` from tick `step_t` on. shape 0 sine, 1 sawtooth (amplitude `amp`, i.e. peak to peak 2 x amp, period `per` s).
 * Returns the tick of the guard 4 trip, or -1. dt = 1 s ticks (the executor's tick), `ticks` of them. */
typedef struct { uint32_t x; } g4sw_rng_t;
static float g4sw_gauss(g4sw_rng_t *r)
{
    float a = 0.0f;
    for (int k = 0; k < 12; k++) { r->x = r->x * 1664525u + 1013904223u; a += (float)(r->x >> 8) / 16777216.0f; }
    return a - 6.0f;
}
static int g4sw_go(float dt, float rate_c_per_min, float amp, float per, int shape, float noise, uint32_t seed, float step_c, int step_t, int ticks)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    g4sw_rng_t rng = {seed * 2654435761u + 12345u};
    in.dt_s = dt;
    in.setpoint_c = 200.0f;
    in.measurement_c = 200.0f;
    in.commanded_duty = 1.0f;
    (void)thermal_guard_tick(&s, &cfg, &in);
    for (int i = 1; i <= ticks; i++) {
        const float t = (float)i * dt;
        const float tru = 200.0f + rate_c_per_min * t / 60.0f;
        const float ph = t / per - floorf(t / per);
        const float rip = amp * (shape == 0 ? sinf(6.2831853f * ph) : (2.0f * ph - 1.0f));
        float m = tru + rip + noise * g4sw_gauss(&rng);
        if (step_c > 0.0f && i >= step_t) m -= step_c;
        in.setpoint_c = tru + 60.0f;
        in.measurement_c = m;
        in.commanded_duty = 1.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_DRIFT ? i : -2;
    }
    return -1;
}

static void test_g4below_persistence(void)
{
    const char *sv = getenv("KILN_G4_SWEEP_SEEDS");
    const int seeds = sv && atoi(sv) > 0 ? atoi(sv) : 20;
    const char *st = getenv("KILN_G4_SWEEP_STRIDE");
    const int stride = st && atoi(st) > 0 ? atoi(st) : 7;
    const bool verbose = getenv("KILN_G4_SWEEP_VERBOSE") != NULL;
    /* pins for the noise case: a single noisy tick, and two consecutive ones, keep the relief; three consecutive ticks more than 5 C under the average end it */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
        for (int n = 1; n <= 4; n++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.dt_s = 1.0f; in.setpoint_c = 200.0f; in.measurement_c = 200.0f; in.commanded_duty = 1.0f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            int trip = -1;
            for (int i = 1; i <= 1300 && trip < 0; i++) {
                const float tru = 200.0f + 1.0f * (float)i / 60.0f;
                float m = tru;
                if (i >= 300 && i < 300 + n) m -= 8.0f; /* n consecutive ticks 8 C low (more than 5 C under the average) */
                in.setpoint_c = tru + 60.0f; in.measurement_c = m; in.commanded_duty = 1.0f;
                if (thermal_guard_tick(&s, &cfg, &in)) trip = i;
            }
            if (n <= 2) TEST_CHECK(trip < 0, "g4below noise: one or two consecutive ticks more than 5 C under the average keep the relief (no trip in 1300 s)");
            else TEST_CHECK(trip == 600 || trip == 1200, "g4below noise: three consecutive ticks more than 5 C under the average end the relief for the excursion (the trip comes at the end of that period)");
        }
        /* the fall-threshold mutant (5 C -> 7 C) must be caught: a persistent 6 C step ends the relief, a persistent 4 C step does not */
        int t6 = g4sw_go(1.0f, 2.0f, 0.0f, 60.0f, 0, 0.0f, 1u, 6.0f, 300, 1300);
        int t4 = g4sw_go(1.0f, 2.0f, 0.0f, 60.0f, 0, 0.0f, 1u, 4.0f, 300, 1300);
        TEST_CHECK(t6 > 0, "g4below: a persistent 6 C false-low step (above the 5 C fall threshold) ends the relief (guard 4 trips at the end of the period)");
        TEST_CHECK(t4 < 0, "g4below: a persistent 4 C step (below the fall threshold) keeps the relief");
    }
    /* (a) healthy climbs with ripple and 1.0 C noise lose no relief in 2 h */
    {
        static const float rates[3] = {1.0f, 2.0f, 4.0f};
        static const float amps[2] = {4.0f, 5.0f};
        static const float pers[2] = {60.0f, 75.0f};
        int lost = 0, lost_saw5 = 0, runs = 0;
        for (int shape = 0; shape < 2; shape++)
            for (int pi = 0; pi < 2; pi++)
                for (int ai = 0; ai < 2; ai++)
                    for (int ri = 0; ri < 3; ri++) {
                        int cell = 0;
                        for (int sd = 1; sd <= seeds; sd++) {
                            runs++;
                            if (g4sw_go(1.0f, rates[ri], 0.5f * amps[ai], pers[pi], shape, 1.0f, (uint32_t)sd, 0.0f, 0, 7200) >= 0) { if (shape == 1 && ai == 1) lost_saw5++; else lost++; cell++; }
                        }
                        if (verbose && cell) printf("  (a) shape %d per %.0f p-p %.0f rate %.0f: %d of %d lose relief\n", shape, pers[pi], amps[ai], rates[ri], cell, seeds);
                    }
        if (verbose) printf("  (a) %d of %d runs lost relief within 2 h (%d of them 5 C p-p sawtooth)\n", lost + lost_saw5, runs, lost_saw5);
        TEST_CHECK(lost == 0, "g4below noise sweep (a): healthy climbs at 1, 2, 4 C/min with 1.0 C noise and 4 C peak-to-peak sine and sawtooth, and 5 C sine, ripple (60 and 75 s) lose no relief in 2 h");
        /* the measured residual (docs/sim/G4DRIFT_STUDY.md, 100 seeds): a 5 C peak-to-peak sawtooth edge is itself a 5 C false-low step; with 1.0 C noise 3 of 100 seeds at 1 C/min and 75 s lose relief at 3 ticks (76 of 2400 at 2 ticks) */
        TEST_CHECK(lost_saw5 <= 12 * seeds / 100 + 1, "g4below noise sweep (a): 5 C peak-to-peak sawtooth at 1.0 C noise keeps the relief in all but a few percent of the 2 h runs (measured residual, accepted)");
    }
    /* the largest persistent false-low step that still keeps the relief (verbose only: a measurement, printed per climb rate) */
    if (verbose) {
        static const float rates[5] = {0.5f, 1.0f, 2.0f, 4.0f, 8.0f};
        for (int ri = 0; ri < 5; ri++) {
            float big = 0.0f;
            for (float sz = 3.0f; sz <= 16.0f; sz += 0.25f)
                for (int stt = 1; stt <= 1200; stt += 3) {
                    const int t = g4sw_go(1.0f, rates[ri], 0.0f, 60.0f, 0, 0.0f, 1u, sz, stt, 1300);
                    const int lim = (stt <= 600 ? 600 : 1200) + 2;
                    if (t < 0 || t > lim) { if (sz > big) big = sz; break; }
                }
            printf("  largest persistent false-low step that keeps the relief at %.1f C/min: %.2f C\n", (double)rates[ri], (double)big);
        }
    }
    /* (b) every false-low step of 10 C or more trips by the end of the period holding it */
    {
        static const float rates[5] = {0.5f, 1.0f, 2.0f, 4.0f, 8.0f};
        static const float sizes[5] = {10.0f, 15.0f, 20.0f, 60.0f, 200.0f};
        int esc = 0, runs = 0;
        for (int ri = 0; ri < 5; ri++)
            for (int zi = 0; zi < 5; zi++)
                for (int stt = 1; stt <= 1200; stt++) {
                    if (stt % stride != 1 % stride && !((stt >= 595 && stt <= 603) || stt >= 1195)) continue; /* every stride-th step time, and always the last ticks of each period (the steps that land there are the hard ones) */
                    runs++;
                    const int t = g4sw_go(1.0f, rates[ri], 0.0f, 60.0f, 0, 0.0f, 1u, sizes[zi], stt, 1300);
                    const int lim = (stt <= 600 ? 600 : 1200) + 2; /* by the end of its period, plus the two ticks it takes the fall to be confirmed (G4_BELOW_FELL_TICKS - 1) */
                    if (t < 0 || t > lim) { esc++; if (verbose) printf("  (b) escape: rate %.1f step %.0f at %d s: trip %d\n", rates[ri], sizes[zi], stt, t); }
                }
        if (verbose) printf("  (b) %d escapes of %d runs\n", esc, runs);
        TEST_CHECK(esc == 0, "g4below sweep (b): a false-low step of 10 C or more at any step time over two periods and climb rates 0.5 to 8 C/min trips by the end of its period");
    }
}

/* g4ct: above the band with the heat off, the three classes of zone (owner decision 2026-12-21; third review: HIGH-1 run-level proof below the band, MED-1 settle time, MED-2 last-stretch evidence).
 * One zone, guard 4 alone, setpoint 300 C, the reading 100 C above it rising by `slope` per 10 s of time (a window of 600 s rises 54 x slope at 10 s ticks); natural cooling 3 C/min,
 * so the fall rule needs 7.5 C per window. `dt` is the tick length (10 s default); the trip is returned as a TICK number, so a dt of 1 s needs the caller to divide.
 * ct_veto models the executor's latch (veto_ticks: true up to that tick and then false: guard3_ct_apply drops it GUARD3_VETO_EXPIRE_S = 30 s into relay-on time without current). */
typedef struct {
    bool ev;              /* ct_evidence on every tick */
    bool live_run;        /* ct_live_run (the sensor showed on-current this run) */
    bool live_stretch;    /* ct_live_stretch (it showed on-current in the most recent relay-on stretch) */
    bool veto;            /* ct_veto at all */
    int veto_ticks;       /* > 0: ct_veto true only up to this tick (the 30 s latch expiry), 0 = every tick */
    float cur;            /* ct_current_a on every tick */
    int ev_off_tick;      /* one tick on which the sensor is not usable (stale), 0 = none */
    int cur_on_tick;      /* one tick on which the current reads 5 A, 0 = none */
    int leftover_ticks;   /* the current reads 5 A on ticks 1..leftover_ticks (what is left of the heat just cut), 0 = none */
    float slope, slope2;  /* rise per 10 s; slope2 from the second window on when slope2 >= 0 (-1 = same) */
    bool below;           /* below-band at-rail variant: setpoint 300 climbing from 200 at duty 1.0 (the g4below relief) */
    bool alt;             /* strictly alternating windows: a rising window (slope), a flat window, a rising window ... */
    float dt;             /* tick length, 0 = 10 s */
    int ticks;
} g4ct_opt_t;

static int g4ct_go(const g4ct_opt_t *o, thermal_guard_trip_t *reason)
{
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .runaway_margin_c = 1e9f, .runaway_rate_c_per_min = 1e9f, .progress_window_s = 1.0e9f, .frozen_window_s = 1.0e9f};
    thermal_guard_state_t s;
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    const float dt = o->dt > 0.0f ? o->dt : 10.0f;
    const int win = (int)(600.0f / dt); /* ticks per window */
    in.dt_s = dt;
    in.setpoint_c = o->below ? 200.0f : 300.0f;
    in.measurement_c = in.setpoint_c;
    in.commanded_duty = o->below ? 1.0f : 0.5f;
    in.ct_weld_threshold_a = 3.0f;
    in.ct_evidence = o->ev;
    in.ct_veto = o->veto;
    in.ct_live_run = o->live_run;
    in.ct_live_stretch = o->live_stretch;
    in.ct_current_a = o->cur;
    (void)thermal_guard_tick(&s, &cfg, &in); /* settled, in band */
    float t = o->below ? 200.0f : 400.0f;
    for (int i = 1; i <= o->ticks; i++) {
        in.setpoint_c = 300.0f;
        in.measurement_c = t;
        in.commanded_duty = o->below ? 1.0f : 0.0f;
        in.natural_cool_rate_c_per_min = 3.0f;
        in.ct_evidence = o->ev && i != o->ev_off_tick;
        in.ct_veto = o->veto && (o->veto_ticks == 0 || i <= o->veto_ticks);
        in.ct_live_run = o->live_run;
        in.ct_live_stretch = o->live_stretch;
        in.ct_current_a = (i == o->cur_on_tick || i <= o->leftover_ticks) ? 5.0f : o->cur;
        if (thermal_guard_tick(&s, &cfg, &in)) {
            if (reason) *reason = s.reason;
            return i;
        }
        t += (o->alt ? (((i - 1) / win) % 2 == 0 ? o->slope : 0.0f) : ((o->slope2 >= 0.0f && i >= win) ? o->slope2 : o->slope)) * (dt / 10.0f);
    }
    return -1;
}

static void test_g4ct(void)
{
    thermal_guard_trip_t r = THERMAL_GUARD_TRIP_NONE;
    g4ct_opt_t o = {.slope = 0.05f, .slope2 = -1.0f, .ticks = 400};
    /* no proven-live sensor: the first rising window passes, a second rising window at least half as steep trips (10 minutes later than dev's 60) */
    TEST_CHECK(g4ct_go(&o, &r) == 120 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct class without a proven-live sensor: a first rising window passes, the second rising window trips at tick 120");
    o.slope2 = 0.0f;
    TEST_CHECK(g4ct_go(&o, &r) == 180 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct class without a proven-live sensor: a rise then a flat window passes once (the peak of the catch-up), the next flat window trips at tick 180");
    o.slope2 = -1.0f;
    o.ev = true; o.live_run = true; o.live_stretch = false; o.veto = true;
    TEST_CHECK(g4ct_go(&o, &r) == 120 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct MED-2: a sensor that did not read on-current in the last relay-on stretch counts as no sensor (tick 120, not the live-sensor 180), whatever the run-level proof or ct_veto say");
    /* proven-live sensor (last stretch showed current) under the threshold on every settled tick: two windows of grace */
    o.live_stretch = true;
    TEST_CHECK(g4ct_go(&o, &r) == 180 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct class proven-live sensor reading no current: two windows of grace, the trip at tick 180");
    o.veto = false;
    TEST_CHECK(g4ct_go(&o, &r) == 180 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct the grace does not need ct_veto (the executor's 30 s latch is not the evidence)");
    /* a sensor that showed current on any settled tick: no grace at all, dev's tick 60 */
    o.cur_on_tick = 30;
    TEST_CHECK(g4ct_go(&o, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct class sensor showing current (one tick of 5 A in the window): no grace, dev's tick 60");
    o.cur_on_tick = 0; o.cur = 5.0f;
    { const int tw = g4ct_go(&o, &r);
      TEST_CHECK(tw > 0 && tw <= 60, "g4ct class sensor showing current on every tick (a welded relay): no grace, a trip no later than dev's tick 60 (guard 3's current path may be first)"); }
    /* a stale tick inside the first window: that window falls into the no-proven-sensor class, then the live-sensor grace applies (1 rise window class U, 2 windows class L) */
    o.cur = 0.0f; o.ev_off_tick = 30;
    TEST_CHECK(g4ct_go(&o, &r) == 240 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct a stale tick in the first window: that window is judged without the sensor, the next two with it (trip at tick 240)");
    o.ev_off_tick = 0;
    /* a zone without a sensor: strictly alternating rising and flat windows above the band pass forever (today's behaviour, KNOWN_ISSUES); a rise passes, the flat window after it passes once */
    { g4ct_opt_t al = {.slope = 0.05f, .slope2 = -1.0f, .alt = true, .ticks = 1200};
      TEST_CHECK(g4ct_go(&al, &r) < 0, "g4ct (known limit): with no sensor, strictly alternating rising and flat windows above the band never trip (20 windows)"); }
    /* MED-1: current left over from the heat just cut (the CT decays over a few seconds) is not a showing-current tick while the window is younger than GUARD3_CT_WAIT_S */
    for (int k = 0; k < 4; k++) {
        const float dts[4] = {1.0f, 1.0f, 10.0f, 10.0f};
        const int left[4] = {3, 10, 1, 2};
        o.dt = dts[k]; o.leftover_ticks = left[k]; o.slope = 0.05f; o.ticks = (int)(2400.0f / dts[k]);
        const int tr = g4ct_go(&o, &r);
        TEST_CHECK(tr > 0 && (float)tr * dts[k] == 1800.0f && r == THERMAL_GUARD_TRIP_DRIFT,
                   "g4ct MED-1: current left over from the heat cut (3 s and 10 s at 1 s ticks, 10 s and 20 s at 10 s ticks) neither clears the proof nor counts: the live class trips at 1800 s, not 600 s");
    }
    o.dt = 1.0f; o.leftover_ticks = 40; o.ticks = 2400; /* current persisting past the wait: a real weld, no grace */
    { const int tr = g4ct_go(&o, &r);
      TEST_CHECK(tr > 0 && tr <= 600 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct MED-1: current persisting 40 s (past GUARD3_CT_WAIT_S) is a showing-current window: no grace, a trip within 600 s"); }
    o.dt = 0.0f; o.leftover_ticks = 0; o.ticks = 400;
    /* HIGH-1 and M3 below the band at the rail. The executor's ct_veto latch is dropped 30 s (3 ticks) into relay-on time without current: the rule must not depend on it. */
    g4ct_opt_t b = {.slope = 6.02f / 54.0f, .slope2 = -1.0f, .below = true, .ticks = 400};
    TEST_CHECK(g4ct_go(&b, &r) < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4ct (control) no current sensor: the g4below relief is granted (as in commit 1)");
    b.ev = true; b.live_run = true; b.live_stretch = true; b.veto = true; b.veto_ticks = 3; b.cur = 0.0f;
    TEST_CHECK(g4ct_go(&b, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct HIGH-1: dead element, live sensor, ct_veto dropped 30 s into the excursion (the executor's real latch): no current in the period, no relief, a trip at 60");
    b.veto = false; b.veto_ticks = 0;
    TEST_CHECK(g4ct_go(&b, &r) == 60 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct HIGH-1: the same with ct_veto never set: still a trip at 60 (the rule reads the run-level proof)");
    b.cur = 14.0f; b.veto = true; b.veto_ticks = 0;
    TEST_CHECK(g4ct_go(&b, &r) < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4ct HIGH-1: a healthy element with a live sensor (14 A on every tick) keeps the relief");
    b.cur = 0.0f; b.cur_on_tick = 20;
    TEST_CHECK(g4ct_go(&b, &r) == 120 && r == THERMAL_GUARD_TRIP_DRIFT, "g4ct M3: the sensor shows current on one tick of the first period: that period is relieved (no trip at 60), the next period without current is refused (trip at 120)");
    b.cur_on_tick = 0; b.live_run = false;
    TEST_CHECK(g4ct_go(&b, &r) < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4ct M3: a sensor never proven live this run does not refuse the relief");
    b.live_run = true; b.ev = false;
    TEST_CHECK(g4ct_go(&b, &r) < 0 || r != THERMAL_GUARD_TRIP_DRIFT, "g4ct M3: a sensor that is not usable (stale link) the whole period gives no evidence either way: the relief is kept");
}

/* g1ct (G1SLOW study, docs/sim/G1SLOW_STUDY.md): a window at the rail whose element carried current (fresh, calibrated CT at or above the absolute threshold for at least
 * half of the window's duty seconds) AND that has a valid comparable peer zone within 35 C is a weak kiln, not a failed element: guard 1 does not trip it. Narrowed by three
 * gates: the zone's reading is at least 600 C (G-T), not falling over the window (G-F: least-squares slope at least -0.5 C/min), and no valid comparable peer reads 8 C or more above its OWN
 * setpoint (G-P). Any missing piece trips as before. */
typedef struct {
    bool ct_evidence;      /* the zone has a usable CT this run */
    float cur_a;           /* current while the element is on */
    int ct_ticks;          /* the current is present on ticks 1..ct_ticks, zero after (an element that died mid-window) */
    int ct_from;           /* the current is present from this tick on (1 = from the start) */
    int duty_off_from, duty_off_to; /* commanded duty is 0 on ticks duty_off_from..duty_off_to (the window deactivates), 0 = never */
    int npeer;             /* peers handed to the guard (self is slot 0) */
    float peer1_c, peer2_c;
    bool peer1_ok;
    bool peer1_on_off;
    float duty;
    float meas_c;          /* this zone's reading at the window start */
    float fall_per_tick;   /* reading change per tick (negative = falling) */
    int fall_from;         /* the fall starts after this tick (0 = from the start) */
    bool have_sp;          /* hand the peers' setpoints to the guard */
    float peer1_sp, peer2_sp;
    float thr_g4, thr_weld;
    bool peers_low;        /* NOCTHOT H1: the executor says the peers are throttling (thermal_guard_input_t.g1_peers_low) */
    bool alone;            /* TCTWO-ALONE: the executor says this zone is the last one with a working thermocouple (thermal_guard_input_t.g1_alone_ok) */
    bool no_ct;            /* NOCTHOT: the executor says this zone never delivered a usable current sample (thermal_guard_input_t.g1_no_ct) */
} g1ct_opt_t;

static g1ct_opt_t g1ct_base(void)
{
    g1ct_opt_t b = {.ct_evidence = true, .cur_a = 14.0f, .ct_ticks = 100000, .ct_from = 1, .npeer = 3, .peer1_c = 720.0f, .peer2_c = 1100.0f, .peer1_ok = true, .duty = 1.0f, .meas_c = 700.0f,
                    .have_sp = true, .peer1_sp = 740.0f, .peer2_sp = 1100.0f, .thr_g4 = 1.5f, .thr_weld = 5.0f};
    return b;
}

static int g1ct_go(const g1ct_opt_t *o, int nticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f, .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    float peers[3] = {o->meas_c, o->peer1_c, o->peer2_c};
    float peer_sp[3] = {1200.0f, o->peer1_sp, o->peer2_sp};
    bool ok[3] = {true, o->peer1_ok, true};
    bool onoff[3] = {false, o->peer1_on_off, false};
    in.setpoint_c = 1200.0f;
    in.dt_s = 1.0f;
    in.peer_c = peers;
    in.peer_ok = ok;
    in.peer_is_on_off = onoff;
    in.peer_setpoint_c = o->have_sp ? peer_sp : NULL;
    in.peer_count = (uint8_t)o->npeer;
    in.peer_index_self = 0;
    in.ct_g4_threshold_a = o->thr_g4;
    in.ct_weld_threshold_a = o->thr_weld;
    for (int i = 1; i <= nticks; i++) {
        in.measurement_c = o->meas_c + o->fall_per_tick * (float)(i > o->fall_from ? i - o->fall_from : 0);
        peers[0] = in.measurement_c;
        in.commanded_duty = (o->duty_off_from > 0 && i >= o->duty_off_from && i <= o->duty_off_to) ? 0.0f : o->duty;
        in.ct_evidence = o->ct_evidence;
        in.g1_no_ct = o->no_ct;
        in.g1_peers_low = o->peers_low;
        in.g1_alone_ok = o->alone;
        in.ct_current_a = (i <= o->ct_ticks && i >= o->ct_from) ? o->cur_a : 0.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED ? i : -2;
    }
    return -1;
}

static void test_g1ct(void)
{
    const g1ct_opt_t base = g1ct_base();
    g1ct_opt_t o = base;
    /* TCTWO-ALONE: the executor says this zone is the last one with a working thermocouple and its own history is a kiln near its limit (g1_alone_ok): that stands in for the peer, the other clauses stay */
    {
        o = base; o.npeer = 1;
        TEST_CHECK(g1ct_go(&o, 400) > 0, "alone control: no peer and no alone verdict: guard 1 trips");
        o.alone = true;
        TEST_CHECK(g1ct_go(&o, 400) == -1, "alone: a live element at the rail, no peer, the executor's alone verdict: a weak kiln, no trip");
        o.cur_a = 0.0f;
        TEST_CHECK(g1ct_go(&o, 400) > 0, "alone: no element current (dead element) still trips");
        o = base; o.npeer = 1; o.alone = true; o.ct_evidence = false;
        TEST_CHECK(g1ct_go(&o, 400) > 0, "alone: no usable current sensor still trips");
        o = base; o.npeer = 1; o.alone = true; o.meas_c = 500.0f;
        TEST_CHECK(g1ct_go(&o, 400) > 0, "alone: under 600 C (a thermocouple pulled out at the start) never gets the relief");
        o = base; o.npeer = 1; o.alone = true; o.fall_per_tick = -0.2f;
        TEST_CHECK(g1ct_go(&o, 400) > 0, "alone: a reading that falls over the window still trips");
        o = base;
    }
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct: element current present for the whole window and a peer within 35 C: a stalled zone at the rail is a weak kiln, no guard 1 trip");
    o = base; o.ct_evidence = false;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: a zone with no usable current sensor keeps today's guard 1 (trips)");
    o = base; o.cur_a = 0.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: no element current (dead element, open relay, K4 open): guard 1 trips");
    o = base; o.cur_a = 1.4f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: current just under the absolute 1.5 A threshold is no evidence");
    o = base; o.cur_a = 1.5f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct: current at the absolute threshold counts as alive");
    o = base; o.ct_ticks = 10;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: current for under half of the window (the element died mid-window): trips");
    o = base; o.npeer = 1;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: no peer zone (single zone kiln): no corroboration, trips");
    o = base; o.peer1_c = 800.0f; o.peer2_c = 1100.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: every peer more than 35 C away (a lone low reading, a slipped thermocouple): trips");
    o = base; o.peer1_c = 735.0f; o.peer1_sp = 760.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct: a peer exactly 35 C away corroborates");
    o = base; o.peer1_c = 735.1f; o.peer1_sp = 760.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: a peer 35.1 C away does not");
    o = base; o.peer1_ok = false;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: an invalid peer reading does not corroborate");
    o = base; o.peer1_on_off = true;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct: an on/off peer is not comparable and does not corroborate");
    /* G1PEER (G1SLOW_STUDY.md section 12): a reading between two valid peers is corroborated when the nearer is within 50 C (meas 700, so peers 640 / 740 are 60 and 40 away) */
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 740.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct between: a zone between a laggard 60 C below and a leader 40 C above (both over 35 C) is relieved");
    o = base; o.peer1_c = 650.0f; o.peer1_sp = 650.0f; o.peer2_c = 750.0f; o.peer2_sp = 750.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct between: the nearer peer exactly 50 C away still counts");
    o = base; o.peer1_c = 649.9f; o.peer1_sp = 650.0f; o.peer2_c = 750.1f; o.peer2_sp = 760.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: both peers 50.1 C or more away is not relieved");
    o = base; o.peer1_c = 750.0f; o.peer1_sp = 760.0f; o.peer2_c = 800.0f; o.peer2_sp = 800.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: a zone below both peers and 50 C or more from the nearest is not relieved");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 650.0f; o.peer2_sp = 650.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: a zone above both peers and 50 C or more from the nearest is not relieved");
    o = base; o.peer1_c = 750.0f; o.peer1_sp = 750.0f; o.peer2_c = 800.0f; o.peer2_sp = 800.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: a zone below both peers (nearest exactly 50 C) is not between them, not relieved");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 740.0f; o.peer1_on_off = true;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: an on/off peer is not one of the two");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 740.0f; o.peer1_ok = false;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: an invalid or ride-through peer (peer_ok false) is not one of the two");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 740.0f; o.npeer = 2;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: a single peer is never a pair");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 700.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: G-P still applies (the leader 40 C over its own setpoint)");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 740.0f; o.cur_a = 0.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: without element current there is no relief at all");
    /* ordering of the between path against the other gates: G-T and G-F still decide first */
    o = base; o.meas_c = 590.0f; o.peer1_c = 540.0f; o.peer1_sp = 540.0f; o.peer2_c = 640.0f; o.peer2_sp = 640.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: a reading under 600 C between two peers (nearer 50 C) is not relieved (G-T first)");
    o = base; o.peer1_c = 640.0f; o.peer1_sp = 640.0f; o.peer2_c = 740.0f; o.peer2_sp = 740.0f; o.fall_per_tick = -0.01f; /* -0.6 C/min */
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct between: a falling reading (-0.6 C/min) between two peers is not relieved (G-F first)");
    o = base; o.peer1_c = 1100.0f; o.peer1_sp = 1100.0f; o.peer2_c = 710.0f; o.peer2_sp = 740.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct: any one of the peers may corroborate");
    o = base; o.duty = 0.5f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct: below the rail guard 1 does not judge at all (unchanged)");

    /* G-T: no relief below 600 C (a thermocouple pulled out at the start reads ambient) */
    o = base; o.meas_c = 599.0f; o.peer1_c = 610.0f; o.peer1_sp = 640.0f; o.peer2_c = 1100.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct G-T: a reading of 599 C gets no relief");
    o = base; o.meas_c = 600.0f; o.peer1_c = 610.0f; o.peer1_sp = 640.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-T: a reading of exactly 600 C is relieved");
    /* G-F: not falling over the window (least-squares slope at least -0.5 C/min) */
    o = base; o.fall_per_tick = -0.005f; /* -0.3 C/min */
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-F: a window slope of -0.3 C/min (the measured grid ripple is down to -0.37) is still relieved");
    o = base; o.fall_per_tick = -0.01f;  /* -0.6 C/min */
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct G-F: a window slope of -0.6 C/min (a reading that is falling) is not relieved");
    /* the slope sums belong to ONE window: window 1 flat (relieved), window 2 falling at -0.72 C/min must still be denied and trip */
    o = base; o.fall_per_tick = -0.012f; o.fall_from = 30;
    {
        const int t = g1ct_go(&o, 200);
        TEST_CHECK(t > 0 && t <= 75, "g1ct G-F: a falling second window is judged on its own samples (the slope sums restart with the window)");
    }
    /* G-P: a peer reading 8 C above its OWN setpoint is over-fired */
    o = base; o.peer1_c = 720.0f; o.peer1_sp = 712.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct G-P: a peer 8 C over its own setpoint denies the relief");
    o = base; o.peer1_c = 720.0f; o.peer1_sp = 712.1f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-P: a peer 7.9 C over its own setpoint does not");
    o = base; o.peer1_c = 720.0f; o.peer1_sp = 740.0f; o.peer2_c = 1100.0f; o.peer2_sp = 1000.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct G-P: a peer far over its setpoint denies even when it is not the corroborating one");
    o = base; o.peer1_c = 1100.0f; o.peer1_sp = 700.0f; o.peer1_on_off = true; o.peer2_c = 710.0f; o.peer2_sp = 720.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-P: an on/off peer over its setpoint is not comparable and does not deny");
    o = base; o.peer1_c = 1100.0f; o.peer1_sp = 700.0f; o.peer1_ok = false; o.peer2_c = 710.0f; o.peer2_sp = 720.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-P: an invalid (or ride-through) peer over its setpoint does not deny");
    o = base; o.have_sp = false; o.peer1_c = 720.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-P: peers' setpoints not supplied: no denial (unchanged behaviour)");
    o = base; o.peer1_sp = 0.0f; o.peer1_c = 720.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "g1ct G-P: a peer setpoint of 0 (not yet written) is unknown, no denial");

    /* L2: no absolute floor supplied means no relief, even when the weld threshold (possibly a ratio of a stored normal current) is below the current */
    o = base; o.thr_g4 = 0.0f; o.thr_weld = 5.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct L2: ct_g4_threshold_a not supplied (0): no relief, the weld threshold is not a fallback");
    o = base; o.thr_g4 = NAN; o.thr_weld = 5.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "g1ct L2: ct_g4_threshold_a NaN: no relief");

    /* MED-3: the CT seconds belong to ONE window. Current in window 1 only (30 s windows): window 1 is relieved, window 2 has none and trips. */
    o = base; o.ct_ticks = 30;
    {
        const int t = g1ct_go(&o, 200);
        TEST_CHECK(t > 0 && t <= 90, "g1ct MED-3: current in window 1 only: the relief does not carry over, guard 1 trips by window 2 or 3");
    }
    /* the window restarts after the duty dropped below the minimum: the old window's seconds are not carried into the new one */
    o = base; o.ct_ticks = 20; o.duty_off_from = 21; o.duty_off_to = 30;
    {
        const int t = g1ct_go(&o, 200);
        TEST_CHECK(t > 0 && t <= 75, "g1ct MED-3: a window restarted after a duty gap starts with zero CT seconds (trips in the first new window)");
    }
    /* NOCTHOT (docs/sim/NOCTHOT_STUDY.md): a zone that never delivered a current sample skips only the current clause; every other clause (600 C, not falling, peers, G-P, the window at the rail) stays. */
    o = base; o.ct_evidence = false; o.cur_a = 0.0f; o.no_ct = true;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "NOCTHOT: a never-sampled zone at the rail with a peer within 35 C is relieved without a current reading");
    o.no_ct = false;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT control: the same zone without the flag trips (today's rule)");
    o = base; o.ct_evidence = true; o.cur_a = 0.0f; o.no_ct = false;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT: a zone whose sensor delivered samples (0 A, a dead element) keeps the fault");
    o = base; o.ct_evidence = false; o.no_ct = true; o.meas_c = 599.0f; o.peer1_c = 610.0f; o.peer1_sp = 620.0f; o.peer2_c = 650.0f; o.peer2_sp = 650.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT: the 600 C floor stays (599 C trips)");
    o.meas_c = 600.0f;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "NOCTHOT: exactly 600 C is relieved");
    o = base; o.ct_evidence = false; o.no_ct = true; o.fall_per_tick = -0.01f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT: a falling window (-0.6 C/min) stays a fault");
    o = base; o.ct_evidence = false; o.no_ct = true; o.npeer = 1;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT: no peer (a one-zone kiln) is not corroborated here, the plateau end decides");
    o = base; o.ct_evidence = false; o.no_ct = true; o.peer1_c = 735.1f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT: peers more than 35 C away (and 50 C from the nearer): no relief");
    o = base; o.ct_evidence = false; o.no_ct = true; o.peer1_c = 720.0f; o.peer1_sp = 712.0f;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT: a peer 8 C over its own setpoint denies the relief (G-P)");
    /* NOCTHOT H1: the relief only holds while the kiln is near its limit: peers throttling (g1_peers_low) refuse it, with or without the current clause */
    o = base; o.ct_evidence = false; o.cur_a = 0.0f; o.no_ct = true; o.peers_low = true;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT H1: a never-sampled zone with throttling peers is not relieved (a low-reading thermocouple makes its zone run alone)");
    o.peers_low = false;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "NOCTHOT H1 control: the same zone with the peers at full power is relieved (a whole weak kiln)");
    o = base; o.peers_low = true;
    TEST_CHECK(g1ct_go(&o, 200) > 0, "NOCTHOT H1: a zone WITH a current sensor reading on-current and throttling peers is not relieved either (the same hole on dev)");
    o.peers_low = false;
    TEST_CHECK(g1ct_go(&o, 200) == -1, "NOCTHOT H1 control: a zone with a current sensor and peers at full power is relieved as before");
}

/* G3PLANRISE: a zone without a stored model (full_power_rate 0), a real setpoint and a neighbour that follows the plan may rise as much as the plan asked while its heat is
 * off (margin: delta - plan rise > margin; rate: span rate > rate + plan rise / elapsed minutes). Each tick adds at most 300 C/h of setpoint rise; a frozen or falling
 * setpoint adds nothing; a window restart starts at zero. Every variant below is one dimension of the gate, so removing a piece of the rule fails exactly one row. */
#define G3PR_OTHER_TRIP 100000 /* another guard tripped: neither "no trip" (negative) nor a guard 3 trip in the expected range */
typedef struct { float sp_step_c; float sp_per_tick_c; float read_per_tick_c; bool nb; bool nosp; float fpr; int restart_at; int ticks; bool margin_path; } g3pr_case_t;
static int g3pr_run(const g3pr_case_t *c)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .off_settle_s = 30.0f,
                               .runaway_rate_c_per_min = c->margin_path ? 1.0e9f : 1.0f, .runaway_margin_c = c->margin_path ? 20.0f : 5000.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 400.0f;
    in.measurement_c = 400.0f; /* on the setpoint: 300 C below it guard 4 latches at tick 118 and every later "no trip" would prove nothing */
    in.commanded_duty = 0.0f;
    in.g3_neighbours = c->nb;
    in.no_setpoint = c->nosp;
    in.full_power_rate_c_per_min = c->fpr;
    for (int i = 0; i < c->ticks; i++) {
        if (i == 5) in.setpoint_c += c->sp_step_c;
        in.setpoint_c += c->sp_per_tick_c;
        in.measurement_c += c->read_per_tick_c;
        in.commanded_duty = (c->restart_at > 0 && i == c->restart_at) ? 0.5f : 0.0f; /* one heat-on tick ends the window */
        if (c->restart_at > 0 && i == c->restart_at) in.setpoint_c = 400.0f, in.sp_cooling = false;
        if (c->restart_at > 0 && i == c->restart_at) in.measurement_c -= 0.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_RUNAWAY ? i : G3PR_OTHER_TRIP;
    }
    return -1;
}

static void test_g3planrise(void)
{
    TEST_SECTION("G3PLANRISE: guard 3 allows a zone without a model the plan's own rise (capped 300 C/h a tick)");
    /* margin path: plan 150 C/h = 0.4167 C a tick, reading plan + 0.2 C a tick: excess 0.2 C a tick, the 20 C margin is 100 ticks over the plan, 33 ticks without it */
    g3pr_case_t m = {.sp_per_tick_c = 150.0f / 360.0f, .read_per_tick_c = 150.0f / 360.0f + 0.2f, .nb = true, .ticks = 90, .margin_path = true};
    TEST_CHECK(g3pr_run(&m) < 0, "G3PLANRISE margin: no model, plan 150 C/h, reading 18 C over the plan rise: no trip");
    m.ticks = 140;
    { const int t = g3pr_run(&m); TEST_CHECK(t >= 95 && t <= 110, "G3PLANRISE margin: the same zone trips once it is 20 C over the plan (about tick 100)"); }
    m.ticks = 90;
    { g3pr_case_t c = m; c.fpr = 0.5f; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < 45, "G3PLANRISE margin: a zone WITH a model gets no allowance (trips by tick 45)"); }
    { g3pr_case_t c = m; c.nosp = true; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < 45, "G3PLANRISE margin: no_setpoint gets no allowance"); }
    { g3pr_case_t c = m; c.nb = false; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < 45, "G3PLANRISE margin: no neighbour (one-zone kiln) gets no allowance"); }
    { g3pr_case_t c = m; c.sp_per_tick_c = 0.0f; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < 45, "G3PLANRISE margin: a frozen setpoint gives no allowance"); }
    { g3pr_case_t c = m; c.sp_per_tick_c = -150.0f / 360.0f; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < 45, "G3PLANRISE margin: a falling setpoint gives no allowance"); }
    { g3pr_case_t c = m; c.sp_per_tick_c = 0.0f; c.sp_step_c = 200.0f; c.ticks = 140; const int t = g3pr_run(&c);
      TEST_CHECK(t >= 0 && t < 45, "G3PLANRISE margin: a +200 C setpoint step adds at most one tick of 300 C/h (0.83 C), the margin is not opened"); }
    { g3pr_case_t c = m; c.sp_per_tick_c = 0.0f; c.read_per_tick_c = 0.6167f; c.restart_at = 60; c.ticks = 105; const int t = g3pr_run(&c);
      TEST_CHECK(t >= 0 && t < G3PR_OTHER_TRIP, "G3PLANRISE margin: control, the restart row trips on its own"); }
    { /* window restart: 60 ticks with the plan (allowance 25 C), one heat-on tick, then a frozen setpoint at the same excess rate: the new window starts at zero allowance (trip within 40 ticks of the restart) */
      g3pr_case_t c = m; c.restart_at = 60; c.ticks = 100; c.read_per_tick_c = 0.6167f;
      c.sp_per_tick_c = 0.4167f;
      thermal_guard_state_t s;
      thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .off_settle_s = 30.0f, .runaway_rate_c_per_min = 1.0e9f, .runaway_margin_c = 20.0f};
      thermal_guard_reset(&s);
      thermal_guard_input_t in = base_input();
      in.setpoint_c = 400.0f; in.measurement_c = 400.0f; in.g3_neighbours = true;
      int trip_at = -1;
      for (int i = 0; i < 160 && trip_at < 0; i++) {
          if (i < 55) { in.setpoint_c += 0.4167f; in.measurement_c += 0.6167f; in.commanded_duty = 0.0f; }
          else if (i == 55) { in.commanded_duty = 0.5f; }
          else { in.commanded_duty = 0.0f; in.measurement_c += 0.6167f; }
          if (thermal_guard_tick(&s, &cfg, &in)) trip_at = i;
      }
      TEST_CHECK(trip_at >= 55 && trip_at < 55 + 45, "G3PLANRISE margin: a window restart clears the allowance (frozen setpoint after the restart trips within 45 ticks)");
    }
    /* rate path: plan 60 C/h (1 C/min), reading 1.5 C/min: threshold 1 + 1 = 2 with the allowance, 1 without */
    g3pr_case_t r = {.sp_per_tick_c = 60.0f / 360.0f, .read_per_tick_c = 0.25f, .nb = true, .ticks = 220, .margin_path = false};
    TEST_CHECK(g3pr_run(&r) < 0, "G3PLANRISE rate: no model, plan 60 C/h, reading 1.5 C/min: no trip in 2200 s");
    { g3pr_case_t c = r; c.nb = false; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < G3PR_OTHER_TRIP, "G3PLANRISE rate: without the allowance (no neighbour) the same rise trips"); }
    { g3pr_case_t c = r; c.fpr = 0.5f; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < G3PR_OTHER_TRIP, "G3PLANRISE rate: a zone with a model gets no allowance"); }
    { g3pr_case_t c = r; c.nosp = true; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < G3PR_OTHER_TRIP, "G3PLANRISE rate: no_setpoint gets no allowance"); }
    { g3pr_case_t c = r; c.sp_per_tick_c = 0.0f; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < G3PR_OTHER_TRIP, "G3PLANRISE rate: a frozen setpoint gives no allowance"); }
    { g3pr_case_t c = r; c.read_per_tick_c = 0.4f; const int t = g3pr_run(&c); TEST_CHECK(t >= 0 && t < 120, "G3PLANRISE rate: a 2.4 C/min rise (1.4 over the plan) still trips with the allowance"); }
}

/* G3PLANRISE H1 (review): only a NEW setpoint maximum inside the window adds to the allowance. mode 0: up-down-up (+0.4 C, -0.4 C each tick, no net rise);
 * mode 1: a frozen plan with a noisy back-off (400 C and 401 C alternating, each upward tick capped at 0.83 C). The reading rises 0.3 C a tick (margin 20 C).
 * The old rule (every upward tick added, none taken back) paid 0.2 to 0.4 C a tick of allowance and never tripped in 200 ticks; the new rule has none. */
static int g3pr_oscillating(int mode, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .off_settle_s = 30.0f, .runaway_rate_c_per_min = 1.0e9f, .runaway_margin_c = 20.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 400.0f; in.measurement_c = 400.0f; in.commanded_duty = 0.0f; in.g3_neighbours = true;
    for (int i = 0; i < ticks; i++) {
        in.setpoint_c = (mode == 0) ? 400.0f + ((i & 1) ? 0.0f : 0.4f) : 400.0f + ((i & 1) ? 0.0f : 1.0f);
        in.measurement_c += 0.3f;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_RUNAWAY ? i : G3PR_OTHER_TRIP;
    }
    return -1;
}

static void test_g3planrise_new_maxima(void)
{
    TEST_SECTION("G3PLANRISE H1: an up-down-up or noisy setpoint does not ratchet the allowance (only new maxima count)");
    { const int t = g3pr_oscillating(0, 200); TEST_CHECK(t >= 0 && t < 150, "G3PLANRISE H1: an up-down-up setpoint with no net rise gives no allowance (trips on the 20 C margin)"); }
    { const int t = g3pr_oscillating(1, 200); TEST_CHECK(t >= 0 && t < 150, "G3PLANRISE H1: a frozen plan with a noisy back-off (400/401 C alternating) gives no allowance"); }
    { /* control: a real ramp of the same 0.3 C a tick keeps the allowance, no trip */
      g3pr_case_t c = {.sp_per_tick_c = 0.3f, .read_per_tick_c = 0.3f + 0.1f, .nb = true, .ticks = 150, .margin_path = true};
      TEST_CHECK(g3pr_run(&c) < 0, "G3PLANRISE H1: control, a steadily rising setpoint still gets its allowance"); }
}

/* Review 2 L2: a gap in the middle of the window (kind 1: the only neighbour drops out for good; kind 2: the setpoint is not finite for one tick; kind 3: a stored
 * model appears) at tick 200, when the reading has risen 80 C with the plan. Returns the trip tick. after_c: the reading's rise per tick from then on. */
static int g3pr_gap(int kind, float after_c, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .off_settle_s = 30.0f, .runaway_rate_c_per_min = 1.0e9f, .runaway_margin_c = 20.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 400.0f; in.measurement_c = 400.0f; in.commanded_duty = 0.0f; in.g3_neighbours = true;
    for (int i = 0; i < ticks; i++) {
        in.setpoint_c += 0.4f;
        in.measurement_c += (i < 200) ? 0.4f : after_c;
        const float sp = in.setpoint_c;
        if (kind == 1 && i >= 200) in.g3_neighbours = false;
        if (kind == 2 && i == 200) in.setpoint_c = NAN;
        if (kind == 3 && i >= 200) in.full_power_rate_c_per_min = 0.5f;
        const bool trip = thermal_guard_tick(&s, &cfg, &in);
        in.setpoint_c = sp;
        if (trip) return s.reason == THERMAL_GUARD_TRIP_RUNAWAY ? i : G3PR_OTHER_TRIP;
    }
    return -1;
}

static void test_g3planrise_gap(void)
{
    TEST_SECTION("G3PLANRISE L2: a gap in the window stops the allowance from growing, it does not take back what the plan already asked");
    TEST_CHECK(g3pr_gap(1, 0.0f, 300) < 0, "G3PLANRISE L2: the only neighbour drops out 80 C into the plan: the healthy zone does not trip");
    { const int t = g3pr_gap(1, 0.4f, 300); TEST_CHECK(t >= 240 && t <= 260, "G3PLANRISE L2: after the neighbour is gone the allowance is frozen: 20 C more trips"); }
    TEST_CHECK(g3pr_gap(2, 0.4f, 300) < 0, "G3PLANRISE L2: one tick with no finite setpoint does not trip a zone that follows its plan");
    { const int t = g3pr_gap(3, 0.0f, 300); TEST_CHECK(t == 200, "G3PLANRISE L2: a zone that has a stored model has no allowance at all"); }
}

/* G3EARLY: a healthy zone that is warmed by driven neighbours while its own heat is off must not be called welded. Two rules, each tested alone (margin path only, rate path only),
 * 10 s ticks: (1) a zone WITH a model whose current sensor proves the relay open (live this run, fresh, below the weld threshold) gets the plan allowance the no-model zone gets;
 * (2) a zone WITH a model and neighbours driving at a mean duty of at least 0.1 over the window may rise below half its own full-power rate without a margin verdict, and counts
 * the neighbours as driving from that duty on the rate path. Controls: every dimension of each rule removed on its own trips the zone. */
typedef struct {
    float fpr; bool nb; float nbr_duty; bool ct_open; bool ct_seen; float cur_a; float sp_per_tick_c; float read_per_tick_c; int ticks; bool margin_path;
    int restart_at; /* > 0: one heat-on tick there ends the window; the neighbours are idle afterwards */
    int nb_off_at;  /* > 0: the neighbour input drops out at this tick (the allowance earned so far stays) */
    int stale_from, stale_to; /* stale_to > 0: the current link is stale on the ticks from stale_from up to stale_to (exclusive) */
    int cur_hi_ticks;         /* > 0: ct_current_a is 2.0 A on the first ticks (the relay's own off delay), cur_a afterwards */
    int nan_sp_at;            /* > 0: the setpoint is not finite on this tick only (a gap) */
    float sp0_c;              /* > 0: the setpoint at the start of the window (the reading always starts at 400 C) */
    int xt_on, xt_period;     /* xt_period > 0: cur_a flows only on the first xt_on ticks of every xt_period ticks (pickup from a neighbour's pulses), 0 A otherwise */
    float dt_s;               /* > 0: tick length, else 10 s */
    float start_c;            /* > 0: the reading at the start of the window (default 400 C) */
    bool keep_after_restart;  /* with restart_at: the neighbours keep driving and the sensor has no evidence after the restart (a new window with only the neighbour explanation) */
} g3e_case_t;
static int g3e_run(const g3e_case_t *c)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .off_settle_s = 30.0f, .drift_hysteresis_c = 1000.0f,
                               .runaway_rate_c_per_min = c->margin_path ? 1.0e9f : 1.0f, .runaway_margin_c = c->margin_path ? 20.0f : 5000.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = c->sp0_c > 0.0f ? c->sp0_c : 400.0f;
    in.measurement_c = c->start_c > 0.0f ? c->start_c : 400.0f;
    if (c->dt_s > 0.0f) in.dt_s = c->dt_s;
    in.commanded_duty = 0.0f;
    in.g3_neighbours = c->nb;
    in.other_zones_duty = c->nbr_duty;
    in.full_power_rate_c_per_min = c->fpr;
    in.ct_evidence = c->ct_open;
    in.ct_veto = c->ct_open && c->ct_seen;
    in.ct_current_a = c->cur_a;
    in.ct_weld_threshold_a = 3.8f;
    in.ct_g4_threshold_a = 1.5f; /* the absolute floor */
    for (int i = 0; i < c->ticks; i++) {
        in.ct_current_a = i < c->cur_hi_ticks ? 2.0f : c->cur_a;
        if (c->xt_period > 0 && i % c->xt_period >= c->xt_on) in.ct_current_a = 0.0f;
        in.ct_stale = c->stale_to > 0 && i >= c->stale_from && i < c->stale_to;
        in.setpoint_c += c->sp_per_tick_c;
        in.measurement_c += c->read_per_tick_c;
        if (c->nb_off_at > 0 && i == c->nb_off_at) in.g3_neighbours = false;
        if (c->restart_at > 0) {
            in.commanded_duty = i == c->restart_at ? 0.5f : 0.0f;
            if (i > c->restart_at && !c->keep_after_restart) in.other_zones_duty = 0.0f;
            if (i > c->restart_at && c->keep_after_restart) in.ct_evidence = in.ct_veto = false;
            if (i == c->restart_at) in.measurement_c = 400.0f;
        }
        const float sp_keep = in.setpoint_c;
        if (c->nan_sp_at > 0 && i == c->nan_sp_at) in.setpoint_c = NAN;
        const bool tripped = thermal_guard_tick(&s, &cfg, &in);
        in.setpoint_c = sp_keep;
        if (tripped) return s.reason == THERMAL_GUARD_TRIP_RUNAWAY ? i : G3PR_OTHER_TRIP;
    }
    return -1;
}

/* ONEZONE-G1 (B): one-tick reading jumps of THERMAL_GUARD_G1_EDGE_C to THERMAL_GUARD_G1_EDGE_MAX_C (a heater edge stepping the thermocouple) are summed over the guard 1 window and taken out of its rise; the sheath lead earns no
 * credit within THERMAL_GUARD_G1_EDGE_MEMORY_S of one. Window 300 s, need 2.5 C (0.5 C/min), one tick per second, the reading ramps `ramp_c` over the window. The reading steps by `step_c` (signed) at tick 290 and back
 * at tick `back_tick` (0 = never); `lead_end_c` is the lead from tick 295 on (0 before). Returns the trip tick or -1. */
static int g1_edge_run(float ramp_c, float step_c, int back_tick, float lead_end_c, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1100.0f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    for (int i = 1; i <= ticks; i++) {
        const bool stepped = i >= 290 && (back_tick == 0 || i < back_tick);
        in.measurement_c = 1000.0f + (ramp_c / 300.0f) * (float)i + (stepped ? step_c : 0.0f);
        in.lead_c = (i >= 295) ? lead_end_c : 0.0f;
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* ONEZONE-G1 (B): a REAL stall (the kiln flat, 0.3 C rise over the window) with a heater edge every 40 s stepping the reading by 8 C: the steps are taken out and the stall is found within one window (not hidden, not later than 40 s). */
static int g1_edge_stall_run(float step_c, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1100.0f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    for (int i = 1; i <= ticks; i++) {
        in.measurement_c = 1000.0f + (0.3f / 300.0f) * (float)i + (((i / 40) % 2) != 0 ? step_c : 0.0f);
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* ONEZONE-G1 (B), uneven edges as the owner's kiln shows: every 20 s the heater switches; one way the reading moves the whole step in one tick, the other way `split` of it in one tick and the rest in the next, so with 0.8 and 4.4 C only one
 * way reaches THERMAL_GUARD_G1_EDGE_C. `up_whole`: the step up is the whole one. The kiln itself climbs `ramp_c` in each 300 s; the setpoint is `sp_c`. Returns the trip tick or -1. */
static int g1_edge_uneven_run(float step_c, bool up_whole, float split, float ramp_c, float sp_c, int ticks, float noise_c)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = sp_c;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    uint32_t lcg = 12345u;
    for (int i = 1; i <= ticks; i++) {
        const bool up = ((i / 20) % 2) == 0;
        lcg = lcg * 1664525u + 1013904223u; /* noise: uniform, `noise_c` peak to peak, every reading */
        float level = up ? step_c : 0.0f;
        if (i % 20 == 0 && i >= 20 && up != up_whole) level = up ? split * step_c : (1.0f - split) * step_c;
        in.measurement_c = 1000.0f + (ramp_c / 300.0f) * (float)i + level + noise_c * ((float)((lcg >> 8) & 0xFFFF) / 65536.0f - 0.5f);
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* ONEZONE-G1 (B): a detached or pulled thermocouple whose reading falls by 6 C every second (under the 30 C per second limit of a heater edge) from 1000 C to 700 C, heater commanded: every fall counts as a jump, but only the largest single step is ever given back, so
 * guard 1 still trips at its first close (a sum given back as rise hid it: the review's large1z row) */
static int g1_detach_run(float fall_c_per_s, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1100.0f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    for (int i = 1; i <= ticks; i++) {
        in.measurement_c = 1000.0f - fall_c_per_s * (float)(i < 50 ? i : 50);
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* ONEZONE-G1 (B): a thermocouple that drops once by `drop_c` and then stays (stuck or detached, not a heater edge: heater edges come in pairs), the setpoint 1.8 C over the reading before the drop; `noise_c` peak to peak on every reading. Returns the trip tick or -1. */
static int g1_drop_run(float drop_c, float noise_c, int ticks, float early_pair_c)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1056.8f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    uint32_t lcg = 777u;
    for (int i = 1; i <= ticks; i++) {
        lcg = lcg * 1664525u + 1013904223u;
        in.measurement_c = 1055.0f - (i >= 100 ? drop_c : 0.0f) + ((i == 2 || i == 3) ? early_pair_c : 0.0f) + noise_c * ((float)((lcg >> 8) & 0xFFFF) / 65536.0f - 0.5f);
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* G1FRAME: guard 1 on a zone whose reading swings with a duty cycle (the ramp lock of a large kiln): the reading rises `amp_c` over the first `up_s` seconds of every `period_s` and falls back, so a window of 300 s that closes on a trough
 * has a small net rise but the zone has risen at some moment. `spike_c` adds one single-tick spike at tick 150 (a noisy sample). Duty at the rail throughout. Returns the trip tick or -1. */
static int g1_swing_run(float amp_c, float up_s, float period_s, float spike_c, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1100.0f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    for (int i = 1; i <= ticks; i++) {
        const float ph = fmodf((float)i, period_s);
        const float w = ph < up_s ? amp_c * ph / up_s : amp_c * (period_s - ph) / (period_s - up_s);
        in.measurement_c = 1000.0f + w + (i == 150 ? spike_c : 0.0f);
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* a thermocouple that slips by `drop_c` in one tick at tick 150 of a healthy 6 C per window climb and comes back up by 60 % of the drop before the close: the rise before the slip must not count. */
static int g1_slip_run(float drop_c, int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1100.0f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    for (int i = 1; i <= ticks; i++) {
        in.measurement_c = 1000.0f + 0.02f * (float)i + (i >= 150 ? -drop_c + 0.6f * drop_c * (i < 300 ? (float)(i - 150) / 150.0f : 1.0f) : 0.0f);
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

/* a flat reading (falling 0.011 C per second) whose first sample is 3 C low. */
static int g1_low_start_run(int ticks)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f, .wrong_dir_rate_c_per_min = 0.3f, .progress_window_s = 300.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.dt_s = 1.0f;
    in.setpoint_c = 1100.0f;
    in.commanded_duty = 1.0f;
    in.duty_rail = 1.0f;
    for (int i = 1; i <= ticks; i++) {
        in.measurement_c = i == 1 ? 997.0f : 1000.0f - 0.011f * (float)i;
        if (thermal_guard_tick(&s, &cfg, &in)) return i;
    }
    return -1;
}

static void test_g1_swing(void)
{
    TEST_SECTION("G1FRAME: guard 1 counts the highest 60 s mean of its window as the rise");
    { const int ts = g1_slip_run(35.0f, 600); TEST_CHECK(ts > 0 && ts <= 310, "a thermocouple that slips 35 C in one tick and recovers a part of it: the rise before the slip does not count, trips at the first close"); }
    { const int tl = g1_low_start_run(900); TEST_CHECK(tl > 0 && tl <= 310, "a flat reading whose first sample is 3 C low is not a rise: trips at the first close"); }
    TEST_CHECK(g1_swing_run(12.0f, 150.0f, 300.0f, 0.0f, 3000) == -1, "a reading that swings 12 C within every window and closes each window on its trough (net rise 0): no trip, the zone has risen");
    TEST_CHECK(g1_swing_run(12.0f, 100.0f, 300.0f, 0.0f, 3000) == -1, "a fast rise (100 s) and a slow fall: no trip");
    TEST_CHECK(g1_swing_run(1.0f, 150.0f, 300.0f, 0.0f, 900) > 0, "a swing of 1 C (under the 2.5 C bar): trips as a dead element does");
    TEST_CHECK(g1_swing_run(0.0f, 150.0f, 300.0f, 0.0f, 900) > 0 && g1_swing_run(0.0f, 150.0f, 300.0f, 0.0f, 900) <= 310, "a flat reading: trips at the first close");
    TEST_CHECK(g1_swing_run(0.0f, 150.0f, 300.0f, 15.0f, 900) > 0 && g1_swing_run(0.0f, 150.0f, 300.0f, 15.0f, 900) <= 310, "one single-tick spike of 15 C on a flat reading is not a rise (the 60 s mean is 0.25 C): trips at the first close");
}

static void test_g1_edge_steps(void)
{
    TEST_SECTION("ONEZONE-G1: a heater edge's step is not the kiln's rise (guard 1 window)");
    const int t_stall = g1_edge_run(0.5f, 0.0f, 0, 0.0f, 600); /* the tick the plain 0.5 C stall trips (the close of the first window) */
    TEST_CHECK(t_stall > 0 && t_stall <= 310, "precondition: a plain stall (0.5 C rise in 300 s, no edge) trips at the first window close");
    TEST_CHECK(g1_edge_run(4.5f, -3.9f, 0, 0.0f, 600) == -1, "a 3.9 C step down (under the edge size) 10 s before the close: raw rise 0.6 C, but the window had risen 4.4 C by then (G1FRAME: the highest 60 s mean counts): no trip (before G1FRAME it tripped at the close)");
    TEST_CHECK(g1_edge_run(4.5f, -4.1f, 0, 0.0f, 600) == -1, "a 4.1 C step down: raw rise 0.4 C, the step is taken out of the rise (4.5 C): no trip");
    TEST_CHECK(g1_edge_run(4.5f, -15.0f, 0, 0.0f, 600) == -1, "a 15 C step down (raw rise -10.5 C): the window is judged on the kiln's 4.5 C, and the next window starts on the new level: no trip");
    TEST_CHECK(g1_edge_run(0.5f, -8.0f, 0, 0.0f, 600) == t_stall, "a real stall (0.5 C rise) with an 8 C step down in the window: the step is taken out, the 0.5 C rise still trips at the first close");
    TEST_CHECK(g1_edge_run(6.0f, -35.0f, 0, 0.0f, 600) == t_stall, "a 35 C jump (a pulled or detached thermocouple, above the edge limit) is NOT taken out: trips at the first close");
    TEST_CHECK(g1_edge_run(5.0f, -5.0f, 291, -4.4f, 600) == -1, "a 5 C step down and back (net 0) 10 s before the close, lead -4.4 C at the close: the lead earns no credit (raw rise 5 C): no trip");
    {   const int t8 = g1_edge_stall_run(8.0f, 900), t0 = g1_edge_stall_run(0.0f, 900);
        TEST_CHECK(t0 > 0 && t8 > 0 && t8 <= t0 + 300, "a real stall with a heater edge every 40 s (8 C steps) is still found, at most one window after the same stall without steps");
    }
    TEST_CHECK(g1_edge_uneven_run(4.4f, true, 0.8f, 6.0f, 1100.0f, 3000, 0.0f) == -1, "uneven edges (4.4 C up in one tick, down in two): a kiln that climbs 1.2 C/min does not trip");
    TEST_CHECK(g1_edge_uneven_run(4.4f, false, 0.8f, 6.0f, 1100.0f, 3000, 0.0f) == -1, "uneven edges (4.4 C down in one tick, up in two): a kiln that climbs 1.2 C/min does not trip");
    {   const int tu = g1_edge_uneven_run(4.4f, true, 0.8f, 0.3f, 1100.0f, 3000, 0.0f), td = g1_edge_uneven_run(4.4f, false, 0.8f, 0.3f, 1100.0f, 3000, 0.0f);
        TEST_CHECK(tu > 0 && tu <= 610 && td > 0 && td <= 610, "uneven edges on a real stall (0.3 C in 300 s): found within two windows, the steps of one direction do not add up to a rise");
    }
    /* arrival (review M1): while heater edges come in both directions the arrival band is judged on the window's best reading, never by more than the smaller of the last two steps. A kiln 3.3 C under at its heater-on reading, 3 C of noise: arrived (dev trips at 485) */
    TEST_CHECK(g1_edge_uneven_run(4.0f, true, 1.0f, 0.0f, 1007.3f, 1500, 3.0f) == -1, "heater edges and 3 C of noise, the best reading of the window within the band: the kiln has arrived, no trip");
    TEST_CHECK(g1_edge_uneven_run(4.0f, true, 1.0f, 0.0f, 1012.0f, 1500, 3.0f) == 301 && g1_edge_uneven_run(8.0f, true, 1.0f, 0.0f, 1016.0f, 1500, 3.0f) == 301, "the same edges and noise on a kiln 8 C under that does not move: the first window trips");
    /* a single drop of the reading (a stuck or detached thermocouple, no pair of edges): the arrival allowance never covers it (regression found on the review's stuck-near-the-ceiling rows) */
    TEST_CHECK(g1_drop_run(8.4f, 0.0f, 900, 0.0f) > 0 && g1_drop_run(8.4f, 3.0f, 900, 0.0f) > 0, "one 8.4 C drop of the reading, then flat 10 C under the target (with and without 3 C of noise): trips, the drop is not given back as arrival");
    TEST_CHECK(g1_drop_run(8.4f, 0.0f, 900, 8.0f) == 301, "a pair of 8 C edges at ticks 2 and 4, then one 8.4 C drop at tick 100 (the edge memory of 90 s has run out): the old step sizes give nothing back, trips at the first window close (700 when the sizes outlive their memory)");
    TEST_CHECK(g1_edge_run(5.0f, 0.0f, 0, -4.4f, 600) == t_stall, "the same lead -4.4 C without an edge: compensated rise 0.6 C trips as before");
    /* noise together with steps (the sheet the author skipped): 3 C peak to peak on every reading. The kiln climbing 1.2 C/min (6 C per window) with steps of 4 C (even) or 4.4 C (uneven, step up in two ticks) no longer trips on the sampling
     * luck of the two window ends (dev trips both at tick 2101); the other phases (4.4 C uneven the other way, 8 C) trip exactly as on dev: the noise rows of the review's sheet H2 are the same as dev, not worse */
    TEST_CHECK(g1_edge_uneven_run(4.0f, true, 1.0f, 6.0f, 1100.0f, 3000, 3.0f) == -1 && g1_edge_uneven_run(4.4f, false, 0.8f, 6.0f, 1100.0f, 3000, 3.0f) == -1,
               "steps of 4 C (even) and 4.4 C (uneven) with 3 C of noise: a kiln that climbs 1.2 C/min does not trip");
    {   const int a1 = g1_edge_uneven_run(4.4f, true, 0.8f, 0.3f, 1100.0f, 3000, 3.0f), a2 = g1_edge_uneven_run(4.4f, false, 0.8f, 0.3f, 1100.0f, 3000, 3.0f), a3 = g1_edge_uneven_run(8.0f, true, 1.0f, 0.3f, 1100.0f, 3000, 3.0f);
        TEST_CHECK(a1 > 0 && a1 <= 310 && a3 > 0 && a3 <= 310 && a2 > 0 && a2 <= 2200, "steps with 3 C of noise on a real stall (0.3 C in 300 s): found, no later than on dev (first window; one uneven phase at 2101 as on dev)");
    }
    TEST_CHECK(g1_detach_run(6.0f, 700) > 0 && g1_detach_run(6.0f, 700) <= 305, "a detached thermocouple that falls 6 C per second for 50 s (every fall under the 30 C limit): trips at the first window close, the falls are not given back as rise");
}

static void test_g3early(void)
{
    TEST_SECTION("G3EARLY: guard 3 does not call a zone warmed by its driven neighbours welded (CT proves the relay open, or neighbours drive and the rise is under half the full-power rate)");
    /* (1) CT proof, margin path: plan 60 C/h = 0.1667 C a tick, reading 0.1667 + 0.2 a tick; configured 20 C + 40 C CT extra = 60 C: without the allowance tick 163, with it never within 290 (the allowance counts from the reading at the window start, 0.2 C above the plan) */
    g3e_case_t a = {.fpr = 0.5f, .nb = true, .nbr_duty = 0.0f, .ct_open = true, .ct_seen = true, .cur_a = 0.0f, .sp_per_tick_c = 60.0f / 360.0f, .read_per_tick_c = 60.0f / 360.0f + 0.2f, .ticks = 290, .margin_path = true};
    TEST_CHECK(g3e_run(&a) < 0, "G3EARLY CT proof: a zone with a model, the CT live and reading 0 A, plan rising, neighbours: no margin trip in 290 ticks");
    { g3e_case_t c = a; c.nb = false; const int t = g3e_run(&c); TEST_CHECK(t >= 160 && t <= 166, "G3EARLY CT proof: a one-zone kiln (no neighbours) keeps the 60 C margin (tick 163)"); }
    { g3e_case_t c = a; c.ct_seen = false; const int t = g3e_run(&c); TEST_CHECK(t >= 52 && t <= 58, "G3EARLY CT proof: a CT not seen live this run gives no allowance (20 C margin, tick 55)"); }
    { g3e_case_t c = a; c.ct_open = false; const int t = g3e_run(&c); TEST_CHECK(t >= 52 && t <= 58, "G3EARLY CT proof: no CT evidence gives no allowance (20 C margin, tick 55)"); }
    { g3e_case_t c = a; c.sp_per_tick_c = 0.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 160 && t <= 166, "G3EARLY CT proof: a frozen setpoint gives no allowance"); }
    { g3e_case_t c = a; c.nb_off_at = 100; const int t = g3e_run(&c); TEST_CHECK(t >= 205 && t <= 213, "G3EARLY CT proof: when the neighbour input drops out the allowance earned so far stays (60 C plus 16.7 C: tick 209), it is not taken back"); }
    { g3e_case_t c = a; c.cur_a = 5.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 0 && t < 20, "G3EARLY CT proof: current at the weld threshold is a weld verdict through the current path (about tick 9), the allowance does not hide it"); }
    /* (1b) the bound, both sides (CT proof: margin 20 + 40 CT extra + the plan's rise 0.1667 C a tick; the reading rises 0.1667 + x a tick, so it trips at tick 60 / x): just under no trip, just over trips */
    { g3e_case_t c = a; c.read_per_tick_c = 60.0f / 360.0f + 0.15f; c.ticks = 390; TEST_CHECK(g3e_run(&c) < 0, "G3EARLY bound: CT proof, 0.15 C a tick above the plan, 390 ticks (58.5 C over the plan, under 60 C): no trip"); }
    { g3e_case_t c = a; c.read_per_tick_c = 60.0f / 360.0f + 0.15f; c.ticks = 410; const int t = g3e_run(&c); TEST_CHECK(t >= 396 && t <= 404, "G3EARLY bound: CT proof, the same rise, 410 ticks (61.5 C over the plan): trips at tick 400"); }
    { g3e_case_t c = a; c.read_per_tick_c = 60.0f / 360.0f + 0.25f; const int t = g3e_run(&c); TEST_CHECK(t >= 236 && t <= 244, "G3EARLY bound: CT proof, 0.25 C a tick above the plan: trips at tick 240, the allowance is not unlimited"); }
    /* (1c) partial conduction: 2.0 A is under the weld threshold 3.8 A but over the absolute 1.5 A floor: not proof of an open relay once sustained (after the 30 s wait and GUARD3_CT_SUSTAIN_S, 60 s) */
    { g3e_case_t c = a; c.cur_a = 2.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 160 && t <= 168, "G3EARLY conduction: 2.0 A (over the 1.5 A floor, under the weld threshold) with the relay off removes the allowance: margin 60 C, tick 163"); }
    { g3e_case_t c = a; c.cur_a = 1.4f; TEST_CHECK(g3e_run(&c) < 0, "G3EARLY conduction: 1.4 A (under the absolute floor) keeps the allowance"); }
    { g3e_case_t c = a; c.cur_hi_ticks = 4; TEST_CHECK(g3e_run(&c) < 0, "G3EARLY conduction: current left over from the heat just cut (first 40 s, the relay's own off delay) is not judged: no trip"); }
    { g3e_case_t c = a; c.cur_a = 2.0f; c.ct_open = false; const int t = g3e_run(&c); TEST_CHECK(t >= 52 && t <= 58, "G3EARLY conduction: no CT evidence keeps the 20 C margin (tick 55), the conduction rule adds nothing"); }
    /* (1d) the sensor link is stale for 3000 s (more than the 10 s the proof survives) while the neighbours explain the rise (1.2 C/min under half of 5 C/min): the allowance is still earned
     * and applied through the neighbour explanation (20 C plus the plan's rise: tick 600 at the earliest), and the proof comes back with the link. A zone that zeroed the allowance when the proof
     * was lost trips at 20 C at tick 102. */
    { g3e_case_t c = {.fpr = 5.0f, .nb = true, .nbr_duty = 0.2f, .ct_open = true, .ct_seen = true, .cur_a = 0.0f, .sp_per_tick_c = 60.0f / 360.0f, .read_per_tick_c = 0.2f, .ticks = 700, .margin_path = true, .stale_from = 100, .stale_to = 400};
      TEST_CHECK(g3e_run(&c) < 0, "G3EARLY stale link: the allowance is kept through a lost link and the proof comes back with it (140 C of rise in 700 ticks): no trip");
      c.nbr_duty = 0.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 100 && t <= 106, "G3EARLY stale link: without the neighbour explanation the lost proof gives the plain 20 C margin (tick 102)"); }
    /* (1e) conduction is a per-window fact: 2.0 A for the first 100 ticks removes the allowance (margin 60 C: no trip before the restart at tick 100), a heat-on tick ends the window, and in the new window
     * (no sensor evidence, neighbours explain the 0.2 C a tick rise, plan 0.1667 C a tick) the allowance applies again: 15 C over the plan is reached at about tick 550 only; a conduction time kept across the
     * restart would take it away and trip at 20 C, about 100 ticks into the new window */
    { g3e_case_t c = {.fpr = 5.0f, .nb = true, .nbr_duty = 0.2f, .ct_open = true, .ct_seen = true, .cur_a = 2.0f, .sp_per_tick_c = 60.0f / 360.0f, .read_per_tick_c = 0.2f, .ticks = 530, .margin_path = true, .restart_at = 100, .keep_after_restart = true};
      TEST_CHECK(g3e_run(&c) < 0, "G3EARLY conduction: the conduction time is cleared with the window (a new window with only the neighbour explanation keeps its allowance): no trip in 530 ticks"); }
    /* (2) neighbours drive, no CT, margin path: the plan rises 0.1 C a tick, the weld rises 0.15 C a tick = 0.9 C/min (under half of the 5 C/min full-power rate: 2.5 C/min). The neighbours explain the rise,
     * the limit is 15 C (0.75 of the margin) above the plan (a zone that starts on the plan: the same 15 C above its start): it trips at tick 300, never hidden for ever */
    g3e_case_t b = {.fpr = 5.0f, .nb = true, .nbr_duty = 0.2f, .sp_per_tick_c = 0.1f, .read_per_tick_c = 0.15f, .ticks = 290, .margin_path = true};
    TEST_CHECK(g3e_run(&b) < 0, "G3EARLY neighbours: model zone, neighbours at 0.2, rise 0.9 C/min (under half of 5 C/min), 290 ticks (14.5 C over the plan): no trip");
    { g3e_case_t c = b; c.ticks = 410; const int t = g3e_run(&c); TEST_CHECK(t >= 296 && t <= 306, "G3EARLY neighbours bound: the same weld at 410 ticks trips at tick 300, 15 C over the plan"); }
    { g3e_case_t c = b; c.sp_per_tick_c = 0.0f; c.read_per_tick_c = 0.1f; c.ticks = 400; const int t = g3e_run(&c); TEST_CHECK(t >= 196 && t <= 204, "G3EARLY neighbours bound: a frozen setpoint (no plan rise) gives the plain 20 C margin: trips at tick 200 (was never)"); }
    { g3e_case_t c = b; c.nbr_duty = 0.05f; const int t = g3e_run(&c); TEST_CHECK(t >= 130 && t <= 138, "G3EARLY neighbours: neighbours under 0.1 mean duty: no allowance, margin trips (tick 134)"); }
    { g3e_case_t c = b; c.nb = false; const int t = g3e_run(&c); TEST_CHECK(t >= 130 && t <= 138, "G3EARLY neighbours: no neighbour zone: margin trips (tick 134)"); }
    { g3e_case_t c = b; c.ticks = 410; c.nan_sp_at = 150; const int t = g3e_run(&c); TEST_CHECK(t >= 294 && t <= 306, "G3EARLY neighbours: one tick without a finite setpoint does not take back the allowance earned (a zone with a model, no sensor proof): trip at tick 300, not at tick 150"); }
    { g3e_case_t c = b; c.fpr = 0.0f; c.ticks = 410; const int t = g3e_run(&c); TEST_CHECK(t >= 396 && t <= 404, "G3EARLY neighbours: a zone with no model keeps its plan allowance (tick 400)"); }
    { g3e_case_t c = b; c.read_per_tick_c = 0.5f; const int t = g3e_run(&c); TEST_CHECK(t >= 36 && t <= 44, "G3EARLY neighbours: a rise of 3 C/min (over half the full-power rate) trips at the margin (tick 40)"); }
    { g3e_case_t c = b; c.fpr = 1.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 130 && t <= 138, "G3EARLY neighbours: the same rise against a 1 C/min full-power rate trips (tick 134)"); }
    { g3e_case_t c = b; c.restart_at = 190; c.ticks = 450; const int t = g3e_run(&c); TEST_CHECK(t >= 322 && t <= 332, "G3EARLY neighbours: a window restart clears the neighbour sum and the allowance (the idle-neighbour window after tick 190 trips at its own tick 134)"); }
    /* (2a) a zone that starts its window hotter than the plan (100 C above, a hot start or a restart after a pause): the plan's rise up to the zone's own start reading is no allowance; the limit is the
     * highest setpoint plus the margin. Plan 0.1667 C a tick (reaches 400 C at tick 600), the zone rises 0.15 C a tick: 20 C over its start at tick 134, well before the plan reaches it */
    { g3e_case_t c = b; c.sp0_c = 300.0f; c.sp_per_tick_c = 60.0f / 360.0f; c.ticks = 900; const int t = g3e_run(&c); TEST_CHECK(t >= 130 && t <= 138, "G3EARLY hot zone: a window that starts 100 C above the plan gets no allowance for the plan's climb up to it (tick 134, not tick never)"); }
    { g3e_case_t c = b; c.sp0_c = 400.0f; c.sp_per_tick_c = 60.0f / 360.0f; c.ticks = 900; TEST_CHECK(g3e_run(&c) < 0, "G3EARLY hot zone control: the same rise from a window that starts on the plan is explained: no trip"); }
    { g3e_case_t c = a; c.sp0_c = 300.0f; c.sp_per_tick_c = 60.0f / 360.0f; c.read_per_tick_c = 0.2f; c.ticks = 700; const int t = g3e_run(&c); TEST_CHECK(t >= 296 && t <= 306, "G3EARLY hot zone with the sensor proof: a window that starts 100 C above the plan trips at the 60 C margin (tick 300), the head start is no allowance"); }
    /* (2a2) pickup of a neighbour's current: 2.0 A for 20 s of every 60 s (1 s ticks) is not conduction, the healthy passive zone keeps its allowance; the same 2.0 A without a break is */
    { g3e_case_t c = a; c.dt_s = 1.0f; c.sp_per_tick_c = 1.0f / 60.0f; c.read_per_tick_c = 1.0f / 60.0f; c.ticks = 5400; c.cur_a = 2.0f; c.fpr = 5.0f; c.xt_on = 20; c.xt_period = 60;
      TEST_CHECK(g3e_run(&c) < 0, "G3EARLY conduction: 2.0 A in the neighbours' 20 s pulses is pickup, not conduction: the allowance stays (90 C of rise in 90 min, no trip)");
      c.xt_period = 0; const int t = g3e_run(&c); TEST_CHECK(t >= 3590 && t <= 3615, "G3EARLY conduction: the same 2.0 A without a break removes the allowance: trips at the 60 C margin (1 h)"); }
    /* (2b) rate path: 1.5 C/min = 0.25 C a tick; below half of 5 C/min and neighbours at 0.2 (was uncoupled under 0.3): no trip; neighbours at 0.05, no model, or 3 C/min: trip */
    g3e_case_t r = {.fpr = 5.0f, .nb = true, .nbr_duty = 0.2f, .sp_per_tick_c = 0.0f, .read_per_tick_c = 0.25f, .ticks = 220, .margin_path = false};
    TEST_CHECK(g3e_run(&r) < 0, "G3EARLY neighbours rate: model zone, neighbours at 0.2, rise 1.5 C/min: no rate trip");
    { g3e_case_t c = r; c.nbr_duty = 0.05f; const int t = g3e_run(&c); TEST_CHECK(t >= 0 && t < 120, "G3EARLY neighbours rate: neighbours under 0.1: the 1.5 C/min rise trips"); }
    { g3e_case_t c = r; c.fpr = 0.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 0 && t < 120, "G3EARLY neighbours rate: no model, neighbours at 0.2 (under the 0.3 of a no-model zone): trips"); }
    { g3e_case_t c = r; c.read_per_tick_c = 0.5f; const int t = g3e_run(&c); TEST_CHECK(t >= 0 && t < 120, "G3EARLY neighbours rate: a 3 C/min rise (over half the full-power rate) trips with the neighbours driving"); }
}

/* G3OWNRES, production order: window 1 (heat off, `w1` ticks, cold, neighbours at 0.25), one heat-on tick, then window 2 with the same neighbours and the same rise (the reading is never reset). Returns the trip tick or -1. */
static int g3own_two_windows(int w1, float rise_per_tick_c)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .off_settle_s = 30.0f, .drift_hysteresis_c = 1000.0f, .runaway_rate_c_per_min = 1.0e9f, .runaway_margin_c = 20.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 400.0f;
    in.measurement_c = 100.0f;
    in.g3_neighbours = true;
    in.other_zones_duty = 0.25f;
    in.full_power_rate_c_per_min = 5.4f;
    for (int i = 0; i < 400; i++) {
        in.commanded_duty = (w1 > 0 && i == w1) ? 0.5f : 0.0f;
        in.measurement_c += rise_per_tick_c;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_RUNAWAY ? i : G3PR_OTHER_TRIP;
    }
    return -1;
}

/* G3OWNRES: a COLD zone with a model whose driven neighbours explain a rise under 0.75 of its full-power rate gets the heat they could have delivered (0.4 x neighbour duty x full-power rate, at most 12 C) on the margin.
 * 10 s ticks, margin 20 C, no sensor, frozen setpoint (no plan allowance), full-power rate 5.4 C/min, neighbours at 0.5: the rise 0.5 C a tick = 3 C/min (over half, under 0.75 of the rate).
 * Heat 0.18 C a tick: 0.5 t - 0.18 t > 20 -> tick 63; without the rule 0.5 t > 20 -> tick 40. Controls: every condition removed on its own gives tick 40 (or 23 for a fast rise). */
static void test_g3ownres(void)
{
    TEST_SECTION("G3OWNRES: neighbour heat on the margin of a cold zone with a model (reading at heat-off under 200 C, driven neighbours, rise under 0.75 of the full-power rate, at most 12 C)");
    const g3e_case_t a = {.fpr = 5.4f, .nb = true, .nbr_duty = 0.5f, .read_per_tick_c = 0.5f, .ticks = 400, .margin_path = true, .start_c = 100.0f};
    { const int t = g3e_run(&a); TEST_CHECK(t >= 60 && t <= 67, "G3OWNRES: cold zone, neighbours at 0.5, 3 C/min rise: the neighbour heat lifts the 20 C margin (trips at tick 63, not 40)"); }
    { g3e_case_t c = a; c.start_c = 250.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: the same zone starting at 250 C (over the 200 C limit) keeps the 20 C margin (tick 40)"); }
    { g3e_case_t c = a; c.start_c = 199.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 60 && t <= 67, "G3OWNRES: 199.5 C at the start of the window is still cold"); }
    { g3e_case_t c = a; c.start_c = 199.6f; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: 200.1 C at the start of the window is not cold"); }
    { g3e_case_t c = a; c.fpr = 0.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: a zone with no model gets none (tick 40)"); }
    { g3e_case_t c = a; c.nb = false; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: a one-zone kiln (no neighbours) gets none (tick 40)"); }
    { g3e_case_t c = a; c.nbr_duty = 0.05f; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: neighbours under 0.1 mean duty give none (tick 40)"); }
    { g3e_case_t c = a; c.read_per_tick_c = 0.9f; const int t = g3e_run(&c); TEST_CHECK(t >= 21 && t <= 25, "G3OWNRES: a 5.4 C/min rise (over 0.75 of the full-power rate) gets none: trips at tick 23"); }
    { g3e_case_t c = a; c.ct_open = true; c.cur_a = 2.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: conduction (2.0 A with the relay off, sustained) removes the neighbour heat (tick 40)"); }
    { g3e_case_t c = a; c.read_per_tick_c = 0.3f; const int t = g3e_run(&c); TEST_CHECK(t >= 104 && t <= 110, "G3OWNRES: the heat is capped at 12 C: a 1.8 C/min rise trips at tick 107 (without the cap at 200+, without the rule at 67)"); }
    { g3e_case_t c = a; c.ct_open = true; c.cur_a = 0.0f; const int t = g3e_run(&c); TEST_CHECK(t >= 38 && t <= 42, "G3OWNRES: a zone with a usable current sensor (reads 0 A, never seen live) keeps the plain margin: no neighbour heat (tick 40)"); }
    /* the sum is cleared at the start of each heat-off window (production order: one cold window, one heat-on tick, a second cold window with the same neighbours). Neighbours at 0.25 (0.09 C a tick), the reading rises 0.5 C a tick
     * (3 C/min, over half, under 0.75 of 5.4 C/min). Fresh window: 0.41 t > 20 -> 49 ticks into the window; with the first window's 2.7 C kept: 55. */
    { const int t = g3own_two_windows(30, 0.5f); TEST_CHECK(t >= 30 + 1 + 47 && t <= 30 + 1 + 50, "G3OWNRES: a second heat-off window starts its neighbour heat sum at zero (trip 49 ticks into the second window, not 55)"); }
    { const int t = g3own_two_windows(0, 0.5f); TEST_CHECK(t >= 1 + 47 && t <= 1 + 50, "G3OWNRES control: the same window with no earlier window trips at the same tick count"); }
}

/* G3CATCH: a one-zone kiln whose heat went off with a tubed reading 35 C behind the node: the reading rises 35 x (1 - exp(-t/400 s)) and never trips; the same start with a weld (steady rise)
 * trips on the same tick as with the rule off. G3SPAN: a coupled zone rising 1.2 C/min (under half its 5.3 C/min) with 3 C p-p noise never trips the rate path; a 3.2 C/min weld with the same noise does. */
static int g3catch_run(bool one_zone, float catch_c, float weld_per_tick_c, float start_c, int ticks, bool sensor)
{
    thermal_guard_state_t s;
    thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .off_settle_s = 120.0f, .drift_hysteresis_c = 1000.0f, .runaway_rate_c_per_min = 1.0e9f, .runaway_margin_c = 20.0f};
    thermal_guard_reset(&s);
    thermal_guard_input_t in = base_input();
    in.setpoint_c = 90.0f;
    in.g3_one_zone = one_zone;
    in.ct_evidence = sensor; /* a usable current sensor reading 0 A, never seen live: no proof either way */
    in.ct_current_a = 0.0f;
    in.ct_g4_threshold_a = 1.5f;
    in.ct_weld_threshold_a = 3.8f;
    for (int i = 0; i < ticks; i++) {
        in.measurement_c = start_c + catch_c * (1.0f - expf(-(float)i * 10.0f / 400.0f)) + weld_per_tick_c * (float)i;
        if (thermal_guard_tick(&s, &cfg, &in)) return s.reason == THERMAL_GUARD_TRIP_RUNAWAY ? i : -2;
    }
    return -1;
}

static int g3span_trips(float rise_c_per_min, int ticks)
{
    int trips = 0;
    for (uint32_t seed = 1; seed <= 20u; seed++) {
        uint32_t r = seed * 2654435761u;
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .off_settle_s = 120.0f, .drift_hysteresis_c = 1000.0f, .runaway_rate_c_per_min = 1.0f, .runaway_margin_c = 5000.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.dt_s = 1.0f;
        in.setpoint_c = 90.0f;
        in.g3_neighbours = true;
        in.other_zones_duty = 0.3f;
        in.full_power_rate_c_per_min = 5.3f;
        for (int i = 0; i < ticks; i++) {
            r = r * 1664525u + 1013904223u;
            in.measurement_c = 40.0f + rise_c_per_min * (float)i / 60.0f + 3.0f * ((float)(r >> 16) / 65535.0f - 0.5f);
            if (thermal_guard_tick(&s, &cfg, &in)) { trips++; break; }
        }
    }
    return trips;
}

static void test_g3catch_span(void)
{
    TEST_SECTION("G3CATCH / G3SPAN: cold catch-up of a one-zone kiln, and the rate path's neighbour test under reading noise");
    TEST_CHECK(g3catch_run(true, 35.0f, 0.0f, 75.0f, 720, false) == -1, "G3CATCH: a one-zone kiln's reading catching up 35 C after the heat went off never trips");
    { const int t = g3catch_run(false, 35.0f, 0.0f, 75.0f, 720, false); TEST_CHECK(t >= 33 && t <= 36, "G3CATCH: the same rise in a zone without the flag (neighbours, or an autotune run) trips at 20 C"); }
    { const int t = g3catch_run(true, 35.0f, 0.0f, 250.0f, 720, false); TEST_CHECK(t >= 33 && t <= 36, "G3CATCH: from 250 C (over the 200 C limit) it trips at 20 C"); }
    { const int t = g3catch_run(true, 0.0f, 0.6f, 75.0f, 720, false), u = g3catch_run(false, 0.0f, 0.6f, 75.0f, 720, false); TEST_CHECK(t == u && t >= 33 && t <= 35, "G3CATCH: a weld (steady 3.6 C/min) trips on the same tick with and without the rule"); }
    { const int t = g3catch_run(true, 0.0f, 0.3f, 75.0f, 720, false), u = g3catch_run(false, 0.0f, 0.3f, 75.0f, 720, false); TEST_CHECK(t == u && t >= 66 && t <= 68, "G3CATCH: a slow weld (steady 1.8 C/min, trips after 670 s: the 30 s slices were merged to 60 s) trips on the same tick with and without the rule"); }
    { const int t = g3catch_run(true, 35.0f, 0.0f, 75.0f, 720, true); TEST_CHECK(t >= 33 && t <= 36, "G3CATCH: a one-zone kiln with a usable current sensor keeps its verdict: the same rise trips at 20 C"); }
    { const int t = g3catch_run(true, 60.0f, 0.0f, 75.0f, 720, false); TEST_CHECK(t > 36 && t <= 50, "G3CATCH: the extra is bounded: a rise over 40 C trips"); }
    TEST_CHECK(g3span_trips(1.2f, 3600) == 0, "G3SPAN: 1.2 C/min with 3 C p-p noise under driven neighbours: no trip in 1 h, 20 seeds");
    TEST_CHECK(g3span_trips(3.2f, 1800) == 20, "G3SPAN: 3.2 C/min (over half the full-power rate) with the same noise: all 20 seeds trip");
}

void run_test_thermal_guard(void)
{
    TEST_SECTION("thermal_guard");
    test_g12_at_rail();
    test_g12_phase2();
    test_g12_window_average();
    test_g1_below_rail_rule();
    test_g1_subrail_probe();
    test_g1_probe_round5();
    test_g1_probe_round6();
    test_g1_probe_round7();
    test_g1ct();
    test_g1_edge_steps();
    test_g1_swing();
    test_g4below();
    test_pause_allowance();
    test_g4_finshort_guard();
    test_g4_follow_guard();
    test_g4_follow_momentary_drop();
    test_g4below_h1();
    test_g4below_persistence();
    test_g4ct();
    test_cool_setpoint_drop();
    g4c_tests();
    g4tail_tests();
    test_webunit_guard_texts();
    g4tail_review_tests();
    test_tcdrop_l5_held_ticks();
    test_atwin_frozen_pauses_while_held_off();
    test_tcdrop_m1_rate_window_live_end_points();
    test_g3planrise();
    test_g3planrise_new_maxima();
    test_g3planrise_gap();
    test_g3early();
    test_g3ownres();
    test_g3catch_span();
    test_g3noise_span();
    test_tcdrop_low4_margin_baseline_not_taken_on_held_tick();
    g3gate_tests();
    szct_tests();

    /* Guard 5: absolute max, immediate, no debounce. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.measurement_c = 1301.0f;
        bool tripped_now = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(tripped_now, "guard 5 max_temp trips on the very first over-limit tick");
        TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_MAX_TEMP, "reason is MAX_TEMP");
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "latched: second call reports not-newly-tripped");
        TEST_CHECK(s.is_tripped, "still tripped after the latch check");
    }

    /* Guard 5: absolute min. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.measurement_c = -25.0f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in), "guard 5 min_temp trips");
        TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_MIN_TEMP, "reason is MIN_TEMP");
    }

    /* max_temp_c == 0 means "not set" -- no ceiling, even at absurd temps. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 0.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.measurement_c = 5000.0f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "max_temp_c==0 disables guard 5's ceiling");
    }

    /* Guard 6: sensor invalid, debounced over 3 consecutive bad reads. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.sensor_ok = false;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "1st bad read: not yet tripped");
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "2nd bad read: not yet tripped");
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == true, "3rd consecutive bad read trips guard 6");
        TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_SENSOR_INVALID, "reason is SENSOR_INVALID");
    }

    /* Guard 6: a good read in between resets the debounce streak. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t bad = base_input();
        bad.sensor_ok = false;
        thermal_guard_input_t good = base_input();
        thermal_guard_tick(&s, &cfg, &bad);
        thermal_guard_tick(&s, &cfg, &bad);
        thermal_guard_tick(&s, &cfg, &good);
        TEST_CHECK(s.sensor_fault_streak == 0, "a good read resets the fault streak");
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &bad) == false, "streak restarted, needs 3 more");
    }

    /* Guard 1: heating commanded, below setpoint, not rising fast enough. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 10.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 40 && !tripped; i++) {
            /* temperature barely moves despite full commanded duty */
            in.measurement_c += 0.01f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 1 trips when commanded heat produces far less than sanity_rate_c_per_min");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
    }

    /* AUDIT_CONTROL_EXECUTOR MED-1: a pause lets the kiln cool while the guard is not ticked; after
     * thermal_guard_restart_windows() the carried window must not read that cooling as a failure, yet
     * the guard stays armed and a genuine heating failure after the resume still trips. */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 2.0f};
        for (int variant = 0; variant < 3; variant++) {
            /* variant 0: no restart (the bug: expect a false trip), 1: restart then healthy rise,
             * 2: restart then a genuine heating failure. */
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 800.0f;
            in.commanded_duty = 1.0f;
            in.measurement_c = 300.0f;
            bool tripped = false;
            for (int i = 0; i < 25 && !tripped; i++) { /* 250 s of a healthy 6 C/min climb */
                in.measurement_c += 1.0f;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(!tripped && s.progress_window_active, "pre-pause: healthy climb, window open");
            in.measurement_c -= 30.0f; /* the kiln cooled during the pause */
            if (variant != 0) {
                thermal_guard_restart_windows(&s);
                TEST_CHECK(!s.progress_window_active, "restart drops the progress window");
            }
            for (int i = 0; i < 60 && !tripped; i++) {
                if (variant != 2) {
                    in.measurement_c += 1.0f; /* healthy re-heat from the cooled temperature */
                }
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (variant == 0) {
                TEST_CHECK(tripped, "control: without a restart the cooled-down window false-trips");
            } else if (variant == 1) {
                TEST_CHECK(!tripped, "MED-1: after a restart the post-pause cooling does not false-trip");
            } else {
                TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
                           "MED-1: a genuine heating failure after the restart still trips guard 1");
            }
        }
        /* A latched trip survives a window restart (never a way to clear a fault). */
        thermal_guard_state_t s;
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.measurement_c = 1400.0f;
        thermal_guard_cfg_t cfg5 = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 2.0f};
        TEST_CHECK(thermal_guard_tick(&s, &cfg5, &in), "guard 5 trips");
        thermal_guard_restart_windows(&s);
        TEST_CHECK(s.is_tripped && s.reason == THERMAL_GUARD_TRIP_MAX_TEMP, "restart keeps a latched trip");
    }

    /* Guard 1: healthy heating (rising at/above sanity rate) never trips. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            in.measurement_c += 1.0f; /* 6C/min at dt_s=10 -- well above the 0.5C/min sanity floor */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "guard 1 does not trip on healthy heating");
    }

    /* Guard 1 relaxation (progress_rise_check_relaxed) -- autotune_engine.c's
     * "element proven" latch, see thermal_guard_input_t's own comment for
     * the bench defect this exists to fix (an honest step test approaching
     * its asymptote tripping guard 1 for "not rising" when it had already
     * proven the element heats). Tested here at the pure thermal_guard.c
     * level -- autotune_engine.c's own tests cover the latch that DRIVES
     * this flag; these prove the flag itself does what it claims. */

    /* THE CASE THE GUARD EXISTS FOR: a genuinely dead element (commanded
     * heat, zero rise, relaxation flag left false/unset exactly as it would
     * be for real -- a dead element never crosses the min-rise threshold
     * that earns the relaxation) must still trip, explicitly with the flag
     * named here even though it's the zero-init default. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        in.progress_rise_check_relaxed = false; /* explicit -- this is the case that must never be masked */
        bool tripped = false;
        for (int i = 0; i < 40 && !tripped; i++) {
            /* dead element: commanded heat, ZERO rise (not even the 0.01C
             * drift the earlier guard-1 test allows) */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "a dead element (no relaxation, no rise at all) must still trip guard 1 -- this "
                            "is the hazard the guard exists to catch and must never be maskable");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
    }

    /* THE RELAXATION ITSELF: the identical dead/flat trace, but with
     * progress_rise_check_relaxed=true throughout -- must NOT trip guard 1.
     * This is what autotune_engine.c sets once it has ALREADY proven the
     * element heats; a real autotune run never reaches this flag=true state
     * without first showing genuine rise (see the autotune_engine.c-level
     * tests), but the flag's own mechanism must behave correctly regardless
     * of how a caller arrived at it. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        in.progress_rise_check_relaxed = true;
        bool tripped = false;
        for (int i = 0; i < 40 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "progress_rise_check_relaxed=true must relax guard 1's rise requirement -- an "
                             "identical flat trace that trips above must NOT trip here");
    }

    /* SCOPE: relaxation covers guard 1 ONLY -- guard 2 (falling while
     * heating, at/above setpoint) must still trip even with
     * progress_rise_check_relaxed=true. Proves the relaxation cannot be
     * (mis)used to blind the OTHER heating-related guard in the same
     * progress window. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;   /* 2026-12-14: above-setpoint falls are overshoot recovery (exempt); */
        in.measurement_c = 600.0f; /* start AT setpoint inside the band -- guard 2's branch */
        in.commanded_duty = 1.0f;
        in.progress_rise_check_relaxed = true;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            in.measurement_c -= 0.1f; /* falling despite full commanded heat */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 2 must trip regardless of progress_rise_check_relaxed -- the relaxation "
                            "is scoped to guard 1's rise check only");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION, "reason is WRONG_DIRECTION");
    }

    /* BOUNDARY: delta == expected EXACTLY must NOT trip -- guard 1's
     * "delta < expected" is a strict-less-than on purpose (equality means
     * the zone cleared the bar). Two ticks only, both using exact-in-float
     * integers (20.0, 25.0, 300.0, 60.0, 1.0), so no float-accumulation
     * error can nudge either side of the comparison: tick 1 activates the
     * window at measurement_c=20.0; tick 2 uses dt_s=300.0 (the DEFAULT
     * 300s window in one jump) and measurement_c=25.0, giving
     * delta=5.0 == expected=(1.0 C/min * 5.0 min)=5.0 exactly. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        in.dt_s = 1.0f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "tick 1 (window activation) must not trip");
        in.dt_s = 300.0f;
        in.measurement_c = 25.0f;
        bool tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "delta (5.0C) == expected (1.0C/min * 5.0min = 5.0C) EXACTLY must NOT trip -- "
                             "equality means the zone cleared the bar, not missed it");
    }

    /* PRECISION: a genuine near-miss (delta=4.96C, expected=5.00C) that used
     * to round to the SAME "5.0C" at one decimal in the trip message --
     * making a real, correct trip look like a delta==expected boundary bug
     * to anyone reading the log (the exact confusion a bench trip produced:
     * "rose only 0.5C in 1.0min (need >=0.5C)"). Same two-tick construction
     * as the boundary test above. Confirmed to FAIL (message showed "5.0C
     * ... need >=5.0C", indistinguishable from the boundary case) against
     * the pre-fix %.1f format; restoring %.2f makes the two cases visibly
     * different -- see this task's own negative-test report for the exact
     * captured pre-fix string. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 0.55f; /* below the G1 relief duty (0.6, owner 2026-12-17) */
        in.duty_rail = 0.55f; /* G12: the zone is at its own rail (guards 1/2 judge at 0.85 of it) */
        in.dt_s = 1.0f;
        thermal_guard_tick(&s, &cfg, &in);
        in.dt_s = 300.0f;
        in.measurement_c = 24.96f;
        bool tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(tripped, "delta (4.96C) < expected (5.00C) must trip -- a genuine, if small, shortfall");
        TEST_CHECK(strstr(s.detail, "4.96") != NULL,
                  "the trip message must show enough precision (4.96, not 5.0) to prove this was a real "
                  "shortfall, not a delta==expected boundary case -- see PRECISION comment above");
        TEST_CHECK(strstr(s.detail, "5.00") != NULL, "the 'need >=' side must show the same precision");
    }

    /* Guard 2: heating commanded while at/above setpoint and falling fast --
     * a miswired zone. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 600.0f; /* at setpoint (2026-12-14: strictly above is exempt, see below) */
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            in.measurement_c -= 0.1f; /* falling despite full commanded heat */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 2 trips when heating commanded but temperature falls at setpoint");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION, "reason is WRONG_DIRECTION");
    }

    /* ---- Guard 2 owner rule 2026-12-14: (a) overshoot exemption, (b) two-window confirmation ---- */
    {   /* (a) above setpoint, duty high, 3 C/min fall: never trips */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 600.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) {
            in.measurement_c -= 0.5f; /* 3 C/min, stays above 500 */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "overshoot recovery above setpoint with duty>=0.5 and fall>1 C/min must not trip guard 2");
    }
    {   /* (a) frame: raw below setpoint but calibrated above -> exempt; same trace with no offset arms */
        for (int pass = 0; pass < 2; pass++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                       .wrong_dir_rate_c_per_min = 0.3f};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f;
            in.measurement_c = 499.0f;
            in.cal_offset_c = pass == 0 ? 5.0f : 0.0f;
            in.commanded_duty = 1.0f;
            for (int i = 0; i < 13; i++) {
                in.measurement_c -= (i == 0) ? 0.0f : 0.1f;
                thermal_guard_tick(&s, &cfg, &in);
            }
            if (pass == 0) {
                TEST_CHECK(!s.g2_armed, "calibrated reading above setpoint (raw below): exempt, must not arm");
            } else {
                TEST_CHECK(s.g2_armed, "same trace without the offset is below setpoint and must arm");
            }
        }
    }
    {   /* (b) one failing window then a decelerating fall: no trip */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 600.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 13 && !tripped; i++) {
            if (i > 0) in.measurement_c -= 0.1f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped && s.g2_armed, "first failing window only arms");
        for (int i = 0; i < 60 && !tripped; i++) {
            in.measurement_c -= 0.005f; /* 0.03 C/min: well under threshold */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a single failing window followed by a decelerating fall must not trip");
        TEST_CHECK(!s.g2_armed, "armed state clears after the passing second window");
    }
    {   /* (b) sustained fall INSIDE the 3 C band: trips on the second window, exactly first window end + 120 s.
         * Owner 2026-12-17 (E3z-G2b, C): outside the band the second check no longer trips (g1 owns it). */
        for (int outside = 0; outside < 2; outside++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                       .wrong_dir_rate_c_per_min = 0.3f};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 600.0f;
            in.measurement_c = outside ? 598.5f : 599.5f;
            in.commanded_duty = 1.0f;
            in.g2_ramp_defer = outside != 0; /* ramping: the deferral applies; dwelling (inside): unchanged */
            const float step = outside ? 0.1f : 0.06f;
            int armed_tick = -1, trip_tick = -1;
            for (int i = 1; i <= 60 && trip_tick < 0; i++) {
                if (i > 1) in.measurement_c -= step;
                bool t = thermal_guard_tick(&s, &cfg, &in);
                if (s.g2_armed && armed_tick < 0) armed_tick = i;
                if (t) trip_tick = i;
            }
            TEST_CHECK(armed_tick == 13, "first failing window (120 s) arms at tick 13");
            if (!outside) {
                TEST_CHECK(trip_tick == 25, "sustained fall inside the band trips exactly 120 s after the first window");
                TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION, "reason is WRONG_DIRECTION (not guard 1)");
            } else {
                TEST_CHECK(trip_tick == 43 && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
                           "E3z-G2b C: ramping fall that leaves the band: guard 2 defers, guard 1 trips HEATING_FAILED at tick 43");
            }
        }
    }
    for (int ramp = 0; ramp < 2; ramp++) {
        /* E3z-G2b C (narrowed to ramps): 1.3 C/min fall that STARTS inside the band (so guard 2 arms at tick 13)
         * and ends ~5 C below setpoint. Ramping: guard 2's second window defers, guard 1 trips HEATING_FAILED.
         * Dwelling: guard 2 trips WRONG_DIRECTION at the old tick 25. */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 599.9f;
        in.commanded_duty = 1.0f;
        in.g2_ramp_defer = ramp != 0;
        int armed_tick = -1, trip_tick = -1;
        for (int i = 1; i <= 80 && trip_tick < 0; i++) {
            if (i > 1) in.measurement_c -= 0.2167f; /* 1.3 C/min at dt 10 s */
            bool t = thermal_guard_tick(&s, &cfg, &in);
            if (s.g2_armed && armed_tick < 0) armed_tick = i;
            if (t) trip_tick = i;
        }
        TEST_CHECK(armed_tick == 13, "E3z-G2b C: guard 2 armed inside the band at tick 13");
        if (ramp) {
            TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED && trip_tick == G2B_RAMP_HF_TICK,
                       "E3z-G2b C: ramping 1.3 C/min fall: no WRONG_DIRECTION, guard 1 trips HEATING_FAILED at the expected tick");
        } else {
            TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION && trip_tick == 25,
                       "E3z-G2b C: dwelling 1.3 C/min fall: guard 2 trips WRONG_DIRECTION at the old tick 25");
        }
    }
    {   /* (b) armed state cleared when duty drops below 0.5 */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 598.5f;
        in.commanded_duty = 1.0f;
        for (int i = 1; i <= 13; i++) {
            if (i > 1) in.measurement_c -= 0.1f;
            thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.g2_armed, "precondition: armed");
        in.commanded_duty = 0.2f;
        thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!s.g2_armed, "armed state clears when the duty>=0.5 window drops");
        in.commanded_duty = 1.0f;
        in.measurement_c = 600.0f; /* fresh window starts inside the band and stays inside it (E3z-G2b C) */
        int trip_tick = -1;
        for (int i = 1; i <= 40 && trip_tick < 0; i++) {
            in.measurement_c -= 0.06f;
            if (thermal_guard_tick(&s, &cfg, &in)) trip_tick = i;
        }
        /* fresh window: arms at its tick 13, second check trips at tick 25. A stale armed state would have
         * tripped at tick 12 (and 11 ticks < 120 s proves nothing, hence the long run). */
        TEST_CHECK(trip_tick == 25, "after a duty drop the new window needs its own two windows: trip at tick 25");
    }
    {   /* NaN fails closed: NaN offset = 0, NaN setpoint is not exempt */
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        for (int pass = 0; pass < 2; pass++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = pass == 0 ? 600.0f : NAN;
            in.cal_offset_c = pass == 0 ? NAN : 0.0f;
            in.measurement_c = 599.0f;
            in.commanded_duty = 1.0f;
            for (int i = 1; i <= 13; i++) {
                if (i > 1) in.measurement_c -= 0.1f;
                thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(s.g2_armed, pass == 0 ? "NaN cal offset is treated as 0 (below setpoint: arms)"
                                             : "NaN setpoint is not exempt (arms)");
        }
    }
    {   /* second check uses the same min(raw, lead-compensated) delta as the first window */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 599.0f; /* raw flat; the fall is only visible in the compensated reading */
        in.commanded_duty = 1.0f;
        int trip_tick = -1;
        for (int i = 1; i <= 40 && trip_tick < 0; i++) {
            in.lead_c = (i >= 13 ? -1.0f : 0.0f) + (i >= 25 ? -1.0f : 0.0f);
            if (thermal_guard_tick(&s, &cfg, &in)) trip_tick = i;
        }
        TEST_CHECK(trip_tick == 25, "fall visible only in the lead-compensated reading arms and trips on the second window");
    }
    {   /* rule (a) also at the second-check trip: setpoint drops below the reading while armed */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 598.5f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 1; i <= 13; i++) {
            if (i > 1) in.measurement_c -= 0.1f;
            tripped |= thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.g2_armed && !tripped, "precondition: armed");
        in.setpoint_c = 590.0f; /* profile stepped down: reading is now above setpoint */
        for (int i = 14; i <= 30 && !tripped; i++) {
            in.measurement_c -= 0.1f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "second check does not trip while the reading is above the (lowered) setpoint");
    }
    {   /* restart_windows clears the armed second check */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 598.5f;
        in.commanded_duty = 1.0f;
        in.lead_c = -0.5f;
        for (int i = 1; i <= 13; i++) {
            if (i > 1) in.measurement_c -= 0.1f;
            thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(s.g2_armed, "precondition: armed");
        thermal_guard_restart_windows(&s);
        TEST_CHECK(!s.g2_armed && s.g2_elapsed_s == 0.0f && s.g2_start_c == 0.0f && s.g2_start_lead_c == 0.0f,
                   "thermal_guard_restart_windows clears the guard-2 armed state");
    }
    {   /* dead element at a settled hold (600 C, exponential cool-down): some guard trips promptly */
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.measurement_c = 600.0f;
        in.commanded_duty = 1.0f;
        int trip_tick = -1;
        for (int i = 1; i <= 200 && trip_tick < 0; i++) {
            in.measurement_c -= (in.measurement_c - 20.0f) * (10.0f / 6000.0f); /* tau 6000 s, ~5.8 C/min */
            if (thermal_guard_tick(&s, &cfg, &in)) trip_tick = i;
        }
        TEST_CHECK(trip_tick > 0 && trip_tick <= 40, "dead element at a settled hold trips within ~400 s");
    }

    /* Guard 3: runaway -- heat commanded off but temperature keeps rising
     * (welded contact / shorted SSR). */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.0f;
        in.measurement_c = 200.0f;
        bool tripped = false;
        for (int i = 0; i < 40 && !tripped; i++) {
            in.measurement_c += 3.0f; /* rising with heat supposedly off */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 3 trips on sustained rise with commanded_duty==0");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY, "reason is RUNAWAY");
    }

    /* SR-10: positive duty rendered as relay OFF for the window arms guard 3;
     * the same rise with relay_held_off=false (relay really pulsing) must not. */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        for (int held = 0; held < 2; held++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.commanded_duty = 0.05f;
            in.relay_held_off = held != 0;
            in.measurement_c = 200.0f;
            bool tripped = false;
            for (int i = 0; i < 40 && !tripped; i++) {
                in.measurement_c += 3.0f;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (held) {
                TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY,
                           "SR-10 guard 3 trips on rise with positive duty but relay held off");
            } else {
                TEST_CHECK(!tripped,
                           "SR-10 guard 3 stays disarmed at positive duty when relay is not held off");
            }
        }
    }

    /* Guard 3: heat off and temperature holding steady never trips. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.0f;
        in.measurement_c = 200.0f;
        bool tripped = false;
        for (int i = 0; i < 40 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "guard 3 does not trip on a normal cooldown/idle hold");
    }

    /* ---- g3lag 2026-12-19: guard 3 lag/coupling/CT behaviour ---- */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_input_t in;
        bool tripped;
        int tick;

        /* (a) incident replay: tubed TC, response ~140 s, coasting rise ~1.5 C/min decaying, neighbours at 0.25. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 45.0f;
        in.no_setpoint = true; /* isolate guard 3 from guard 4's drift timer */
        in.response_time_s = 140.0f;
        in.other_zones_duty = 0.25f;
        tripped = false;
        for (tick = 1; tick <= 150 && !tripped; tick++) {
            in.measurement_c = 45.0f + 6.0f * (1.0f - expf(-(float)(tick * 10) / 240.0f));
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "g3lag (a) incident replay: decaying coast of a tubed TC with neighbours driven does not trip guard 3");

        /* (b) welded relay, sustained rise, no model/CT: trips within the capped window. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        tripped = false;
        for (tick = 1; tick <= 200 && !tripped; tick++) {
            in.measurement_c += 0.25f; /* 1.5 C/min, never decays */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY, "g3lag (b) welded relay with a sustained rise trips guard 3");
        /* G3NOISE: the rate is the slope over three 60 s windows, first verdict at the third close: +60 s. Before: tick 36..46. */
        TEST_CHECK(tripped && tick - 1 >= 42 && tick - 1 <= 52, "g3lag (b) ...after the 300 s rate settle and three 60 s windows, long before the 20 C margin (tick 81)");
        TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL, "g3lag (b) ...by the rate path");

        /* (c) CT current with the relay off trips after the fully-off wait + 60 s sustained. */
        thermal_guard_reset(&s);
        in = base_input();
        in.ct_evidence = true;
        in.ct_current_a = 15.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 30 && !tripped; tick++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "element current is flowing") != NULL, "g3lag (c) CT current with the relay off trips");
        TEST_CHECK(tripped && tick - 1 >= 9 && tick - 1 <= 12, "g3lag (c) ...only after the fully-off wait and the 60 s sustain");

        /* (c2) CT still decaying (drops under threshold before the sustain ends) does not trip. */
        thermal_guard_reset(&s);
        in = base_input();
        in.ct_evidence = true;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 60 && !tripped; tick++) {
            in.ct_current_a = (tick <= 6) ? 15.0f : 0.3f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "g3lag (c2) CT reading that falls away after relay-open does not trip");

        /* (d) CT 0 A + non-decaying rise: no rate trip; the margin backstop still trips. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        in.ct_evidence = true;
        in.ct_veto = true; /* the CT has shown on-current this run: the rate path stands down */
        in.ct_current_a = 0.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 70 && !tripped; tick++) {
            in.measurement_c += 0.25f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "g3lag (d) CT at 0 A: a rising reading does not trip the rate path");
        for (; tick <= 300 && !tripped; tick++) {
            in.measurement_c += 0.25f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") == NULL, "g3lag (d) ...but the margin backstop still trips (G3MARGIN: at the configured margin plus 40 C with the CT live)");

        /* (d2) M1: CT usable (can trip on current) but never seen on-current this run (no veto): it cannot veto the rate path. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        in.ct_evidence = true;
        in.ct_veto = false;
        in.ct_current_a = 0.0f; /* broken CT wire / wrong conductor: reads 0 A */
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 70 && !tripped; tick++) {
            in.measurement_c += 0.25f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL, "g3lag (d2) a CT with no plausibility veto does not suppress the rate path");

        thermal_guard_cfg_t cfg_g = cfg; /* the reading drifts far from the setpoint here: keep guard 4 out of the way */
        cfg_g.drift_hysteresis_c = 1000.0f;
        /* G3MARGIN: a CT seen live this run that reads no current through the off-window moves the absolute margin to the configured one plus 40 C (60 C at the default);
         * the rate path is already stood down by the same veto. 0.25 C/tick at 10 s per tick: 20 C would be tick 81, 60 C is tick 241. */
        thermal_guard_reset(&s);
        in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 100.0f;
        in.ct_evidence = true;
        in.ct_veto = true;
        in.ct_current_a = 0.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 300 && !tripped; tick++) {
            in.measurement_c += 0.25f;
            tripped = thermal_guard_tick(&s, &cfg_g, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") == NULL && tick - 1 >= 241 && tick - 1 <= 243,
                   "G3MARGIN CT live and reading 0 A: the margin trips only at configured + 40 C (60 C, tick 241), not at 20 C (tick 81)");

        /* the CT stops being usable mid-window (stale link: ct_evidence false): the veto drops, the configured margin acts again. */
        thermal_guard_cfg_t cfg_l = cfg_g;
        cfg_l.runaway_rate_c_per_min = 100.0f; /* only the margin may act in this case */
        thermal_guard_reset(&s);
        in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 100.0f;
        in.ct_evidence = true;
        in.ct_veto = true;
        in.ct_current_a = 0.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 300 && !tripped; tick++) {
            if (tick == 40) in.ct_evidence = false, in.ct_stale = true; /* 9.75 C risen */
            in.measurement_c += 0.25f;
            tripped = thermal_guard_tick(&s, &cfg_l, &in);
        }
        TEST_CHECK(tripped && tick - 1 >= 81 && tick - 1 <= 83, "G3MARGIN CT lost mid off-window: the 20 C margin acts as today (tick 81)");

        /* a CT that reads a current at or above the weld threshold does not veto anything: the margin stays 20 C (and the current path may act first). */
        thermal_guard_reset(&s);
        in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 100.0f;
        in.ct_evidence = true;
        in.ct_veto = true;
        in.ct_current_a = 14.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 100 && !tripped; tick++) {
            in.measurement_c += 2.5f; /* 15 C/min */
            tripped = thermal_guard_tick(&s, &cfg_g, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "element current") != NULL && tick - 1 >= 9 && tick - 1 <= 11, "G3MARGIN a CT showing current: the weld is caught through the current path (wait plus sustain, about 90 s) and the detail names the element current");

        /* a CT never seen live this run (no veto): margin 20 C. */
        thermal_guard_reset(&s);
        in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 100.0f;
        in.ct_evidence = true;
        in.ct_veto = false;
        in.ct_current_a = 0.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 100 && !tripped; tick++) {
            in.measurement_c += 2.5f;
            tripped = thermal_guard_tick(&s, &cfg_g, &in);
        }
        TEST_CHECK(tripped && tick - 1 >= 13 && tick - 1 <= 14, "G3MARGIN a CT not proven live this run does not move the margin");

        /* no CT at all: bit-identical to the pre-change margin (tick 13). */
        thermal_guard_reset(&s);
        in = base_input();
        in.setpoint_c = 1000.0f;
        in.measurement_c = 100.0f;
        tripped = false;
        for (tick = 1; tick <= 100 && !tripped; tick++) {
            in.measurement_c += 2.5f;
            tripped = thermal_guard_tick(&s, &cfg_g, &in);
        }
        TEST_CHECK(tripped && tick - 1 >= 13 && tick - 1 <= 14, "G3MARGIN a zone without a CT keeps the 20 C margin");

        /* current flowing (at or above the weld threshold) never extends the margin: with a short configured settle the margin acts before the
         * 90 s current path could. */
        {
            thermal_guard_cfg_t cfg_o = cfg_g;
            cfg_o.off_settle_s = 30.0f;
            thermal_guard_reset(&s);
            in = base_input();
            in.setpoint_c = 1000.0f;
            in.measurement_c = 100.0f;
            in.ct_evidence = true;
            in.ct_veto = true;
            in.ct_current_a = 14.0f;
            in.ct_weld_threshold_a = 3.8f;
            tripped = false;
            for (tick = 1; tick <= 60 && !tripped; tick++) {
                in.measurement_c += 8.0f;
                tripped = thermal_guard_tick(&s, &cfg_o, &in);
            }
            TEST_CHECK(tripped && tick - 1 <= 5, "G3MARGIN current at or above the weld threshold keeps the configured margin (trips at the 30 s settle, before the current path)");
        }

        /* a blind thermocouple (frozen reading, heat on) is caught at exactly the same tick with the veto active as without it. */
        {
            int trip_tick[2] = {0, 0};
            for (int v = 0; v < 2; v++) {
                thermal_guard_cfg_t cfg_f = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
                thermal_guard_reset(&s);
                in = base_input();
                in.commanded_duty = 1.0f;
                in.measurement_c = 300.0f;
                in.ct_evidence = v != 0, in.ct_veto = v != 0, in.ct_current_a = 14.0f, in.ct_weld_threshold_a = 3.8f;
                bool ft = false;
                for (tick = 1; tick <= 70 && !ft; tick++) ft = thermal_guard_tick(&s, &cfg_f, &in);
                trip_tick[v] = ft && s.reason == THERMAL_GUARD_TRIP_FROZEN ? tick - 1 : -1;
            }
            TEST_CHECK(trip_tick[0] > 0 && trip_tick[0] == trip_tick[1], "G3MARGIN guard 7 catches a blind thermocouple at the same tick with the CT veto active");
        }

        /* G3MARGIN M1: the widened margin survives a short CT outage and a single current sample. 1 s ticks: 0.3 C/tick to a 31 C rise by tick 103 (past
         * the 120 s settle only at tick 121), then the reading holds so only the margin can act (rate path out of the way, guard 4 out of the way). */
        {
            thermal_guard_cfg_t cfg_m = cfg_l;
            for (int variant = 0; variant < 5; variant++) {
                /* 0: stale for 2 ticks; 1: stale for 15 ticks (longer than the 10 s reset); 2: one above-threshold sample;
                 * 3: current above threshold for 15 ticks (sustained past the 10 s un-widen); 4: no CT disturbance (the control) */
                thermal_guard_reset(&s);
                in = base_input();
                in.dt_s = 1.0f;
                in.setpoint_c = 1000.0f;
                in.measurement_c = 100.0f;
                in.ct_evidence = true;
                in.ct_veto = true;
                in.ct_current_a = 0.0f;
                in.ct_weld_threshold_a = 3.8f;
                tripped = false;
                for (tick = 1; tick <= 160 && !tripped; tick++) {
                    if (tick <= 103) in.measurement_c += 0.3f;
                    const bool d = tick >= 125 && ((variant == 0 && tick <= 126) || (variant == 1 && tick <= 139) || (variant == 2 && tick == 125) ||
                                                   (variant == 3 && tick <= 139));
                    in.ct_stale = d && (variant == 0 || variant == 1);
                    in.ct_evidence = !in.ct_stale;
                    in.ct_current_a = (d && (variant == 2 || variant == 3)) ? 14.0f : 0.0f;
                    tripped = thermal_guard_tick(&s, &cfg_m, &in);
                }
                const int tt_m = tick - 1;
                if (variant == 0) {
                    TEST_CHECK(!tripped, "G3MARGIN M1 CT stale for 2 ticks at a 31 C rise does not trip (the widened margin is kept)");
                } else if (variant == 1) {
                    TEST_CHECK(tripped && strstr(s.detail, "rose") != NULL && tt_m >= 135 && tt_m <= 138,
                               "G3MARGIN M1 CT lost longer than the stale reset at a 31 C rise trips on the configured margin");
                } else if (variant == 2) {
                    TEST_CHECK(!tripped, "G3MARGIN M1 one above-threshold current sample at a 31 C rise does not trip");
                } else if (variant == 3) {
                    TEST_CHECK(tripped && strstr(s.detail, "rose") != NULL && tt_m >= 134 && tt_m <= 138,
                               "G3MARGIN M1 current at or above the threshold sustained 10 s drops the margin back to the configured value");
                } else {
                    TEST_CHECK(!tripped, "G3MARGIN M1 control: no CT disturbance at a 31 C rise does not trip");
                }
            }
            /* sustained current from the start of the window: the current path trips at its own wait plus sustain, the same tick with the veto
             * latch set or not (the margin never widens on a CT that shows current). */
            int ct_tick[2] = {0, 0};
            bool ct_by_current[2] = {false, false};
            for (int v = 0; v < 2; v++) {
                thermal_guard_reset(&s);
                in = base_input();
                in.dt_s = 1.0f;
                in.setpoint_c = 1000.0f;
                in.measurement_c = 100.0f;
                in.ct_evidence = true;
                in.ct_veto = v != 0;
                in.ct_current_a = 14.0f;
                in.ct_weld_threshold_a = 3.8f;
                tripped = false;
                for (tick = 1; tick <= 200 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg_m, &in);
                ct_tick[v] = tripped ? tick - 1 : -1;
                ct_by_current[v] = tripped && strstr(s.detail, "element current") != NULL;
            }
            TEST_CHECK(ct_by_current[0] && ct_by_current[1] && ct_tick[0] == ct_tick[1] && ct_tick[0] >= 89 && ct_tick[0] <= 93,
                       "G3MARGIN M1 sustained current trips through the current path at its own wait plus sustain, unchanged by the veto");
        }

        /* G3MARGIN L3: the widened margin is the configured one plus 40 C, not a multiple (a 50 C margin does not become 150 C, a 7 C margin gets 47 C). */
        {
            const float margins[2] = {50.0f, 7.0f};
            for (int mi = 0; mi < 2; mi++) {
                thermal_guard_cfg_t cfg_a = cfg_l;
                cfg_a.runaway_margin_c = margins[mi];
                cfg_a.off_settle_s = 10.0f;
                thermal_guard_reset(&s);
                in = base_input();
                in.setpoint_c = 1000.0f;
                in.measurement_c = 100.0f;
                in.ct_evidence = true;
                in.ct_veto = true;
                in.ct_current_a = 0.0f;
                in.ct_weld_threshold_a = 3.8f;
                tripped = false;
                for (tick = 1; tick <= 600 && !tripped; tick++) {
                    in.measurement_c += 1.0f; /* 1 C per 10 s tick */
                    tripped = thermal_guard_tick(&s, &cfg_a, &in);
                }
                const int want = (int)(margins[mi] + THERMAL_GUARD_MARGIN_CT_EXTRA_C);
                TEST_CHECK(tripped && tick - 1 >= want && tick - 1 <= want + 3,
                           "G3MARGIN L3 the widened margin is the configured margin plus 40 C (50 -> 90, 7 -> 47)");
            }
        }

        /* G3MARGIN L5: guard 7 runs only with duty > 0, so a blind thermocouple is judged when heat comes back on: heat off 100 ticks frozen with the CT
         * live at 0 A (nothing trips, with or without the veto), then heat on: FROZEN at the same tick with and without the veto. */
        {
            int trip_tick2[2] = {0, 0};
            bool quiet_off[2] = {false, false};
            for (int v = 0; v < 2; v++) {
                thermal_guard_cfg_t cfg_f = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f, .drift_hysteresis_c = 1000.0f};
                thermal_guard_reset(&s);
                in = base_input();
                in.dt_s = 1.0f;
                in.setpoint_c = 300.0f;
                in.commanded_duty = 0.0f;
                in.measurement_c = 300.0f;
                in.ct_evidence = v != 0, in.ct_veto = v != 0, in.ct_current_a = 0.0f, in.ct_weld_threshold_a = 3.8f;
                bool ft = false;
                for (tick = 1; tick <= 100 && !ft; tick++) ft = thermal_guard_tick(&s, &cfg_f, &in);
                quiet_off[v] = !ft;
                in.commanded_duty = 1.0f;
                for (tick = 1; tick <= 900 && !ft; tick++) ft = thermal_guard_tick(&s, &cfg_f, &in);
                trip_tick2[v] = ft && s.reason == THERMAL_GUARD_TRIP_FROZEN ? tick - 1 : -1;
            }
            TEST_CHECK(quiet_off[0] && quiet_off[1] && trip_tick2[0] > 0 && trip_tick2[0] == trip_tick2[1],
                       "G3MARGIN guard 7 catches a blind thermocouple when heat comes back on at the same tick with the CT veto active");
        }

        /* (e) rate-path settle = max(configured 120 s, 300 s, 2 x response), capped 900 s. The margin is out of the way
         * (500 C) so only the rate path can trip. 0.25 C/tick = 1.5 C/min, never decays. Trip tick = settle/10 + 12. */
        thermal_guard_cfg_t cfg_e = cfg;
        cfg_e.runaway_margin_c = 500.0f;
        int tt[4] = {0, 0, 0, 0};
        const float resp_e[4] = {0.0f, 50.0f, 200.0f, 1000.0f};
        for (int v = 0; v < 4; v++) {
            thermal_guard_reset(&s);
            in = base_input();
            in.measurement_c = 100.0f;
            in.response_time_s = resp_e[v];
            tripped = false;
            for (tick = 1; tick <= 400 && !tripped; tick++) {
                in.measurement_c += 0.25f;
                tripped = thermal_guard_tick(&s, &cfg_e, &in);
            }
            tt[v] = tripped ? tick - 1 : 9999;
        }
        /* G3NOISE +60 s (third window close). Before: 40..45, 50..56, 100..106; the equality pin on tt[1] is unchanged. */
        TEST_CHECK(tt[0] >= 46 && tt[0] <= 51, "g3lag (e) no model, no autotune: the 300 s floor (rate path trips at about tick 48)");
        TEST_CHECK(tt[1] == tt[0], "g3lag (e) a response of 50 s is under the floor (2 x 50 = 100 s < 300 s): same as unknown");
        TEST_CHECK(tt[2] >= 56 && tt[2] <= 62, "g3lag (e) response 200 s: settle 2 x 200 = 400 s (factor 2, not 3)");
        TEST_CHECK(tt[3] >= 106 && tt[3] <= 112, "g3lag (e) a huge response is capped at 900 s");

        /* (e2) decay factor 0.8 pinned from both sides. G3NOISE: the first verdict needs three windows and calls a coast only two successive falls (each window under 0.8 x the one before; a
         * single comparison is decided by reading noise). Windows (C/min): v0 3.0, 2.25, 1.91 (0.75 then 0.85: not a coast, trips); v1 3.0, 2.25, 1.69 (0.75 then 0.75: coast, no trip);
         * v2 3.0, 2.55, 1.91 (0.85 then 0.75: not a coast, trips). Before (one comparison, two windows): 2.0 then 1.7 trips / 1.5 no trip. Every span slope is above 1.0 C/min. */
        for (int v = 0; v < 3; v++) {
            const float rates[3][3] = {{3.0f, 2.25f, 1.9125f}, {3.0f, 2.25f, 1.6875f}, {3.0f, 2.55f, 1.9125f}};
            thermal_guard_reset(&s);
            in = base_input();
            in.measurement_c = 100.0f;
            tripped = false;
            for (tick = 1; tick <= 31; tick++) (void)thermal_guard_tick(&s, &cfg_e, &in);
            for (int w = 0; w < 3; w++)
                for (int k = 0; k < 6 && !tripped; k++) { in.measurement_c += rates[v][w] / 6.0f; tripped = thermal_guard_tick(&s, &cfg_e, &in); }
            if (v == 1) TEST_CHECK(!tripped, "g3lag (e2) two successive falls of 0.75 x the previous window are a decaying coast: no trip");
            else TEST_CHECK(tripped, v ? "g3lag (e2) a first fall of 0.85 x is not decaying: trips" : "g3lag (e2) a last window of 0.85 x the previous one is not decaying: trips");
        }

        /* (f) sheath lead no longer used: flat measured reading with a large lead term never trips. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        tripped = false;
        for (tick = 1; tick <= 150 && !tripped; tick++) {
            in.lead_c = 1.0f * (float)tick;
            in.no_setpoint = true;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "g3lag (f) guard 3 ignores the lag-compensated (lead) term");

        /* (g) neighbour heat: rate trips only above half the zone's own full-power rate. */
        for (int known = 0; known < 2; known++) {
            thermal_guard_reset(&s);
            in = base_input();
            in.measurement_c = 100.0f;
            in.other_zones_duty = 0.5f;
            in.full_power_rate_c_per_min = known ? 2.0f : 0.0f;
            tripped = false;
            for (tick = 1; tick <= 75 && !tripped; tick++) {
                in.measurement_c += 0.25f; /* 1.5 C/min: margin (20 C) not reached in 75 ticks */
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (known) {
                TEST_CHECK(tripped, "g3lag (g) neighbours driven: rise above half the full-power rate still trips");
            } else {
                TEST_CHECK(!tripped, "g3lag (g) neighbours driven, full-power rate unknown: no rate trip");
            }
        }

        /* (h) CT threshold is independent of the stored normal current (stale 2x either way): the
         * producer passes max(i_present_a, floor), so 13 A real current trips whatever 7.6/26 A is stored,
         * and a 0.5 A residual never does. */
        for (int case_i = 0; case_i < 4; case_i++) {
            float real_a = (case_i < 2) ? 13.0f : 0.5f;
            thermal_guard_reset(&s);
            in = base_input();
            in.ct_evidence = true;
            in.ct_current_a = real_a;
            in.ct_weld_threshold_a = 3.8f; /* i_present_a; stored normal (7.6 or 26 A) is not an input */
            tripped = false;
            for (tick = 1; tick <= 30 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg, &in);
            TEST_CHECK(tripped == (real_a > 1.0f), "g3lag (h) CT weld verdict does not depend on a stale normal current");
        }

        /* (i) high duty: welded relay at 0.95 -> guard 3 inactive; PID drops duty to 0 -> CT path trips. */
        thermal_guard_cfg_t cfg_hi = cfg;
        cfg_hi.max_temp_c = 1300.0f;
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        in.setpoint_c = 400.0f;
        in.ct_evidence = true;
        in.ct_current_a = 15.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        in.commanded_duty = 0.95f;
        for (tick = 1; tick <= 100 && !tripped; tick++) {
            in.measurement_c += 0.2f;
            tripped = thermal_guard_tick(&s, &cfg_hi, &in);
        }
        TEST_CHECK(!tripped, "g3lag (i) at duty 0.95 guard 3 is not active");
        in.commanded_duty = 0.0f;
        for (tick = 1; tick <= 30 && !tripped; tick++) {
            tripped = thermal_guard_tick(&s, &cfg_hi, &in);
        }
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY && strstr(s.detail, "element current") != NULL,
                   "g3lag (i) once the PID commands duty 0 the CT path catches the welded relay");

        /* (j) a short off gap inside a PWM cycle is never judged. */
        thermal_guard_reset(&s);
        in = base_input();
        in.ct_evidence = true;
        in.ct_current_a = 15.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 100 && !tripped; tick++) {
            in.commanded_duty = (tick % 3 == 0) ? 0.0f : 0.5f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "g3lag (j) short off gaps inside a PWM cycle are never judged");
    }

    /* ---- g3lag follow-ups: decay test, two-window rule, stale CT link ---- */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_input_t in;
        bool tripped;
        int tick;

        /* (k) decay test: every 60 s window is above the rate threshold (1 C/min) but each is below 0.8 x the one
         * before (3.0, 2.1, 1.47, 1.03 C/min) -- a coasting zone, never a weld. Catches a removed decay test. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        tripped = false;
        /* G3NOISE-FIX: six windows (was four, which ended before the fourth close): the span verdicts at windows 4 and 5 (1.53, 1.17 C/min) are each below 0.8 x the verdict before, so only the span decay test holds them (negtest: span_decaying forced false trips here). */
        const float win_rise_c[6] = {3.0f, 2.1f, 1.47f, 1.03f, 1.0f, 0.9f};
        for (tick = 1; tick <= 30 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg, &in); /* 300 s settle, flat */
        for (int w = 0; w < 6 && !tripped; w++) {
            for (int k = 0; k < 6 && !tripped; k++) {
                in.measurement_c += win_rise_c[w] / 6.0f;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
        }
        TEST_CHECK(!tripped, "g3lag (k) rise above the threshold but decaying window to window does not trip");

        /* (k2) the coast exception is for the FIRST span verdict only: windows 0.2 0.4 0.1 1.7 1.0 0.6 C/min give span verdicts 0.57, 0.73, 0.93(held), then 1.10
         * C/min at the sixth close, where the last two windows fall twice (0.6 < 0.8 x 1.0 < 0.8 x 1.7): a real weld rise that the exception, if applied at every verdict, would hide. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        tripped = false;
        for (tick = 1; tick <= 31; tick++) (void)thermal_guard_tick(&s, &cfg, &in); /* 31st tick sets the first window baseline */
        const float k2_rise_c[6] = {0.2f, 0.4f, 0.1f, 1.7f, 1.0f, 0.6f};
        for (int w = 0; w < 6 && !tripped; w++) {
            for (int k = 0; k < 6 && !tripped; k++) {
                in.measurement_c += k2_rise_c[w] / 6.0f;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL, "g3lag (k2) the coast exception is not applied after the first span verdict (a rising span trips though the last windows fall)");

        /* (k3) G3NOISE-FIX: the span is 180 s, so it counts as coupled when the neighbours drove ANY of its three windows. A healthy zone off
         * but heated by its neighbours at 1.5 C/min (below half its own full-power rate 8 C/min, so the coupled rule blocks the rate path) whose neighbours fall below
         * 0.3 duty (ramp to hold corner) at tick 21 of the window clock must not be judged uncoupled at the next window closes: closes at ticks 7 13 19 25 31 37, the
         * last of the three windows driven by the neighbours is the one closing at 25, so the first unblocked close is 37 (before the fix: 25). */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        in.full_power_rate_c_per_min = 8.0f;
        in.other_zones_duty = 0.6f;
        tripped = false;
        for (tick = 1; tick <= 30; tick++) (void)thermal_guard_tick(&s, &cfg, &in);
        int k3_trip = 0;
        for (int k = 1; k <= 60 && !tripped; k++) {
            in.other_zones_duty = (k <= 21) ? 0.6f : 0.05f;
            in.measurement_c += 1.5f / 6.0f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
            if (tripped) k3_trip = k;
        }
        TEST_CHECK(tripped && k3_trip >= 36 && k3_trip <= 38, "g3lag (k3) neighbours cut their duty: the rise they drove stays coupled for the 180 s span (trips at the third uncoupled close, not the first)");

        /* (l) the same rates NOT decaying (constant 2 C/min) must trip, and only on the THIRD complete window. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        tripped = false;
        for (tick = 1; tick <= 30; tick++) (void)thermal_guard_tick(&s, &cfg, &in);
        int trip_tick = 0;
        for (int k = 1; k <= 40 && !tripped; k++) {
            in.measurement_c += 2.0f / 6.0f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
            if (tripped) trip_tick = k;
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL, "g3lag (l) a constant 2 C/min rise trips by rate");
        TEST_CHECK(tripped && trip_tick > 18 && trip_tick <= 20, /* G3NOISE: before 12 < tick <= 14 (two windows) */
                   "g3lag (l) ...only after THREE complete 60 s windows (never on the first two)");

        /* (m) stale CT link: the producer withholds ct_evidence (age over 3 s), so the guard sees no CT and falls back
         * to the temperature path -- a welded rise still trips by rate and the stale current value is ignored. */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        in.ct_evidence = false;
        in.ct_current_a = 0.0f;       /* stale / unknown: must not suppress the rate path */
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 120 && !tripped; tick++) {
            in.measurement_c += 0.25f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL, "g3lag (m) without CT evidence (stale link) the temperature path trips");
        /* ...and a stale 15 A reading with ct_evidence false never trips by current. */
        thermal_guard_reset(&s);
        in = base_input();
        in.ct_evidence = false;
        in.ct_current_a = 15.0f;
        in.ct_weld_threshold_a = 3.8f;
        tripped = false;
        for (tick = 1; tick <= 60 && !tripped; tick++) tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "g3lag (m) a CT value without ct_evidence is never judged");
    }

    /* ---- g3lag review fixes H1, M2, M3, L8 ---- */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_state_t s;
        thermal_guard_input_t in;
        bool tripped;
        int tick;

        /* (n) H1: the 20 C margin is judged from the configured off_settle_s (120 s), NOT from the long rate settle:
         * a weld rising 15 C/min is caught at about 130 s whatever the response time. */
        for (int v = 0; v < 2; v++) {
            thermal_guard_reset(&s);
            in = base_input();
            in.measurement_c = 100.0f;
            in.response_time_s = v ? 450.0f : 0.0f;
            tripped = false;
            for (tick = 1; tick <= 100 && !tripped; tick++) {
                in.measurement_c += 2.5f; /* 15 C/min */
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(tripped && strstr(s.detail, "rate") == NULL && tick - 1 >= 13 && tick - 1 <= 14,
                       "g3lag (n) margin trips at the configured 120 s settle (tick 13) while the rate path is still settling");
        }

        /* (p) M2: with the neighbours driven (0.5) the rate gate is half the zone's full-power rate AT ITS TEMPERATURE.
         * Model rate 4 C/min at this temperature: a 3 C/min weld trips (3 > 2); under the old K/tau (15 C/min) it did not. */
        thermal_guard_cfg_t cfg_m = cfg;
        cfg_m.runaway_margin_c = 500.0f;
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 1250.0f;
        in.other_zones_duty = 0.5f;
        in.full_power_rate_c_per_min = 4.0f;
        tripped = false;
        for (tick = 1; tick <= 100 && !tripped; tick++) {
            in.measurement_c += 0.5f; /* 3 C/min */
            tripped = thermal_guard_tick(&s, &cfg_m, &in);
        }
        TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL && tick - 1 >= 26 && tick - 1 <= 34, /* G3NOISE +60 s; before 20..28 */
                   "g3lag (p) 1250 C, neighbours driven, model rate at temperature 4 C/min: a 3 C/min rise trips by rate (settle 120 s: about tick 29)");

        /* (s) the rate-path settle falls with the temperature at the start of the window: full (max(120, 300, 2 x response), cap 900)
         * at or below 600 C, the configured 120 s at or above 900 C, linear between. Trip tick = settle / 10 + 18 (G3NOISE: was + 12, the rate verdict needs three windows). */
        {
            const float temps[5] = {500.0f, 600.0f, 750.0f, 900.0f, 1250.0f};
            const float resps[3] = {0.0f, 200.0f, 450.0f};
            const float longs[3] = {300.0f, 400.0f, 900.0f};
            const float wts[5] = {1.0f, 1.0f, 0.5f, 0.0f, 0.0f};
            for (int ri = 0; ri < 3; ri++) {
                for (int ti = 0; ti < 5; ti++) {
                    const float settle = 120.0f + (longs[ri] - 120.0f) * wts[ti];
                    thermal_guard_cfg_t cfg_s = cfg;
                    cfg_s.runaway_margin_c = 5000.0f;
                    thermal_guard_reset(&s);
                    in = base_input();
                    in.measurement_c = temps[ti];
                    in.response_time_s = resps[ri];
                    in.no_setpoint = true;
                    tripped = false;
                    for (tick = 1; tick <= 400 && !tripped; tick++) {
                        in.measurement_c += 0.25f;
                        tripped = thermal_guard_tick(&s, &cfg_s, &in);
                    }
                    const int want = (int)(settle / 10.0f) + 18; /* before + 12 */
                    TEST_CHECK(tripped && tick - 1 >= want - 2 && tick - 1 <= want + 3,
                               "g3lag (s) rate-path settle = 120 + (long - 120) x clamp((900 - T) / 300) at 500/600/750/900/1250 C for response unknown/200/450 s");
                }
            }
        }
        /* (s2) a 2 C/min weld at 1250 C, neighbours at 0.5: with a known model (full-power rate 4 C/min at temperature) it trips
         * by rate at the configured 120 s settle (tick ~24 = 240 s); with NO model the rate path is off while the neighbours are
         * driven (documented rule), so only the margin (here set out of reach) or the CT could trip. */
        for (int known = 0; known < 2; known++) {
            thermal_guard_cfg_t cfg_s = cfg;
            cfg_s.runaway_margin_c = 5000.0f;
            thermal_guard_reset(&s);
            in = base_input();
            in.measurement_c = 1250.0f;
            in.no_setpoint = true;
            in.other_zones_duty = 0.5f;
            in.full_power_rate_c_per_min = known ? 4.0f : 0.0f;
            tripped = false;
            for (tick = 1; tick <= 100 && !tripped; tick++) {
                in.measurement_c += 2.0f / 6.0f;
                tripped = thermal_guard_tick(&s, &cfg_s, &in);
            }
            if (known) TEST_CHECK(tripped && strstr(s.detail, "rate") != NULL && tick - 1 >= 28 && tick - 1 <= 33 /* G3NOISE +60 s; before 22..27 */, "g3lag (s2) 1250 C weld, 2 C/min, model known: trips by rate at about tick 30");
            else TEST_CHECK(!tripped, "g3lag (s2) 1250 C weld, 2 C/min, no model, neighbours driven: no rate trip (documented no-model rule)");
        }

        /* (q) M3: a response time that lands mid-window (0 -> 400 s at tick 40) must not skip ticks: a healthy 0.6 C/min
         * coast never trips (the reviewer's driver tripped at 822 s reporting a false 4.6 C/min). */
        thermal_guard_reset(&s);
        in = base_input();
        in.measurement_c = 100.0f;
        in.response_time_s = 0.0f;
        in.no_setpoint = true; /* isolate guard 3 from guard 4 */
        tripped = false;
        for (tick = 1; tick <= 150 && !tripped; tick++) {
            if (tick == 40) in.response_time_s = 400.0f;
            in.measurement_c += 0.1f; /* 0.6 C/min */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "g3lag (q) response time changing mid heat-off window: no false trip on a 0.6 C/min coast");

        /* (r) L8: one stale CT tick neither counts nor resets the 60 s sustain; two (over 10 s) reset it. */
        for (int gap = 1; gap <= 2; gap++) {
            thermal_guard_reset(&s);
            in = base_input();
            in.ct_weld_threshold_a = 3.8f;
            tripped = false;
            int trip_at = 0;
            for (tick = 1; tick <= 20 && !tripped; tick++) {
                bool stale = (tick >= 7 && tick < 7 + gap);
                in.ct_evidence = !stale;
                in.ct_stale = stale;
                in.ct_current_a = 15.0f;
                tripped = thermal_guard_tick(&s, &cfg, &in);
                if (tripped) trip_at = tick;
            }
            if (gap == 1) TEST_CHECK(tripped && trip_at <= 11, "g3lag (r) one stale CT tick does not reset the sustain counter");
            else TEST_CHECK(tripped && trip_at == 14, "g3lag (r) a stale CT run over 10 s resets the sustain counter: trips at exactly tick 14 (stale ticks 7-8 reset it, one-stale-tick case trips at 11)");
        }
    }

    /* Guard 3, regression (found on hardware 2026-08-12 against the simulated
     * plant): a zone idling at duty 0 through the settle window and drifting
     * up slowly -- a dwell, a neighbour's heat arriving, ordinary coasting --
     * must NOT read as a welded contact. The original code divided the rise
     * measured over the whole off-window by the time since the settle window
     * ended, so the first tick past the window reported a 4.3C drift as
     * "257C/min" and tripped. 0.2C/min here is well under the 1.0C/min
     * threshold and must stay quiet for a long time. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.0f;
        in.measurement_c = 200.0f;
        in.dt_s = 10.0f;
        bool tripped = false;
        /* 90 ticks x 10s = 15 minutes, well past the 120s settle window. */
        for (int i = 0; i < 90 && !tripped; i++) {
            in.measurement_c += 0.2f * (in.dt_s / 60.0f); /* 0.2C/min */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        char detail[160];
        snprintf(detail, sizeof(detail), "guard 3 tolerates a slow 0.2C/min drift at duty 0 (detail=\"%s\")",
                 s.detail);
        TEST_CHECK(!tripped, detail);
    }

    /* ...and the rate it reports must be the real one. Same 3C/tick rise as
     * the trip case above, at a known dt: the reported rate has to land near
     * 18C/min, not the ~250C/min the divide-by-one-tick bug produced. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.0f;
        in.measurement_c = 200.0f;
        in.dt_s = 10.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            in.measurement_c += 3.0f; /* 3C per 10s tick = 18C/min */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 3 still trips on a genuine welded-contact rise");
        /* The margin branch (20C above the off-window baseline) can legitimately
         * fire first at this rate; either way the message must not claim an
         * impossible rate. */
        TEST_CHECK(strstr(s.detail, "257") == NULL,
                   "guard 3's reported rate is plausible, not a divide-by-one-tick artefact");
    }

    /* Guard 4: drift -- settle within setpoint, then sustained excursion
     * outside the drift band for the full drift period trips. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 500.0f; /* settled exactly at setpoint */
        in.commanded_duty = 0.5f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "settling tick does not trip");
        TEST_CHECK(s.at_setpoint_window_active, "settle latch is set once within the drift band");
        in.measurement_c = 400.0f; /* 100C off, outside DRIFT_HYSTERESIS_C(25) */
        in.commanded_duty = 0.3f; /* below PROGRESS_DUTY_MIN so guards 1/2/3 stay quiet and this isolates guard 4 */
        bool tripped = false;
        for (int i = 0; i < 80 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 4 trips on a sustained excursion after having settled");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_DRIFT, "reason is DRIFT");
    }

    /* Guard 4: before having settled, a SHORT excursion (well under one
     * DRIFT_PERIOD_S) still does not trip -- a normal cold start needs at
     * least that much grace before the sustained-excursion clock can even
     * arm. 80 ticks * 10s = 800s > DRIFT_PERIOD_S(600) alone would already
     * have armed under the fix below, so this uses a shorter run
     * (59 ticks = 590s, just under the 600s arming threshold) to isolate
     * "still not armed" from "armed but not yet sustained long enough". */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f; /* cold start, never near setpoint */
        in.commanded_duty = 0.0f; /* also keeps guards 1/3 from firing here */
        bool tripped = false;
        for (int i = 0; i < 59 && !tripped; i++) { /* 59*10s = 590s, under DRIFT_PERIOD_S(600) */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "guard 4 stays quiet before the zone has ever settled, within one drift period's grace");
        TEST_CHECK(!s.at_setpoint_window_active, "settle latch never set -- this zone genuinely never got close");
    }

    /* Guard 4 ARMING FIX (2026-09-03, profile_executor.c hot-start ramp-lock
     * defect): a zone that NEVER settles must still eventually trip if it
     * sits outside the drift band forever -- previously at_setpoint_window_
     * active never latched true for such a zone, so the sustained-excursion
     * clock could never start and this guard was permanently inert on it
     * (guards 1/2/7 are no help either: they all gate on nonzero/>=0.5
     * commanded duty, and a zone that is HOTTER than setpoint the whole time
     * -- the reachable hot-start case -- commands none). Fix: the guard also
     * arms once run_elapsed_s has passed a full DRIFT_PERIOD_S even without
     * ever settling. Two full periods (one to arm, one sustained after)
     * must elapse before the trip. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 100.0f;
        in.measurement_c = 150.0f; /* HOT start, 50C above setpoint, never settles -- the reachable case */
        in.commanded_duty = 0.0f; /* a hot zone commands no heat -- guards 1/2/3 structurally cannot see this */
        bool tripped = false;
        int trip_tick = -1;
        for (int i = 0; i < 130 && !tripped; i++) { /* up to 1300s; trip expected around 1200s (2*DRIFT_PERIOD_S) */
            tripped = thermal_guard_tick(&s, &cfg, &in);
            if (tripped) trip_tick = i;
        }
        TEST_CHECK(tripped, "guard 4 eventually trips a zone that starts hot and never settles, once armed by run duration");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_DRIFT, "reason is DRIFT");
        TEST_CHECK(tripped && trip_tick >= 118 && trip_tick <= 121,
                   "trips right around 2*DRIFT_PERIOD_S (1200s = tick 120), not early and not late");
    }

    /* Guard 4 / no_setpoint TWO-PRODUCER CONTRACT (2026-09-03): setpoint_c
     * means different things to different callers -- profile_executor.c
     * fills it with a genuine target, autotune_engine.c's STEP method fills
     * it with a placeholder (the zone's ceiling) purely to keep guard 1's
     * error positive. Guard 4's drift-at-setpoint check only makes sense
     * against a real target, so a caller with a placeholder must set
     * no_setpoint=true. This is the EXACT scenario from the arming-fix test
     * just above -- same 50C gap that never closes, same commanded_duty=0,
     * same 130 ticks -- with no_setpoint=true added and nothing else
     * changed. Left unguarded, this is precisely the false trip a STEP
     * autotune run's fake ceiling would eventually produce once its
     * idle-arming backstop armed (a step_duty configured below
     * progress_duty_min keeps commanded_duty low for the whole run, exactly
     * this test's shape). If a future guard rule reads setpoint_c without
     * checking no_setpoint first, this test -- not just profile_executor.c's
     * own passing suite -- is what catches it. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 100.0f;    /* a STEP-method-style placeholder, not a real target */
        in.no_setpoint = true;     /* ...so the caller says so explicitly */
        in.measurement_c = 150.0f; /* same 50C gap as the arming-fix test above */
        in.commanded_duty = 0.0f;
        bool tripped = false;
        for (int i = 0; i < 130 && !tripped; i++) { /* same 1300s window as the arming-fix test */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "no_setpoint=true keeps guard 4 inert on a placeholder setpoint, "
                              "even across the same window that trips a real one");
    }

    /* Guard 7: frozen sensor -- identical reading for the full window while
     * heat is commanded on. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        in.measurement_c = 300.0f;
        bool tripped = false;
        for (int i = 0; i < 65 && !tripped; i++) { /* 65*10s = 650s > FROZEN_WINDOW_S(600) */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 7 trips when the reading never changes while duty > 0");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN, "reason is FROZEN");
    }

    /* Guard 7: a reading that keeps changing never trips, even with duty>0
     * for a long time -- guards 1/3 (heating-failed/runaway) are what a
     * flatlined-but-changing sensor would hit, not this one. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 5000.0f; /* keep guard 1 from firing across this loop */
        in.commanded_duty = 1.0f;
        in.measurement_c = 300.0f;
        bool tripped = false;
        for (int i = 0; i < 65 && !tripped; i++) {
            in.measurement_c += 0.5f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "guard 7 does not trip when the reading is actually moving");
    }

    /* TODO.md 6A.3's remaining named thresholds, per-zone override (2026-08-16):
     * a zone that sets sensor_fault_debounce_ticks=1 trips guard 6 on the
     * very first bad read, not the third -- and a zone that leaves it at 0
     * still gets the firmware default (3), covered by the debounce test
     * above using the same all-zero cfg every other pre-existing test uses. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                    .sensor_fault_debounce_ticks = 1.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.sensor_ok = false;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == true, "debounce override=1 trips guard 6 on the 1st bad read");
    }

    /* frozen_window_s override: a zone that sets it to 20s trips guard 7
     * after 3 ticks (30s) at dt_s=10, not the 65 ticks the firmware default
     * (600s) needs -- same input pattern as the unmodified-cfg guard 7 test
     * above, just faster. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                    .frozen_window_s = 20.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        in.measurement_c = 300.0f;
        bool tripped = false;
        for (int i = 0; i < 5 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "frozen_window_s override=20 trips guard 7 well before the 600s default would");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN, "reason is FROZEN");
    }

    /* runaway_margin_c override: a zone that tightens the margin to 5C trips
     * guard 3 on a rise the firmware default (20C) would still be quiet
     * about at the same point in the same rise used by the "does not trip on
     * a normal cooldown/idle hold" test above (which never rises at all --
     * this uses a small, steady rise instead so the tighter margin, not the
     * rate check, is what fires). */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                    .runaway_margin_c = 5.0f, .runaway_rate_c_per_min = 1000.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.0f;
        in.measurement_c = 200.0f;
        bool tripped = false;
        /* 0.05C/tick x 10s dt -> 0.3C/min, well under even a very loose rate
         * threshold -- isolates the margin check, which crosses 5C at tick 100. */
        for (int i = 0; i < 150 && !tripped; i++) {
            in.measurement_c += 0.05f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "runaway_margin_c override=5 trips guard 3 on a rise the 20C default would still tolerate");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY, "reason is RUNAWAY");
    }

    /* Defect (1) fix: wrong_dir_window_s must control guard 1
     * (THERMAL_GUARD_TRIP_HEATING_FAILED), not just guard 2. A zone that
     * configures a short 60s window trips at 60s, not the hardcoded 300s
     * PROGRESS_WINDOW_S default -- this is exactly the bench failure: a dead
     * heating element only got caught after a fixed 5 minutes, ignoring the
     * operator's configured 60s. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 10.0f,
                                    .wrong_dir_window_s = 60.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f; /* dead element: heat commanded, temperature never responds */
        int trip_tick = -1;
        for (int i = 0; i < 40; i++) {
            if (thermal_guard_tick(&s, &cfg, &in)) {
                trip_tick = i;
                break;
            }
        }
        TEST_CHECK(trip_tick >= 0, "guard 1 trips a dead element with wrong_dir_window_s configured");
        TEST_CHECK(s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
        /* dt_s=10, so trip_tick*10s must land at the configured 60s window
         * (tick index 5, i.e. elapsed 60s), not at 300s (tick index 29). */
        char detail[160];
        snprintf(detail, sizeof(detail), "trip landed at tick %d (%.0fs) -- expected the 120s no-model floor, not 300s",
                 trip_tick, (trip_tick + 1) * 10.0);
        /* Firing review 2026-10-09 item 6: with no plant model a wrong_dir_window_s shorter than
         * CLIMB_WINDOW_FLOOR_MIN_S (120 s) is floored to it on guard 1's climbing branch. */
        TEST_CHECK(trip_tick >= 11 && trip_tick <= 13, detail);
    }

    /* Item 6 / review F3: distinct values tell WHICH window guard 1's climbing branch used. */
    {
        const float wd[2] = {60.0f, 300.0f};
        const float pw[2] = {300.0f, 60.0f};
        const int lo[2] = {28, 4};
        const int hi[2] = {32, 7};
        for (int c = 0; c < 2; c++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 10.0f,
                                        .wrong_dir_window_s = wd[c], .progress_window_s = pw[c]};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f;
            in.measurement_c = 20.0f;
            in.commanded_duty = 1.0f;
            int trip_tick = -1;
            for (int i = 0; i < 60; i++) {
                if (thermal_guard_tick(&s, &cfg, &in)) { trip_tick = i; break; }
            }
            char msg[160];
            snprintf(msg, sizeof(msg), "wrong_dir=%.0f progress=%.0f: explicit progress_window_s wins on the climbing "
                     "branch (tripped at tick %d, expected %d..%d)", wd[c], pw[c], trip_tick, lo[c], hi[c]);
            TEST_CHECK(trip_tick >= lo[c] && trip_tick <= hi[c], msg);
        }
    }

    /* Same scenario, but with wrong_dir_window_s left at 0 ("not configured")
     * -- must NOT trip at 60s; the 300s PROGRESS_WINDOW_S fallback still
     * applies, proving the fix didn't change unconfigured-zone behaviour. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 10.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        /* 6 ticks x 10s = 60s -- would already have tripped if the 60s
         * window from the configured-zone test above leaked in here. */
        for (int i = 0; i < 6; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "unconfigured zone (wrong_dir_window_s==0) does not trip guard 1 at 60s");
    }

    /* Defect (2) fix: dither of a couple hundredths of a degree -- well
     * within a real MAX31856's read-to-read noise -- must NOT reset the
     * frozen-sensor window. This is the exact scenario the bit-exact
     * comparison got wrong on hardware (readings moved every second for 6
     * minutes straight and the guard never fired). */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        in.measurement_c = 300.0f;
        bool tripped = false;
        for (int i = 0; i < 65 && !tripped; i++) { /* 65*10s = 650s > FROZEN_WINDOW_S(600) */
            in.measurement_c = 300.0f + ((i % 2 == 0) ? 0.02f : -0.02f); /* +/-0.02C dither */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 7 still trips a stuck sensor despite +/-0.02C read-to-read dither");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN, "reason is FROZEN");
    }

    /* Negative case for the epsilon band: a move clearly above the band
     * (0.1C, well over FROZEN_EPS_C=0.03C) each tick must keep resetting the
     * window, same as before this fix -- the tolerance must not be so loose
     * that it swallows a sensor that is actually moving. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.01f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 5000.0f; /* keep guard 1 quiet across this loop */
        in.commanded_duty = 1.0f;
        in.measurement_c = 300.0f;
        bool tripped = false;
        for (int i = 0; i < 65 && !tripped; i++) {
            in.measurement_c += 0.1f; /* well above FROZEN_EPS_C every tick */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "guard 7 does not trip when the reading moves clearly above the epsilon band");
    }


    /* ---- v8 per-zone overrides (2026-08-27) --------------------------------
     * The owner asked for the remaining hardcoded thresholds to become
     * operator settings. Each pair below proves the same two things the eight
     * older overrides are held to: a configured value actually changes when
     * the guard fires, and 0 still means the firmware constant, so a board
     * nobody has configured behaves exactly as it did before. */

    /* progress_duty_min: guard 1 arms above the configured duty. At duty 0.2
     * the 0.5 default leaves the guard disarmed entirely; an override of 0.1
     * arms it, and a dead element then trips it. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f,
                                    .progress_window_s = 30.0f, .progress_duty_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.2f;
        in.duty_rail = 0.2f; /* G12: guard 1 judges only at 0.85 of the zone's rail; a zone capped at 0.2 sits at its rail */
        in.setpoint_c = 500.0f;
        in.measurement_c = 100.0f; /* dead element: never rises */
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "progress_duty_min override=0.1 arms guard 1 at a duty the 0.5 default ignores");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
    }
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f,
                                    .progress_window_s = 30.0f, .progress_duty_min = 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 0.2f;
        in.setpoint_c = 500.0f;
        in.measurement_c = 100.0f;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "progress_duty_min==0 keeps the 0.5 default, so duty 0.2 leaves guard 1 disarmed");
    }

    /* progress_window_s: guard 1's own window, separate from guard 2's. With
     * wrong_dir_window_s left at 0 the heating branch used to be stuck on the
     * 300s constant; an override of 30s trips inside 4 ticks at dt_s=10. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f,
                                    .progress_window_s = 30.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        in.setpoint_c = 500.0f;
        in.measurement_c = 100.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "progress_window_s override=30 trips guard 1 long before the 300s default");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
    }
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 5.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        in.setpoint_c = 500.0f;
        in.measurement_c = 100.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "progress_window_s==0 keeps the 300s default -- 60s of dead element is not yet a trip");
    }

    /* drift_hysteresis_c: how far out of band counts as drifting. A 5C
     * override plus a 30s drift period trips on a 10C excursion that the 25C
     * default treats as still settled. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                    .drift_period_s = 30.0f, .drift_hysteresis_c = 5.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 500.0f; /* settle first */
        thermal_guard_tick(&s, &cfg, &in);
        in.measurement_c = 510.0f; /* 10C out: outside 5C, inside 25C */
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "drift_hysteresis_c override=5 trips guard 4 on a 10C excursion");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_DRIFT, "reason is DRIFT");
    }
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                    .drift_period_s = 30.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 500.0f;
        thermal_guard_tick(&s, &cfg, &in);
        in.measurement_c = 510.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "drift_hysteresis_c==0 keeps the 25C default, so a 10C excursion is still settled");
    }

    /* WP-WZ H1: a released weak zone sits far below the shared setpoint for a long time. drift_below_hysteresis_c widens guard 4
     * on the below-setpoint side only (lock band 25 + margin 20 = 45 C); the hot side keeps the 25 C band. */
    for (int variant = 0; variant < 6; variant++) {
        /* 0: gap 40 released 20 min -> no trip. 1: gap 50 released -> trips. 2: gap 40 unreleased (control) -> trips.
         * 3: hot side +30 released -> trips (hot side unchanged). 4: hot side +20 released -> no trip. 5: gap 45 exactly, released -> no trip. */
        if (variant == 3) continue; /* hot side above setpoint trips other guards first (runaway); its band is covered by exec_guard_wire (no extension) */
        const bool released = (variant != 2);
        const float dev = (variant == 0) ? -40.0f : (variant == 1) ? -50.0f : (variant == 2) ? -40.0f : (variant == 3) ? 30.0f : (variant == 4) ? 20.0f : -45.0f;
        const bool want_trip = (variant == 1 || variant == 2);
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1400.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                    .drift_below_hysteresis_c = released ? 45.0f : 0.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 1200.0f;
        in.measurement_c = 1200.0f; /* settled first */
        thermal_guard_tick(&s, &cfg, &in);
        in.measurement_c = 1200.0f + dev;
        bool tripped = false;
        for (int i = 0; i < 120 && !tripped; i++) { /* 120 x 10 s = 20 min */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped == want_trip, "WP-WZ H1: released zone below-side drift band (40 C ok, 50 C trips, hot side 25 C, unreleased control trips)");
        TEST_CHECK(want_trip ? (tripped && s.reason == THERMAL_GUARD_TRIP_DRIFT) : !tripped, "WP-WZ H1: the trip is guard 4 DRIFT, and no trip where none is wanted");
    }

    /* frozen_eps_c: how much movement still counts as stuck. A sensor
     * dithering 0.5C/tick is moving as far as the 0.05C default is concerned;
     * an override of 1.0C correctly calls it frozen. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                    .frozen_window_s = 20.0f, .frozen_eps_c = 1.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            in.measurement_c = 300.0f + ((i % 2) ? 0.5f : 0.0f);
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "frozen_eps_c override=1.0 calls a 0.5C dither frozen");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN, "reason is FROZEN");
    }
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.0f,
                                    .frozen_window_s = 20.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 6 && !tripped; i++) {
            in.measurement_c = 300.0f + ((i % 2) ? 0.5f : 0.0f);
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "frozen_eps_c==0 keeps the 0.05C default, so a 0.5C dither reads as movement");
    }

    /* Guard 1's verdict follows the CONFIGURED rate, on one identical trace.
     * 2026-08-29, the bench's real failure: zone 0 carried
     * sanity_rate_c_per_min = 5.0 (a real kiln's figure) with a 60s window,
     * and every firing died at t=62s on "rose only 0.0C in 1.0min (need
     * >=5.0C)" -- while the jig genuinely was heating, just at well under
     * 1C/min. The fix was config, not code, so what needs proving is that
     * the number really is what decides: the SAME trace must fail at 5.0 and
     * pass at 0.2. A guard that had quietly hardcoded either value would
     * pass one of these two blocks and fail the other. */
    {
        /* 0.5C/min: a plausible slow-jig rise (0.0833C per 10s tick), run
         * for 5 windows' worth so a sliding window cannot hide the verdict. */
        const float rise_per_tick_c = 0.0833f; /* ~0.5 C/min at dt_s=10 */
        struct { float rate; bool expect_trip; const char *what; } cases[] = {
            {5.0f, true,  "5.0 C/min (the kiln figure this bench had) trips on a 0.5C/min rise"},
            {0.2f, false, "0.2 C/min (the jig figure) passes the very same rise"},
        };
        for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                       .sanity_rate_c_per_min = cases[c].rate,
                                       .wrong_dir_window_s = 60.0f};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f;
            in.measurement_c = 20.0f;
            in.commanded_duty = 0.55f; /* below the G1 relief duty (0.6, owner 2026-12-17) */
            in.duty_rail = 0.55f; /* G12: at its own rail */
            bool tripped = false;
            for (int i = 0; i < 30 && !tripped; i++) { /* 300s = 5 x 60s window */
                in.measurement_c += rise_per_tick_c;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(tripped == cases[c].expect_trip, cases[c].what);
            if (cases[c].expect_trip) {
                TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
                           "and the reason is HEATING_FAILED, not some other guard");
            }
        }
    }

    /* ...and 0.2 C/min is still a real dead-element check, not a disable.
     * The whole point of keeping the floor above zero: an element that has
     * actually died produces ~no rise, and must still be caught. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.2f,
                                   .wrong_dir_window_s = 60.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 20.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 30 && !tripped; i++) {
            in.measurement_c += 0.001f; /* dead element: sensor noise, no heat */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "a dead element still trips guard 1 at the jig's 0.2 C/min");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
    }

    /* The slow rate must NOT slow the runaway side of the same module.
     * Guard 3 reads runaway_rate_c_per_min / runaway_margin_c, never
     * sanity_rate_c_per_min -- assert that, so nobody later "simplifies"
     * the two rates into one field and makes a relaxed dead-element floor
     * mean a relaxed overheat reaction. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.2f,
                                   .off_settle_s = 30.0f,
                                   .runaway_rate_c_per_min = 10.0f,
                                   .runaway_margin_c = 25.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        /* g3lag H1: the absolute margin (25 C here) is judged from the configured off_settle_s (30 s), whatever the rate-path settle */
        in.setpoint_c = 100.0f;
        in.measurement_c = 100.0f;
        in.commanded_duty = 0.0f; /* heat OFF, and still climbing -- welded contact */
        bool tripped = false;
        int ticks = 0;
        for (; ticks < 40 && !tripped; ticks++) {
            in.measurement_c += 3.0f; /* 18C/min, past runaway_rate_c_per_min */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "guard 3 still trips with sanity_rate_c_per_min at 0.2");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY, "reason is RUNAWAY");
        /* Reaction speed, not just eventual detection: the margin path fires at the configured off_settle_s (30 s) plus
         * a tick, while the rate path (300 s floor) is still settling -- the slow dead-element floor and the long
         * rate settle must not delay overheat detection. */
        TEST_CHECK(ticks <= 10, "and it fires as soon as the settle window allows -- the slow "
                               "dead-element floor does not delay overheat detection");
    }


    /* ------------------------------------------------------------------
     * Guard 1's ARRIVAL BAND (progress_band_c), added 2026-08-29.
     *
     * Found by a real three-segment firing on the bench: zone 0 was holding
     * 50.7 C against a 52.0 C setpoint at full duty -- settled, 1.3 C of
     * steady-state offset, exactly what a PID with finite gain does -- and
     * guard 1 aborted the whole firing with "heating but rose only -0.2C in
     * 1min". Demanding a rise from a loop that has arrived is demanding that
     * it overshoot.
     * ------------------------------------------------------------------ */

    /* THE REGRESSION. A settled dwell inside the band, at full duty, with the
     * temperature flat: must NOT trip. This is the exact bench scenario. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.5f, .wrong_dir_window_s = 60.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 52.0f;
        in.commanded_duty = 1.0f;   /* holding hard against the losses */
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) {
            /* Dithering by 0.1 C, not held bit-exact. A real settled junction
             * moves this much read to read, and holding it perfectly still
             * would trip guard 7 (FROZEN) instead -- which would make this
             * test pass or fail for a reason that has nothing to do with the
             * arrival band. 0.1 C exceeds FROZEN_EPS_C (0.05) so guard 7's
             * window keeps resetting, exactly as it does on hardware. */
            in.measurement_c = (i % 2) ? 50.8f : 50.7f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "a settled dwell 1.3C below setpoint at full duty does not trip guard 1 "
                             "-- not rising is what 'settled' MEANS");
    }

    /* NEGATIVE TEST for the band -- prove it can still fail. Same duty, same
     * flat temperature, but now genuinely far below setpoint: this is a
     * ramp with a dead element, and it MUST still trip. Without this, the
     * band above could have been implemented as "guard 1 never fires" and
     * the regression test would not have noticed. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.5f, .wrong_dir_window_s = 60.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 500.0f;
        in.measurement_c = 50.7f;   /* 449 C below setpoint -- unambiguously climbing */
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "a dead element on a RAMP still trips guard 1 -- the band did not "
                            "disable the guard, it scoped it");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
    }

    /* The band's edge, from the outside. Error just OUTSIDE the default 3 C
     * band still demands a rise -- so the boundary is where the comment says
     * it is, not several degrees away. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.5f, .wrong_dir_window_s = 60.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 52.0f;
        in.measurement_c = 48.0f;   /* 4 C below setpoint -- outside the 3 C band */
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) {
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "4 C below setpoint is outside the 3 C band, so guard 1 still demands a rise");
    }

    /* Inside the band is NOT a free pass: a zone that is FALLING while heat
     * is commanded is still caught, by guard 2's rate test. This is the case
     * that previously had no test at all -- before this change, 0 < error <=
     * band went to guard 1's rise check, and after it the falling check has
     * to be the thing that covers a dead element during a dwell. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.5f, .wrong_dir_window_s = 60.0f,
                                   .wrong_dir_rate_c_per_min = 0.3f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 52.0f;
        in.measurement_c = 51.0f;   /* inside the band */
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) {
            /* 0.1 C per 10 s tick = 0.6 C/min. Deliberately slow: the zone
             * has to still be INSIDE the band when the 60 s window closes,
             * or it leaves the band on the way down and guard 1's rise check
             * catches it instead -- which would prove nothing about the
             * falling branch this case exists for. */
            in.measurement_c -= 0.1f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped, "an element dying DURING a dwell still trips -- inside the band the zone "
                            "must not fall, even though it need not rise");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_WRONG_DIRECTION, "reason is WRONG_DIRECTION");
    }

    /* progress_band_c is configurable on the same 0-means-default rule as
     * every other field, and a widened band really does widen. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                   .sanity_rate_c_per_min = 0.5f, .wrong_dir_window_s = 60.0f,
                                   .progress_band_c = 10.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 52.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) {
            /* 8 C below setpoint: outside the 3 C default band, inside a
             * configured 10 C one. Dithered for the same guard-7 reason as
             * the settled-dwell case above. */
            in.measurement_c = (i % 2) ? 44.1f : 44.0f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "progress_band_c=10 puts an 8 C error inside the band, so no rise is demanded");
    }

    /* docs/ON_OFF_ZONE.md sec 1: guard 1's key finding. Duty commanded
     * at 1.0 for 10x the progress window while the reading stays perfectly
     * FLAT is exactly a healthy vent's signature -- and today's guard 1
     * (in.on_off_zone left false, the pre-this-pass behaviour) trips it as
     * HEATING_FAILED. With on_off_zone set, it must not trip at all. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.on_off_zone = true;
        in.setpoint_c = 600.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 3000 && !tripped; i++) { /* 3000*10s = 300 min, 10x PROGRESS_WINDOW_S (300s=5min) */
            /* Dithered, same guard-7 (frozen sensor) reason every other
             * dithered case in this file uses: a bit-exact-flat reading
             * would trip guard 7 (unaffected by on_off_zone -- see the
             * guard 5/6/7 case below), which would prove nothing about
             * guard 1 specifically. Net rise across the whole run is 0. */
            in.measurement_c = (i % 2) ? 400.1f : 400.0f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "on_off_zone: duty 1.0 for 10x the progress window with a flat reading "
                             "must NOT trip guard 1 -- this is a healthy vent's normal signature");
    }

    /* Same shape, falling instead of flat -- guard 2's case, and a vent's
     * actual purpose (dump heat while commanded on). */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .wrong_dir_rate_c_per_min = 0.1f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.on_off_zone = true;
        in.setpoint_c = 600.0f;
        in.measurement_c = 610.0f; /* at/above setpoint -- guard 2's falling-while-heating branch */
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) {
            in.measurement_c -= 5.0f; /* falling fast -- would easily trip guard 2 on a heater */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "on_off_zone: falling fast while commanded on must NOT trip guard 2 -- "
                             "this IS the intended use (a vent dumping heat)");
    }

    /* Guard 3 (runaway, heat off) and guard 4 (drift) must also stay quiet. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .off_settle_s = 30.0f, .runaway_margin_c = 5.0f, .drift_period_s = 60.0f,
                                   .drift_hysteresis_c = 3.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.on_off_zone = true;
        in.setpoint_c = 600.0f;
        in.measurement_c = 400.0f; /* far outside any drift band, commanded off */
        in.commanded_duty = 0.0f;
        bool tripped = false;
        for (int i = 0; i < 60 && !tripped; i++) {
            in.measurement_c += 2.0f; /* rising 12 C/min with heat commanded OFF -- would trip guard 3 on a heater */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "on_off_zone: rising with heat commanded off must NOT trip guard 3, and "
                             "sitting far from setpoint must NOT trip guard 4 (no setpoint to drift from)");
    }

    /* Guards 5/6/7 (max/min temp, sensor validity, frozen) are UNCHANGED for
     * an on/off zone -- they protect the sensor/kiln regardless of what the
     * relay drives. Guard 5 here, as the simplest to isolate. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.on_off_zone = true;
        in.measurement_c = 600.0f; /* over the ceiling */
        bool tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_MAX_TEMP,
                  "on_off_zone: guard 5 (max_temp_c) still trips -- protects the kiln regardless of "
                  "what the relay drives");
    }

    /* docs/SPARE_RELAY_ONOFF_PLAN.md sec 10: a MONITOR-ONLY zone (relay
     * converted to an aux) is fed to the guard exactly like an on/off zone
     * (profile_executor.c passes on_off_zone for it), with commanded duty 0.
     * Same input stream, heater vs monitor-only: a heated zone trips guard 3
     * (rising with heat off) and guard 1 (duty 1, flat), a monitor-only zone
     * trips neither -- and still trips guard 5 over-temperature. */
    {
        thermal_guard_cfg_t cfg = {.max_temp_c = 500.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .off_settle_s = 30.0f, .runaway_margin_c = 5.0f};
        for (int monitor_only = 0; monitor_only < 2; monitor_only++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.on_off_zone = (monitor_only != 0);
            in.setpoint_c = 600.0f;
            in.measurement_c = 100.0f;
            in.commanded_duty = 0.0f;
            bool tripped = false;
            for (int i = 0; i < 60 && !tripped; i++) {
                in.measurement_c += 2.0f; /* neighbours heat the chamber while this zone's heat is off */
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (monitor_only) {
                TEST_CHECK(!tripped, "monitor-only zone: rising with no heat commanded must NOT trip guard 3");
            } else {
                TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_RUNAWAY,
                           "heated zone: rising with heat commanded off DOES trip guard 3 (control case)");
            }
        }
        for (int monitor_only = 0; monitor_only < 2; monitor_only++) {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.on_off_zone = (monitor_only != 0);
            in.setpoint_c = 600.0f;
            in.commanded_duty = monitor_only ? 0.0f : 1.0f;
            bool tripped = false;
            for (int i = 0; i < 3000 && !tripped; i++) {
                in.measurement_c = (i % 2) ? 400.1f : 400.0f; /* flat, dithered to stay clear of guard 7 */
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            if (monitor_only) {
                TEST_CHECK(!tripped, "monitor-only zone: a flat reading must NOT trip guard 1 (heat-rise)");
            } else {
                TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
                           "heated zone: duty 1 with a flat reading DOES trip guard 1 (control case)");
            }
        }
        {
            thermal_guard_state_t s;
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.on_off_zone = true; /* monitor-only */
            in.commanded_duty = 0.0f;
            in.measurement_c = 600.0f; /* over the 500 C ceiling */
            bool tripped = thermal_guard_tick(&s, &cfg, &in);
            TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_MAX_TEMP,
                       "monitor-only zone: guard 5 over-temperature still trips");
        }
    }

    /* L4: the cross-zone trip text counts zones from 1 like every other text a user reads: the peer at
     * index 1 is "zone 2"; the text never says "zone 0". Production order: reset, ticks. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .cross_zone_max_delta_c = 10.0f, .cross_zone_period_s = 30.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.measurement_c = 20.0f;
        float peers[2] = {20.0f, 200.0f};
        bool peer_ok[2] = {true, true};
        in.peer_c = peers;
        in.peer_ok = peer_ok;
        in.peer_count = 2;
        in.peer_index_self = 0;
        bool tripped = false;
        for (int i = 0; i < 200 && !tripped; i++) tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_CROSS_ZONE, "L4: a 180 C cross-zone difference trips guard 8");
        TEST_CHECK(strstr(s.detail, "zone 2's") != NULL && strstr(s.detail, "zone 1's") == NULL && strstr(s.detail, "zone 0") == NULL,
                   "L4: the cross-zone text names the peer counted from 1 (zone 2 for index 1)");
        TEST_CHECK(strlen(s.detail) <= 87, "L3: the cross-zone text leaves room for the 'zone N: ' lead-in in the 96 B fault text");
    }

    /* Guard 8/cross-zone: an on/off zone excluded from BOTH sides -- as the
     * zone being ticked (peer readings ignored), and as a PEER of another
     * (heater) zone's own tick. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f,
                                   .cross_zone_max_delta_c = 10.0f, .cross_zone_period_s = 30.0f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.on_off_zone = true; /* zone being ticked IS the on/off zone */
        in.measurement_c = 20.0f;
        float peers[2] = {20.0f, 500.0f}; /* wildly different from a "neighbour" -- would trip if evaluated */
        bool peer_ok[2] = {true, true};
        in.peer_c = peers;
        in.peer_ok = peer_ok;
        in.peer_count = 2;
        in.peer_index_self = 0;
        bool tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "on_off_zone as the zone being ticked: guard 8 does not evaluate at all");

        /* Now the OTHER side: a HEATER zone's own tick must not see this
         * on/off zone as a comparable peer either. */
        thermal_guard_reset(&s);
        in = base_input();
        in.on_off_zone = false; /* zone being ticked is a HEATER */
        in.measurement_c = 20.0f;
        bool peer_is_on_off[2] = {false, true}; /* peer 1 (500.0C, wildly different) IS on/off */
        in.peer_c = peers;
        in.peer_ok = peer_ok;
        in.peer_is_on_off = peer_is_on_off;
        in.peer_count = 2;
        in.peer_index_self = 0;
        tripped = false;
        for (int i = 0; i < 10 && !tripped; i++) tripped = thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(!tripped, "a HEATER zone's own tick excludes an on/off PEER from guard 8's comparison -- "
                             "a vent reading 480C different is the design working, not a fault");
    }

    /* thermal_guard_clear() fully un-latches and resets windows. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.measurement_c = 2000.0f;
        thermal_guard_tick(&s, &cfg, &in);
        TEST_CHECK(s.is_tripped, "sanity: trip fired");
        thermal_guard_clear(&s);
        TEST_CHECK(!s.is_tripped, "clear() un-latches");
        in.measurement_c = 20.0f;
        TEST_CHECK(thermal_guard_tick(&s, &cfg, &in) == false, "post-clear tick with a safe reading does not re-trip");
    }
    /* E3z-F3: thermal_guard_climb_floor_rate_c_per_min() is the climb rate guard 1 demands (the PID freeze takes it as its floor). */
    {
        thermal_guard_cfg_t c = {0};
        TEST_CHECK_NEAR(thermal_guard_climb_floor_rate_c_per_min(&c), 0.5f, 1e-6f, "F3 floor: unconfigured guard -> 0.5 C/min (7.5 C per 15 min)");
        TEST_CHECK_NEAR(thermal_guard_climb_floor_rate_c_per_min(NULL), 0.5f, 1e-6f, "F3 floor: NULL cfg -> 0.5 C/min");
        c.sanity_rate_c_per_min = 0.8f;
        TEST_CHECK_NEAR(thermal_guard_climb_floor_rate_c_per_min(&c), 0.8f, 1e-6f, "F3 floor: configured sanity rate is the floor");
        c.sanity_rate_c_per_min = NAN;
        TEST_CHECK_NEAR(thermal_guard_climb_floor_rate_c_per_min(&c), 0.5f, 1e-6f, "F3 floor: NaN config -> 0.5 C/min");
    }


    /* --- frozentc: thermal_guard_climb_window_floor_s() -- 600 s floor for a declared tube with no stored model. */
    {
        /* tube + no model -> 600; the boundary: a model with a derived floor below 600 keeps its (smaller) derived floor, a derived floor above 600 wins. */
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(0.0f, 0.0f, false, true, 0.0f), 600.0f, 1e-3f, "tube, no model -> 600 s");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(263.8f, 52.8f, false, true, 0.0f), 600.0f, 1e-3f, "tube, model_valid=false with stale tau/dead -> 600 s");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(-273.15f, 52.8f, true, true, 0.0f), 600.0f, 1e-3f, "tube, sentinel model (derive returns 0) -> 600 s");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(263.8f, 52.8f, true, true, 0.0f), 600.0f,
                        1e-3f, "tube WITH a model whose derived floor (about 324 s) is below 600: lifted to 600 (the tube lag is the same with a model)");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(15.0f, 5.0f, true, true, 0.0f), 600.0f, 1e-3f, "tube with a model fitted hot (derived floor at the 120 s minimum): 600");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(800.0f, 100.0f, true, true, 0.0f), 900.0f, 1e-3f, "tube with a model whose derived floor exceeds 600: the derived floor (900 cap) wins");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(500.0f, 20.0f, true, true, 0.0f), 600.0f,
                        1e-3f, "tube with a model: derived 560 s is lifted to 600");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(700.0f, 60.0f, true, true, 0.0f), 760.0f,
                        1e-3f, "tube with a model: derived 760 s (above 600) wins");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(0.0f, 0.0f, false, true, NAN), 600.0f, 1e-3f, "a NaN operator window is not an operator window: tube floor 600");
        TEST_CHECK(thermal_guard_climb_window_floor_s(0.0f, 0.0f, false, true, -5.0f) == 600.0f, "a negative operator window is not an operator window");
        /* bare: unchanged */
        TEST_CHECK(thermal_guard_climb_window_floor_s(0.0f, 0.0f, false, false, 0.0f) == 0.0f, "bare, no model -> 0 (no floor, as before)");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(263.8f, 52.8f, true, false, 0.0f), thermal_guard_derive_climb_window_floor_s(263.8f, 52.8f, true),
                        1e-3f, "bare with a model -> the derived floor, as before");
        /* an explicit operator progress window is honoured unchanged: no tube floor (the operator's value is the default's replacement, not a floor to lift) */
        TEST_CHECK(thermal_guard_climb_window_floor_s(0.0f, 0.0f, false, true, 120.0f) == 0.0f, "tube, no model, explicit progress window 120 s -> no floor");
        TEST_CHECK_NEAR(thermal_guard_climb_window_floor_s(263.8f, 52.8f, true, true, 120.0f), thermal_guard_derive_climb_window_floor_s(263.8f, 52.8f, true),
                        1e-3f, "an explicit window does not change a model floor (as before)");
        /* behaviour: a dead element at full duty trips at about the window, 300 s without the floor, 600 s with it */
        for (int pass = 0; pass < 2; pass++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f,
                                        .climb_window_floor_s = thermal_guard_climb_window_floor_s(0.0f, 0.0f, false, pass == 1, 0.0f)};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f;
            in.commanded_duty = 1.0f;
            in.measurement_c = 100.0f;
            int trip_s = -1;
            for (int i = 0; i < 1000 && trip_s < 0; i++)
                if (thermal_guard_tick(&s, &cfg, &in)) trip_s = (int)((float)(i + 1) * in.dt_s);
            if (pass == 0) TEST_CHECK(trip_s >= 295 && trip_s <= 310, "frozentc: bare dead element at full duty trips at about the 300 s default window");
            else TEST_CHECK(trip_s >= 595 && trip_s <= 610, "frozentc: tubed dead element with no model trips at about the 600 s floor, not at 300 s");
        }
    }

    /* --- thermal_guard_derive_climb_window_floor_s() -- pure function unit
     * tests -- docs/audits/esp_panic_after_zone0_guard_trip_2026-09-10.md. */
    {
        /* z0's live plant model (docs/audits/cplval75_coupling_verdict_
         * 2026-09-10.md): tau=263.8s, dead_time=52.8s. A0b: a dead time under the autotune L floor (60 s) is
         * raised to it, so the window is 60 + 263.8 = 323.8 s, inside [120,900] so no clamp applies. */
        float f = thermal_guard_derive_climb_window_floor_s(263.8f, 52.8f, true);
        TEST_CHECK(f > 323.0f && f < 324.5f, "z0 derives ~323.8s (L floor 60 s + tau)");
        /* A0b: a zero dead time (old stored models, the pre-floor clamp) uses the floor instead of switching the
         * derived window off. */
        f = thermal_guard_derive_climb_window_floor_s(263.8f, 0.0f, true);
        TEST_CHECK(f > 323.0f && f < 324.5f, "a zero dead_time_s uses the L floor, not 0.0f");

        /* model_valid=false (no trustworthy model this tick) -> 0.0f, i.e.
         * "don't touch window_s" -- fail safe, never guess. */
        f = thermal_guard_derive_climb_window_floor_s(263.8f, 52.8f, false);
        TEST_CHECK(f == 0.0f, "model_valid=false yields 0.0f regardless of tau/dead_time");

        /* ZONE_MODEL_FIT_TEMP_UNKNOWN (-273.15f) must not sneak through even
         * if a caller carelessly passed it (this function does not know
         * about fit_temp_c specifically, but must reject any <=0 input on
         * general principle -- the sentinel is exactly such a value). Same
         * defence-in-depth lesson as s8_rate_guard_estimate.c's 2026-09-10
         * fix: never trust the caller's validity flag alone. */
        f = thermal_guard_derive_climb_window_floor_s(-273.15f, 52.8f, true);
        TEST_CHECK(f == 0.0f, "a sentinel/negative tau_s is rejected even with model_valid=true");
        f = thermal_guard_derive_climb_window_floor_s(263.8f, -273.15f, true);
        TEST_CHECK(f == 0.0f, "a sentinel/negative dead_time_s is rejected even with model_valid=true");
        f = thermal_guard_derive_climb_window_floor_s(0.0f, 52.8f, true);
        TEST_CHECK(f == 0.0f, "tau_s==0 is rejected");
        f = thermal_guard_derive_climb_window_floor_s(NAN, 52.8f, true);
        TEST_CHECK(f == 0.0f, "non-finite tau_s is rejected");

        /* Clamping: a degenerate near-zero model must not produce a
         * near-zero (effectively no) floor -- CLIMB_WINDOW_FLOOR_MIN_S. */
        f = thermal_guard_derive_climb_window_floor_s(1.0f, 1.0f, true);
        TEST_CHECK(f == 120.0f, "tiny tau/dead_time clamps up to the 120s floor minimum");

        /* Clamping: a huge/implausible model must not disarm the guard by
         * making the window practically infinite -- CLIMB_WINDOW_FLOOR_MAX_S. */
        f = thermal_guard_derive_climb_window_floor_s(5000.0f, 5000.0f, true);
        TEST_CHECK(f == 900.0f, "huge tau/dead_time clamps down to the 900s floor maximum");
    }

    /* --- Guard 1 integration: the derived floor fixes the bench false trip
     * without weakening detection of a genuinely dead element ---
     *
     * Both scenarios below share z0's live model (tau=263.8s,
     * dead_time=52.8s -> derived floor ~316.6s) and an operator-configured
     * wrong_dir_window_s=60s -- the EXACT bench configuration that caused
     * the false trip (docs/audits/esp_panic_after_zone0_guard_trip_
     * 2026-09-10.md). Readings are quantized to the MAX31856's real
     * 0.0078125C LSB (after the driver masks the low bits) rather than
     * smooth synthetic floats, per this repo's documented "idealized test
     * input" failure class (project_idealized_test_input_bug_class.md) --
     * quantization is not what makes "measurable" hard here (it's far
     * finer than anything below), but using it anyway proves the guard's
     * behaviour survives realistic sensor granularity, not just noiseless
     * floats. */
    {
        const float MAX31856_LSB_C = 0.0078125f;
        const float TAU_S = 263.8f;
        const float DEAD_TIME_S = 60.0f; /* A0b: the L floor, so the sim plant matches the derived window */
        const float DERIVED_FLOOR_S =
            thermal_guard_derive_climb_window_floor_s(TAU_S, DEAD_TIME_S, true); /* ~316.6s */

        /* Slow-but-healthy zone: no response before dead_time_s elapses
         * (a real FOPDT plant cannot respond earlier), then a real,
         * constant post-dead-time rise rate of 1.2C/min -- slow enough that
         * a 60s window (barely 7.2s past dead time) sees well under the
         * default 0.5C/min*1min=0.5C the guard demands, but a
         * dead_time+tau-scaled window sees comfortably more than its own
         * (proportionally larger) requirement. This is deliberately a
         * SLOWER early response than z0's own full-duty step gain would
         * give (39.25C/duty) -- representative of profile_executor's
         * feedforward still ramping commanded duty up from a cold start,
         * per this bench trip's own log ("feedforward still ramping duty
         * up") -- not a claim that 1.2C/min is z0's true steady-state
         * slope. */
        {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f,
                                        .min_temp_c = -20.0f,
                                        .wrong_dir_window_s = 60.0f,
                                        .climb_window_floor_s = DERIVED_FLOOR_S};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f; /* far above -> unambiguously climbing */
            in.commanded_duty = 1.0f;
            float start_c = 20.0f;
            in.measurement_c = start_c;
            bool tripped = false;
            int total_ticks = (int)(DERIVED_FLOOR_S / in.dt_s) + 5; /* run a bit past the floor window */
            for (int i = 0; i < total_ticks && !tripped; i++) {
                float t_s = (float)(i + 1) * in.dt_s;
                float rise_c = (t_s > DEAD_TIME_S) ? (t_s - DEAD_TIME_S) * (1.2f / 60.0f) : 0.0f;
                float quantized_c = roundf((start_c + rise_c) / MAX31856_LSB_C) * MAX31856_LSB_C;
                in.measurement_c = quantized_c;
                tripped = thermal_guard_tick(&s, &cfg, &in);
            }
            TEST_CHECK(!tripped,
                       "slow-but-healthy zone (1.2C/min post-dead-time) does NOT trip guard 1 once "
                       "climb_window_floor_s widens the 60s operator window to the derived ~316.6s");
        }

        /* Same operator config, same model, but a GENUINELY dead element:
         * commanded duty 1.0 the whole time and the true temperature never
         * moves (only quantization noise, alternating +/-1 LSB, so this
         * isn't a perfectly noiseless idealization either). Must still trip
         * -- the derived floor must not disarm guard 1, only correct its
         * window to something a healthy zone can actually clear. */
        {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f,
                                        .min_temp_c = -20.0f,
                                        .wrong_dir_window_s = 60.0f,
                                        .climb_window_floor_s = DERIVED_FLOOR_S};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f;
            in.commanded_duty = 1.0f;
            in.measurement_c = 20.0f;
            bool tripped = false;
            int trip_tick = -1;
            /* Run out to a bit past DOUBLE the derived floor window -- a
             * dead element must be caught well within that, not merely
             * "eventually". */
            int total_ticks = (int)(2.0f * DERIVED_FLOOR_S / in.dt_s) + 5;
            for (int i = 0; i < total_ticks; i++) {
                float dither = ((i % 2) == 0) ? MAX31856_LSB_C : -MAX31856_LSB_C;
                in.measurement_c = 20.0f + dither;
                if (thermal_guard_tick(&s, &cfg, &in)) {
                    trip_tick = i;
                    tripped = true;
                    break;
                }
            }
            TEST_CHECK(tripped, "a genuinely dead element (no real rise, only 1-LSB dither) still trips guard 1 "
                                 "with the derived floor in place");
            TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED, "reason is HEATING_FAILED");
            /* Detection latency cost: this must land close to the derived
             * floor window (~316.6s => tick index ~30 at dt_s=10), not the
             * operator's original 60s (tick index ~5) -- quantifying
             * exactly the latency this fix trades for the false-trip fix
             * above. Allow a couple of ticks of slack either side of the
             * window boundary. */
            if (tripped) {
                float trip_s = (float)(trip_tick + 1) * in.dt_s;
                char detail[192];
                snprintf(detail, sizeof(detail),
                         "trip landed at %.0fs -- expected within a couple ticks of the derived floor (%.1fs), "
                         "not at the original 60s window",
                         (double)trip_s, (double)DERIVED_FLOOR_S);
                TEST_CHECK(trip_s >= DERIVED_FLOOR_S - 15.0f && trip_s <= DERIVED_FLOOR_S + 20.0f, detail /* observed 340 s: the derived floor is 323.8 s, the guard evaluates on a 10 s tick grid (330 s is the first tick past the window), and the climb is judged one tick later; the old 316.6 s floor sat 3.4 s under its grid tick, 323.8 s sits 6.2 s under its own */);
            }
        }
    }

    /* SAFETY_CASE.md H5 (owner decision 2026-10-04: no ESP-vs-Pico TC
     * cross-check; thermal_guard guard 1 is the heat-rise check). Case 1:
     * thermocouple pulled OUT of the chamber -- it reads ambient, flat, while
     * the element is commanded at full duty toward a real setpoint. Every
     * threshold left at its default (a zone nobody tuned). Must trip
     * HEATING_FAILED, and within one default progress window plus slack. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        int trip_tick = -1;
        for (int i = 0; i < 100 && !tripped; i++) {
            /* dithered so guard 8 (frozen) cannot be the one that fires */
            in.measurement_c = (i % 2) ? 20.1f : 20.0f;
            tripped = thermal_guard_tick(&s, &cfg, &in);
            if (tripped) {
                trip_tick = i;
            }
        }
        TEST_CHECK(tripped, "H5: TC out of the chamber (flat ambient) at full duty trips guard 1");
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED,
                   "H5: and it is HEATING_FAILED, not another guard");
        TEST_CHECK(trip_tick >= 0 && (float)(trip_tick + 1) * in.dt_s <= 330.0f,
                   "H5: within the default 300 s progress window plus one tick of slack");
    }

    /* H5 case 2, the DOCUMENTED RESIDUAL: a thermocouple that reads low but
     * still TRACKS the real rise (sheath partly out, thermally lagged mount)
     * climbs at a healthy rate, so guard 1 -- which asks only "is it rising
     * at least sanity_rate" -- correctly stays quiet. Guard 1 cannot see an
     * absolute reading error; this test pins that limit so SAFETY_CASE H5
     * cannot silently claim more than the code does. */
    {
        thermal_guard_state_t s;
        thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 0.5f};
        thermal_guard_reset(&s);
        thermal_guard_input_t in = base_input();
        in.setpoint_c = 600.0f;
        in.commanded_duty = 1.0f;
        bool tripped = false;
        for (int i = 0; i < 100 && !tripped; i++) {
            in.measurement_c = 20.0f + (float)i * 2.0f; /* 12 C/min, reads low but moves */
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(!tripped, "H5 residual: a low-reading TC that still tracks the rise is NOT caught by guard 1");
    }

    /* Owner 2026-12-15 rule (d): guard 1 relief while min duty >= 0.6 (owner 2026-12-17, was 0.95) AND window climb >= 0.2 C/min.
     * Two-tick construction as the boundary test: 300 s window, exact-in-float numbers. */
    {
        /* duty0 = duty on the window-opening tick, duty = duty on the closing tick; relief needs the MINIMUM over
         * the window >= 0.6 (a window mostly at 0.6 that ends at 1.0 trips, case 7). */
        const float duty0[] = {1.0f, 0.95f, 0.6f, 1.0f, 1.0f, 1.0f, 1.0f, 0.59f, 0.6f, 0.8f, 0.6f};
        const float duty[]  = {1.0f, 0.95f, 0.6f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.6f, 0.94f, 0.6f};
        const float rise[]  = {1.0f, 1.0f,  1.0f,  0.95f, 0.0f, 0.5f, 3.0f, 1.0f, 1.0f, 1.0f, 0.95f};
        const bool  trips[] = {false, false, false, true,  true, true, false, true, false, false, true};
        for (int k = 0; k < 11; k++) {
            thermal_guard_state_t s;
            thermal_guard_cfg_t cfg = {.max_temp_c = 1300.0f, .min_temp_c = -20.0f, .sanity_rate_c_per_min = 1.0f};
            thermal_guard_reset(&s);
            thermal_guard_input_t in = base_input();
            in.setpoint_c = 500.0f;
            in.measurement_c = 20.0f;
            in.commanded_duty = duty0[k];
            in.duty_rail = duty0[k]; /* G12/M2: every tick of the window is at that tick's own rail (this table tests the relief rule, not the gate) */
            in.dt_s = 1.0f;
            (void)thermal_guard_tick(&s, &cfg, &in);
            in.commanded_duty = duty[k];
            in.duty_rail = duty[k]; /* G12: the closing tick is at its own rail */
            in.dt_s = 300.0f;
            in.measurement_c = 20.0f + rise[k];
            bool tripped = thermal_guard_tick(&s, &cfg, &in);
            TEST_CHECK(tripped == trips[k], "G1 relief: duty>=0.6 AND climb>=0.2 C/min suppresses the trip; "
                                            "min duty 0.59, climb 0.19, dead element, 0.1 C/min all trip");
            TEST_CHECK(trips[k] ? (tripped && s.reason == THERMAL_GUARD_TRIP_HEATING_FAILED) : !tripped, "G1 relief: trip is HEATING_FAILED, and no trip where the relief applies");
        }
    }

    /* TCGAP-BF H1: thermal_guard_reset_keep_drift() = a fresh state except guard 4's drift clock. Filled with a pattern: every kept field keeps its value, windows of the other guards and the trip are cleared. */
    {
        thermal_guard_state_t s;
        memset(&s, 0x5A, sizeof s);
        s.is_tripped = true;
        s.progress_window_elapsed_s = 123.0f;
        s.progress_window_active = true;
        s.off_window_active = true;
        s.g2_armed = true;
        s.idle_elapsed_s = 321.0f;
        s.at_setpoint_window_active = true;
        s.at_setpoint_elapsed_s = 456.0f;
        s.drift_in_band = true;
        s.g4b_since = 7u;
        s.g4b_judged = true;
        s.g4f_rail_s = 88.0f;
        s.g4f_nocur_s = 99.0f;
        s.g4f_start_c = 777.0f;
        s.g4f_start_valid = true;
        thermal_guard_reset_keep_drift(&s);
        TEST_CHECK(s.idle_elapsed_s == 321.0f && s.at_setpoint_window_active && s.at_setpoint_elapsed_s == 456.0f && s.drift_in_band, "keep-drift reset: guard 4's idle and at-setpoint clocks and its in-band answer are kept");
        TEST_CHECK(s.g4b_since == 7u && s.g4b_judged && s.g4f_rail_s == 88.0f && s.g4f_nocur_s == 99.0f && s.g4f_start_c == 777.0f && s.g4f_start_valid, "keep-drift reset: guard 4's below-band and fall-tail trackers are kept");
        TEST_CHECK(!s.is_tripped && s.progress_window_elapsed_s == 0.0f && !s.progress_window_active && !s.off_window_active && !s.g2_armed, "keep-drift reset: the trip and guard 1, 2 and 3 windows are cleared");
        {   /* tcgap_review3: every field the comment block of thermal_guard_reset_keep_drift() names as kept, by its bytes (the pattern is 0x5A; a field that is not copied reads 0 or NAN) */
            unsigned char pat[sizeof(float) * 2]; memset(pat, 0x5A, sizeof pat);
#define KEPT(f) TEST_CHECK(memcmp(&s.f, pat, sizeof s.f) == 0, "keep-drift reset keeps " #f)
            KEPT(g4b_prev_rail); KEPT(g4b_relief_ok); KEPT(g4b_cur); KEPT(g4f_cur);
            KEPT(cool_active); KEPT(cool_elapsed_s); KEPT(cool_start_c); KEPT(cool_need_c); KEPT(cool_exempt_windows); KEPT(cool_exempt_now); KEPT(cool_rise_prev_c); KEPT(cool_rise_c);
            KEPT(cool_s0_sum); KEPT(cool_s1_sum); KEPT(cool_s0_n); KEPT(cool_s1_n); KEPT(cool_tail); KEPT(cool_tail_live);
            KEPT(g4c_proof); KEPT(g4c_cur); KEPT(g4c_grace);
            KEPT(frozen_window_active); KEPT(frozen_last_c); KEPT(frozen_elapsed_s);
            KEPT(g4r_left_s); KEPT(g4r_ref_c); KEPT(g4r_floor_c); /* PAUSELIM: the allowance after a pause survives a one-zone hold return */
#undef KEPT
        }
        thermal_guard_state_t f;
        memset(&f, 0x5A, sizeof f);
        thermal_guard_reset(&f);
        TEST_CHECK(f.idle_elapsed_s == 0.0f && f.g4f_rail_s == 0.0f && !f.at_setpoint_window_active, "the plain reset still clears everything, drift clock included");
        TEST_CHECK(f.g4r_left_s == 0.0f && f.g4r_ref_c == 0.0f, "the plain reset clears the pause allowance");
    }
    /* tcgap_review2 H1/H2: one rule F hold in the middle of a guard 4 heat-off window of a kiln that cools slower than programmed (2 C/min, 60 C above the setpoint) is no fault; a zone that rises there still trips.
     * A reading that comes back at the same value after every hold is still found by the frozen-reading guard. */
    for (int rises = 0; rises < 2; rises++) {
        thermal_guard_state_t s; thermal_guard_cfg_t cfg; thermal_guard_input_t in; memset(&cfg, 0, sizeof cfg); memset(&in, 0, sizeof in);
        thermal_guard_reset(&s); s.at_setpoint_window_active = true;
        in.sensor_ok = true; in.dt_s = 1.0f; in.relay_held_off = true; in.setpoint_c = 700.0f; in.natural_cool_rate_c_per_min = 2.0f;
        bool tripped = false;
        for (int t = 0; t < 1500 && !tripped; t++) {
            in.measurement_c = 800.0f + (rises ? 0.005f : -2.0f / 60.0f) * (float)t;
            if (t == 300) thermal_guard_reset_keep_drift(&s);
            tripped = thermal_guard_tick(&s, &cfg, &in);
        }
        TEST_CHECK(tripped == (rises != 0), "one hold inside guard 4's heat-off window: a falling zone does not trip, a rising one does");
    }
    {
        thermal_guard_state_t s; thermal_guard_cfg_t cfg; thermal_guard_input_t in; memset(&cfg, 0, sizeof cfg); memset(&in, 0, sizeof in);
        thermal_guard_reset(&s); in.sensor_ok = true; in.dt_s = 1.0f; in.setpoint_c = 700.0f; in.measurement_c = 700.0f; in.commanded_duty = 0.3f;
        bool tripped = false; int t = 0;
        for (; t < 2000 && !tripped; t++) { if (t % 200 == 199) thermal_guard_reset_keep_drift(&s); tripped = thermal_guard_tick(&s, &cfg, &in); }
        TEST_CHECK(tripped && s.reason == THERMAL_GUARD_TRIP_FROZEN && t < 700, "a frozen reading behind a flickering contact is still found");
    }
}
