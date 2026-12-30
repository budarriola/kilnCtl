// Unit tests for the TCNOISE detector (control/tc_noise_detect.h, docs/sim/TCNOISE_STUDY.md): pure core, advice only.
// The real fault is a two-level offset of the RAW reading that follows the zone's own heater (a step within one sample, then flat).
#include "test_common.h"
#include "../drivers/control/tc_noise_detect.h"
#include "test_tc_noise_real_extract.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct { tcn_t s; } fz_t;
static void fz_init(fz_t *f) { memset(f, 0, sizeof(*f)); tcn_clear(&f->s); }

/* a small deterministic generator (no rand(): the tests must be repeatable) */
static unsigned s_rng = 12345u;
static float rnd(void) { s_rng = s_rng * 1664525u + 1013904223u; return (float)((s_rng >> 8) & 0xFFFF) / 65536.0f; }

/* One 1 s tick of a heater window: the relay is on for `on_s` of every `period_s`, started `phase` seconds into the window. The reading is a slow ramp plus
 * `step` C while the heater is on (the two-level offset), plus noise. Returns the second of the first latch (0 if none inside `secs`). */
static unsigned run_window(fz_t *f, unsigned period_s, float on_s, unsigned phase, float step, float ramp_c_per_s, float noise_c, unsigned secs, float cap)
{
    bool prev_on = false; /* the reading of a tick is taken BEFORE that tick's relay command, so it shows the previous tick's state */
    for (unsigned t = 0; t < secs; t++) {
        const float pos = (float)((t + phase) % period_s);
        const bool on = pos < on_s;
        const float r = 900.0f + ramp_c_per_s * (float)t + (prev_on ? step : 0.0f) + noise_c * (rnd() - 0.5f);
        prev_on = on;
        const int8_t e = tcn_edge(&f->s, on);
        if (tcn_tick(&f->s, r, true, e, 0, 1.0f, cap) && f->s.latched) return t + 1u;
    }
    return 0u;
}

static void test_phase_duty_table(void)
{
    printf("  TCNOISE phase x duty table (step 6 C, 60 phases each, on and off times of at least 8 s; minutes of the slowest of 60 phases to latch, -1 = some phase never)\n");
    printf("  period minon  d=.05 .10 .15 .20 .30 .50 .65 .80 .90 .95\n");
    const float duties[] = {0.05f, 0.10f, 0.15f, 0.20f, 0.30f, 0.50f, 0.65f, 0.80f, 0.90f, 0.95f};
    unsigned always_mid = 0u, cells_mid = 0u;
    for (unsigned period = 60u; period <= 120u; period += 60u) {
        for (unsigned mi = 0; mi < 2u; mi++) {
            const float min_on = mi == 0u ? 8.0f : 12.0f;
            char row[160];
            int o = snprintf(row, sizeof(row), "  %5u %5.0f ", period, (double)min_on);
            for (unsigned di = 0; di < 10u; di++) {
                float on_s = duties[di] * (float)period;
                if (on_s < min_on) on_s = min_on;
                if ((float)period - on_s < min_on) on_s = (float)period - min_on;
                unsigned worst = 0u; bool never = false;
                for (unsigned ph = 0; ph < 60u; ph++) {
                    s_rng = 777u + ph;
                    fz_t f; fz_init(&f);
                    const unsigned t = run_window(&f, period, on_s, ph, 6.0f, 0.02f, 0.2f, 3600u, 0.0f);
                    if (t == 0u) never = true; else if (t > worst) worst = t;
                }
                o += snprintf(row + o, sizeof(row) - (size_t)o, " %4d", never ? -1 : (int)((worst + 59u) / 60u));
                { cells_mid++; if (!never && worst <= 1800u) always_mid++; }
            }
            printf("%s\n", row);
        }
    }
    TEST_CHECK(always_mid == cells_mid, "every one of 60 phases latches inside 30 min at every duty from 0.05 to 0.95 (windows 60 and 120 s, minimum on or off time 8 and 12 s)");
    /* too short an on or off time (under 8 s: no second reading after the settling time): no edge is evaluated, so the detector is blind, never wrong */
    fz_t f; fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 1.0f, 0u, 6.0f, 0.02f, 0.2f, 3600u, 0.0f) == 0u, "an on time of 1 s is not evaluated: no latch, no false claim");
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 5.0f, 0u, 6.0f, 0.02f, 0.2f, 3600u, 0.0f) == 0u, "an on time of 5 s is not evaluated at either edge");
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 55.0f, 0u, 6.0f, 0.02f, 0.2f, 3600u, 0.0f) == 0u, "an off time of 5 s is not evaluated at either edge");
    /* between about 7 and 8 s only the edge whose far side is short is lost: the other still counts */
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 7.0f, 0u, 6.0f, 0.02f, 0.2f, 3600u, 0.0f) != 0u, "an on time of 7 s: the opening edge (7 s of on-level before it) is still evaluated and latches");
}

static void test_healthy_and_limits(void)
{
    fz_t f;
    /* healthy slow kiln, smooth response to the heater: no step */
    fz_init(&f);
    unsigned t_l = 0u; bool on = false; float v = 900.0f, rate = 0.0f;
    for (unsigned t = 0; t < 7200u && !t_l; t++) {
        on = ((t / 30u) % 2u) == 0u;
        rate += ((on ? 0.12f : -0.05f) - rate) * 0.15f; /* first-order response of the slope, up to 0.12 C/s = 7 C/min */
        v += rate;
        if (tcn_tick(&f.s, v + 0.1f * (rnd() - 0.5f), true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f)) t_l = t + 1u;
    }
    TEST_CHECK(t_l == 0u, "a healthy kiln that responds smoothly to its heater never latches");
    TEST_CHECK(f.s.max_ratio < 0.5f, "...and its largest edge step is under half the limit");
    printf("  healthy smooth response: largest own-edge step / limit %.2f\n", (double)f.s.max_ratio);
    /* healthy small kiln with a fast bare thermocouple: 1 C/s climb, edge response in 3 s */
    fz_init(&f);
    on = false; v = 400.0f; rate = 0.0f; t_l = 0u;
    for (unsigned t = 0; t < 3600u; t++) {
        on = ((t / 20u) % 2u) == 0u;
        rate += ((on ? 1.0f : 0.2f) - rate) * 0.3f;
        v += rate;
        if (tcn_tick(&f.s, v, true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f)) t_l = t + 1u;
    }
    TEST_CHECK(t_l == 0u, "a small fast kiln (1 C/s climb, 3 s response) never latches: its limit scales with its measured rise");
    printf("  fast small kiln: measured rise %.2f C/s, limit %.1f C, largest own-edge step / limit %.2f\n", (double)tcn_rise_recent(&f.s), (double)tcn_dmin_c(&f.s, 0.0f), (double)f.s.max_ratio);
    TEST_CHECK(tcn_rise_recent(&f.s) > 0.5f && tcn_dmin_c(&f.s, 0.0f) > 15.0f, "the limit grew with the measured rise");
    /* the same bare fast thermocouple with no max ramp set, 20 noise seeds (sd 0.2 C): the measured rise covers it, never a latch (an earlier whole-firing-maximum rule latched 16 of 20 such runs with the cap unset and noise) */
    { unsigned lat = 0u;
      for (unsigned seed = 0; seed < 20u; seed++) {
          s_rng = 900u + seed * 31u; fz_init(&f);
          float vv = 400.0f, rr = 0.0f;
          for (unsigned t = 0; t < 3600u; t++) { const bool o2 = ((t / 20u) % 2u) == 0u; rr += ((o2 ? 1.0f : 0.2f) - rr) * 0.3f; vv += rr; (void)tcn_tick(&f.s, vv + 0.4f * (rnd() - 0.5f), true, tcn_edge(&f.s, o2), 0, 1.0f, 0.0f); }
          if (f.s.latched) lat++;
      }
      printf("  bare fast kiln, no max ramp set, noise sd 0.12 C, 20 seeds of 1 h: %u latched\n", lat);
      TEST_CHECK(lat == 0u, "a bare fast thermocouple with no max ramp set never latches (the measured rise covers it)"); }
    /* a configured rate cap raises the limit before anything is measured */
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 30.0f, 0u, 6.0f, 0.02f, 0.2f, 3600u, 0.5f) == 0u, "a 0.5 C/s configured rate gives a 20 C limit: a 6 C step is not an event");
    /* 3 C is the floor: a step of 2 C is quiet, a step of 4 C latches */
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 30.0f, 0u, 2.0f, 0.0f, 0.1f, 3600u, 0.0f) == 0u, "a 2 C step does not latch");
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 30.0f, 0u, 4.0f, 0.0f, 0.1f, 3600u, 0.0f) != 0u, "a 4 C step latches");
    /* the consistently opposite sign also latches (a sensor that reads low while heating) */
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 30.0f, 0u, -6.0f, 0.0f, 0.1f, 3600u, 0.0f) != 0u, "a step of the opposite sign at every edge latches too");
    /* a lid-like step (one big move, then flat, no own edge) never latches */
    fz_init(&f);
    unsigned lid = 0u;
    for (unsigned t = 0; t < 3600u; t++) { const bool o2 = ((t / 30u) % 2u) == 0u; if (tcn_tick(&f.s, 900.0f + (t > 1000u ? -30.0f : 0.0f), true, tcn_edge(&f.s, o2), 0, 1.0f, 0.0f)) lid = t; }
    TEST_CHECK(lid == 0u, "one lid-sized step with no relation to the edges does not latch");
}

static void test_random_spikes(void)
{
    /* isolated 8 C spikes away from edges (a bad wire), 4 and 15 per hour, over a healthy kiln cycling at duty 0.5: must not latch (reviewer finding, 119 of 120 false at 15 per hour) */
    for (unsigned k = 0; k < 2u; k++) {
        const unsigned per_hour = k == 0u ? 4u : 15u;
        unsigned latched = 0u;
        for (unsigned run = 0; run < 120u; run++) {
            s_rng = 4000u + run * 7u + k;
            fz_t f; fz_init(&f);
            for (unsigned t = 0; t < 3600u; t++) {
                const bool on = ((t + 11u) % 60u) < 30u;
                float r = 900.0f + 0.02f * (float)t + 0.1f * (rnd() - 0.5f);
                if (rnd() < (float)per_hour / 3600.0f) r += 8.0f; /* a one-second spike */
                (void)tcn_tick(&f.s, r, true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f);
            }
            if (f.s.latched) latched++;
        }
        printf("  random 8 C one-second spikes, %u per hour, 120 runs of 1 h: %u false latches\n", per_hour, latched);
        TEST_CHECK(latched == 0u, "isolated spikes away from the edges never latch");
    }
    /* a spike train of longer pulses (3 s) at 15 per hour */
    unsigned latched = 0u;
    for (unsigned run = 0; run < 120u; run++) {
        s_rng = 9000u + run * 13u;
        fz_t f; fz_init(&f);
        unsigned left = 0u;
        for (unsigned t = 0; t < 3600u; t++) {
            const bool on = ((t + 5u) % 60u) < 30u;
            if (left == 0u && rnd() < 15.0f / 3600.0f) left = 3u;
            float r = 900.0f + 0.02f * (float)t + 0.1f * (rnd() - 0.5f) + (left ? 8.0f : 0.0f);
            if (left) left--;
            (void)tcn_tick(&f.s, r, true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f);
        }
        if (f.s.latched) latched++;
    }
    printf("  random 8 C 3 s pulses, 15 per hour, 120 runs of 1 h: %u false latches\n", latched);
    TEST_CHECK(latched == 0u, "3 s pulses away from the edges never latch");
    /* the real fault with spikes added still latches: own-edge steps dominate */
    unsigned det = 0u;
    for (unsigned run = 0; run < 20u; run++) {
        s_rng = 31u + run;
        fz_t f; fz_init(&f);
        for (unsigned t = 0; t < 1800u; t++) {
            const bool on = ((t + 17u) % 60u) < 36u;
            const bool was_on = ((t + 16u) % 60u) < 36u; /* the reading of a tick is taken before that tick's command */
            float r = 900.0f + 0.02f * (float)t + (was_on ? 6.0f : 0.0f) + 0.1f * (rnd() - 0.5f);
            if (rnd() < 4.0f / 3600.0f) r += 8.0f;
            (void)tcn_tick(&f.s, r, true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f);
        }
        if (f.s.latched) det++;
    }
    printf("  the real fault (6 C, 36 s on of 60 s) plus 4 isolated 8 C spikes per hour: latched in %u of 20 runs within 30 min\n", det);
    TEST_CHECK(det == 20u, "the real fault plus 4 spikes per hour still latches in all 20 runs");
}

static void test_invalid_and_state(void)
{
    fz_t f;
    /* invalid, NaN: no latch from a 0 C reading */
    fz_init(&f);
    for (unsigned t = 0; t < 600u; t++) { const bool on = ((t % 60u) < 30u); (void)tcn_tick(&f.s, on ? NAN : 900.0f, true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f); }
    TEST_CHECK(!f.s.latched, "NaN readings are invalid samples");
    /* off / clear / resume */
    fz_init(&f);
    TEST_CHECK(run_window(&f, 60u, 30u * 1.0f, 0u, 6.0f, 0.0f, 0.1f, 1800u, 0.0f) != 0u, "latches");
    tcn_off(&f.s);
    TEST_CHECK(f.s.latched, "tcn_off keeps the latch (shown for the rest of the firing)");
    tcn_clear(&f.s);
    TEST_CHECK(!f.s.latched && f.s.n_pos == 0u, "tcn_clear starts over at the next run");
    /* an all-zero struct is a valid empty state */
    tcn_t z; memset(&z, 0, sizeof(z));
    TEST_CHECK(!tcn_tick(&z, 900.0f, true, 0, 0, 1.0f, 0.0f), "an all-zero state works without tcn_clear");
    /* the door-opening cannot raise the limit (rises only), a spike is not measured */
    fz_init(&f);
    for (unsigned t = 0; t < 400u; t++) {
        float r = 900.0f + 0.03f * (float)t;
        if (t == 150u) r += 40.0f; /* a one-sample spike */
        if (t >= 200u && t < 230u) r -= 30.0f; /* a door opening: a drop and a recovery */
        (void)tcn_tick(&f.s, r, true, 0, 0, 1.0f, 0.0f);
    }
    TEST_CHECK(tcn_rise_recent(&f.s) < 0.2f, "a spike and a door opening do not raise the measured rise");
}

/* ---- one direct test per part of the rule (each survives only if its part exists; every one is negtested with tools/negtest.ps1) ---- */
typedef struct {
    const unsigned *own, *peer;   /* second at which the command toggles (the relay starts off); ascending */
    unsigned n_own, n_peer;
    float step_own, step_peer;    /* level added while the (previous tick's) command is on */
    float ramp;                   /* C/s */
    float cap;                    /* configured max ramp, C/s (0 none) */
    float (*extra)(unsigned t);   /* additive offset by time (level shifts, a door dip), NULL none */
    bool (*invalid)(unsigned t);  /* true: this tick's reading is invalid, NULL none */
    float (*step_of)(unsigned t); /* step_own by time, NULL = step_own */
} scr_t;

static bool scr_state(const unsigned *tg, unsigned n, unsigned t) /* command state of tick t: off before the first toggle, on after an odd number of toggles up to t */
{
    unsigned k = 0u;
    for (unsigned i = 0; i < n && tg[i] <= t; i++) k++;
    return (k & 1u) != 0u;
}

static void scr_run(fz_t *f, const scr_t *sc, unsigned secs)
{
    bool pe_prev = false;
    for (unsigned t = 0; t < secs; t++) {
        const bool own = scr_state(sc->own, sc->n_own, t), peer = scr_state(sc->peer, sc->n_peer, t);
        const bool own_prev = t > 0u && scr_state(sc->own, sc->n_own, t - 1u), peer_prev = t > 0u && scr_state(sc->peer, sc->n_peer, t - 1u);
        const float so = sc->step_of ? sc->step_of(t) : sc->step_own;
        float r = 900.0f + sc->ramp * (float)t + (own_prev ? so : 0.0f) + (peer_prev ? sc->step_peer : 0.0f) + (sc->extra ? sc->extra(t) : 0.0f);
        const int8_t e = tcn_edge(&f->s, own);
        const int8_t pe = (peer != pe_prev) ? (peer ? (int8_t)1 : (int8_t)-1) : (int8_t)0;
        pe_prev = peer;
        (void)tcn_tick(&f->s, r, !(sc->invalid && sc->invalid(t)), e, pe, 1.0f, sc->cap);
    }
}

static float sx_shifts(unsigned t) { return t >= 30u && t < 60u ? 10.0f : 0.0f; }          /* two stray level shifts: +10 at 30 s, back at 60 s */
static bool  sx_inv_after_edge(unsigned t) { const unsigned m = t % 30u; return t >= 30u && m >= 1u && m <= 3u; } /* 3 invalid readings right after every edge (edges at multiples of 30) */
static float sx_flip(unsigned t) { return t < 150u ? 6.0f : -6.0f; }
static float sx_door20(unsigned t) { return t < 600u ? 0.0f : (t < 605u ? -4.0f * (float)(t - 600u) : (t < 665u ? -20.0f + 20.0f * (float)(t - 605u) / 60.0f : 0.0f)); }
static float sx_door50(unsigned t) { return t < 600u ? 0.0f : (t < 605u ? -10.0f * (float)(t - 600u) : (t < 665u ? -50.0f + 50.0f * (float)(t - 605u) / 60.0f : 0.0f)); }
static float sx_door100(unsigned t) { return t < 600u ? 0.0f : (t < 605u ? -20.0f * (float)(t - 600u) : (t < 665u ? -100.0f + 100.0f * (float)(t - 605u) / 60.0f : 0.0f)); }

static void test_rule_parts(void)
{
    fz_t f;
    /* 1: one event is not enough, three are */
    { static const unsigned own2[] = {100u, 130u}, own3[] = {100u, 130u, 160u};
      scr_t sc = {own2, NULL, 2u, 0u, 6.0f, 0.0f, 0.0f, 0.0f, NULL, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 300u);
      TEST_CHECK(f.s.n_pos == 2u && !f.s.latched, "two events of one sign do not latch (one event latching would be a false alarm per bump)");
      sc.own = own3; sc.n_own = 3u;
      fz_init(&f); scr_run(&f, &sc, 300u);
      TEST_CHECK(f.s.n_pos == 3u && f.s.latched, "the third event of one sign latches"); }
    /* 2: the sign counts: two edge-signed events and one opposite event are not three of one kind */
    { static const unsigned own3[] = {100u, 130u, 170u};
      scr_t sc = {own3, NULL, 3u, 0u, 0.0f, 0.0f, 0.0f, 0.0f, NULL, NULL, sx_flip};
      fz_init(&f); scr_run(&f, &sc, 200u);
      TEST_CHECK(f.s.n_pos == 2u && f.s.n_neg == 1u && !f.s.latched, "two events with the edge's sign and one with the opposite sign are two lists, no latch"); }
    /* 3: the peer veto: the reading also moves at another zone's edges standing alone (three before the own events) */
    { static const unsigned peer[] = {10u, 30u, 50u}, own3[] = {100u, 120u, 140u};
      scr_t sc = {own3, peer, 3u, 3u, 6.0f, 6.0f, 0.0f, 0.0f, NULL, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 300u);
      TEST_CHECK(f.s.n_pos == 3u && f.s.n_pev == 3u && !f.s.latched, "three own events and three events at a neighbour's lone edges: vetoed (the reading follows the neighbour)");
      sc.n_peer = 0u; sc.step_peer = 0.0f;
      fz_init(&f); scr_run(&f, &sc, 300u);
      TEST_CHECK(f.s.latched, "the same own events without the neighbour's steps latch (the veto test is not vacuous)"); }
    /* 4: stray dominance: two stray level shifts away from every edge outweigh three own events */
    { static const unsigned own3[] = {100u, 120u, 140u};
      scr_t sc = {own3, NULL, 3u, 0u, 6.0f, 0.0f, 0.0f, 0.0f, sx_shifts, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 300u);
      TEST_CHECK(f.s.n_pos == 3u && f.s.n_stray >= 2u && !f.s.latched, "three own events with two stray jumps away from the edges: no latch (a bad wire, not this fault)");
      sc.extra = NULL;
      fz_init(&f); scr_run(&f, &sc, 300u);
      TEST_CHECK(f.s.latched, "without the stray jumps the same events latch"); }
    /* 5: the trend before the edge is subtracted: a 2.0 C step on a 0.14 C/s climb (about 3.5 C apparent, above the limit of 3 C) is not an event; on a flat reading 4 C is */
    { unsigned own[10];
      for (unsigned k = 0; k < 5u; k++) { own[2u * k] = 100u + 60u * k; own[2u * k + 1u] = 110u + 60u * k; }
      scr_t sc = {own, NULL, 10u, 0u, 2.0f, 0.0f, 0.14f, 0.0f, NULL, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 450u);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f, "a heater that is switched on is not learned from the readings taken before the switch (the climb of 0.14 C/s was read with the heater off)");
      TEST_CHECK(f.s.n_pos == 0u && f.s.n_neg == 0u && !f.s.latched && f.s.max_ratio < 1.0f, "a 2.0 C step on a 0.14 C/s climb is below the limit once the climb before the edge is subtracted"); }
    /* 6: the 30 min window: events 33 min apart never make three */
    { static const unsigned own[] = {100u, 130u, 2000u, 2030u, 4000u, 4030u};
      scr_t sc = {own, NULL, 6u, 0u, 6.0f, 0.0f, 0.0f, 0.0f, NULL, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 4150u);
      TEST_CHECK(f.s.n_pos >= 2u && !f.s.latched && f.s.max_inside == 2u, "events further apart than 30 min never add up"); }
    /* 9: an invalid reading right after an edge drops that edge (no event from the readings around the gap) */
    { unsigned own[120];
      for (unsigned k = 0; k < 120u; k++) own[k] = 30u * (k + 1u);
      scr_t sc = {own, NULL, 120u, 0u, 6.0f, 0.0f, 0.0f, 0.0f, NULL, sx_inv_after_edge, NULL};
      fz_init(&f); scr_run(&f, &sc, 3600u);
      TEST_CHECK(f.s.n_pos == 0u && f.s.n_neg == 0u && !f.s.latched, "3 invalid readings after every edge: no edge is evaluated, no latch");
      sc.invalid = NULL;
      fz_init(&f); scr_run(&f, &sc, 3600u);
      TEST_CHECK(f.s.latched, "the same edges with valid readings latch"); }
}

/* The learned rise (the limit's measured part): bounded, expiring, never from a fall, the heater off or the fault's own tail. A smooth climb of `rate` C/s from second `t0` for `secs`. */
static float lr_climb(unsigned t, unsigned t0, unsigned secs, float rate)
{
    if (t < t0) return 0.0f;
    if (t < t0 + secs) return rate * (float)(t - t0);
    return rate * (float)secs;
}
static float sx_climb_a(unsigned t) { return lr_climb(t, 20u, 60u, 0.5f); }
static float sx_tail(unsigned t) { return t < 20u ? 0.0f : (t < 31u ? 1.0f * (float)(t - 20u) : 11.0f); } /* the fault's own tail: rises for 11 s after the edge at 20 s */
static float sx_fall02(unsigned t) { return -0.2f * (float)t; }
static float sx_door_then_climb(unsigned t) { return sx_door50(t) + (t > 665u ? lr_climb(t, 700u, 60u, 0.5f) : 0.0f); }

static void test_learned_rise(void)
{
    fz_t f;
    /* heater on from the start, smooth climb 0.5 C/s: learned */
    { static const unsigned own[] = {1u};
      scr_t sc = {own, NULL, 1u, 0u, 0.0f, 0.0f, 0.0f, 0.0f, sx_climb_a, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 100u);
      TEST_CHECK(tcn_rise_recent(&f.s) > 0.45f && tcn_rise_recent(&f.s) < 0.55f && tcn_dmin_c(&f.s, 0.0f) > 18.0f, "a smooth climb of 0.5 C/s with the heater on is learned: the limit grows to 20 C");
      /* a configured max ramp bounds it: 300 C/h gives at most 2 x 0.0833 C/s -> 6.7 C */
      TEST_CHECK(tcn_dmin_c(&f.s, 300.0f / 3600.0f) < 6.8f && tcn_dmin_c(&f.s, 300.0f / 3600.0f) > 6.5f, "with a configured max ramp of 300 C/h the measured rise counts at most twice that: limit 6.7 C");
      /* it expires: no rise measured for more than 30 min */
      scr_t sc2 = sc; sc2.extra = NULL; /* flat afterwards */
      for (unsigned t = 100u; t < 2000u; t++) (void)tcn_tick(&f.s, 930.0f, true, 0, 0, 1.0f, 0.0f);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f && tcn_dmin_c(&f.s, 0.0f) == TCN_D_MIN_C, "the measured rise expires after 30 min: the limit is back at 3 C"); }
    /* heater off: nothing learned */
    { scr_t sc = {NULL, NULL, 0u, 0u, 0.0f, 0.0f, 0.0f, 0.0f, sx_climb_a, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 100u);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f, "a climb with the heater off (a neighbour's heat, a door closing) is not learned"); }
    /* the fault's own tail right after an own edge: not learned */
    { static const unsigned own[] = {20u};
      scr_t sc = {own, NULL, 1u, 0u, 0.0f, 0.0f, 0.0f, 0.0f, sx_tail, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 100u);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f, "a tail of 1 C/s for 11 s after an own edge is not learned"); }
    /* a fall that normal cooling does not explain is never learned, and recovery climbing in the 10 min after it is not either */
    { static const unsigned own[] = {1u};
      scr_t sc = {own, NULL, 1u, 0u, 0.0f, 0.0f, 0.0f, 0.0f, sx_fall02, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 200u);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f && tcn_dmin_c(&f.s, 0.0f) == TCN_D_MIN_C, "a fall of 0.2 C/s (normal cooling) does not raise the limit");
      scr_t sc2 = {own, NULL, 1u, 0u, 0.0f, 0.0f, 0.0f, 0.0f, sx_door_then_climb, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc2, 1000u);
      TEST_CHECK(tcn_rise_recent(&f.s) < 0.01f, "the recovery after a door opening (50 C in 60 s) and a later 0.5 C/s climb inside the next 10 min are not learned"); }
}

/* The door opening and the later fault, at the core: a plant that rises at max ramp 300 C/h with its heater cycling 30 s on and 30 s off; a door dip of D C at 600 s; the fault (a 6 C two-level offset)
 * starts 40 min after the door. First second of the latch, 0 none. */
static unsigned door_run(float dip, bool fault, float cap)
{
    fz_t f; fz_init(&f);
    const unsigned t_fault = 600u + 2400u;
    unsigned latched_at = 0u;
    bool prev_on = false;
    s_rng = 5u + (unsigned)dip;
    for (unsigned t = 0; t < 7200u; t++) {
        const bool on = ((t / 30u) % 2u) == 0u;
        float d = 0.0f;
        if (t >= 600u) { const float x = (float)(t - 600u); d = x < 5.0f ? -dip * x / 5.0f : (x < 65.0f ? -dip + dip * (x - 5.0f) / 60.0f : 0.0f); }
        const float r = 900.0f + 0.0833f * (float)t + d + ((fault && t >= t_fault && prev_on) ? 6.0f : 0.0f) + 0.1f * (rnd() - 0.5f);
        prev_on = on;
        if (tcn_tick(&f.s, r, true, tcn_edge(&f.s, on), 0, 1.0f, cap) && latched_at == 0u) latched_at = t;
    }
    return latched_at;
}

static void test_door_cases(void)
{
    const float dips[3] = {20.0f, 50.0f, 100.0f};
    for (unsigned k = 0; k < 3u; k++) {
        for (unsigned c = 0; c < 2u; c++) {
            const float cap = c == 0u ? 300.0f / 3600.0f : 0.0f;
            const unsigned healthy = door_run(dips[k], false, cap);
            const unsigned fault = door_run(dips[k], true, cap);
            printf("  door opening %3.0f C (60 s recovery), max ramp %s: healthy latch %s; 6 C fault from 40 min after the door: latched %s%u s after its start\n", (double)dips[k], c == 0u ? "300 C/h" : "not set", healthy ? "YES" : "no",
                   fault ? "" : "NEVER ", fault ? fault - 3000u : 0u);
            TEST_CHECK(healthy == 0u, "a door opening alone never latches");
            TEST_CHECK(fault >= 3000u && fault - 3000u <= 1800u, "a 6 C fault 40 min after a door opening latches within 30 min of its start");
        }
    }
}

/* The real raw extract rebuilt at the production tick (1 s): the readings between the 10 s rows are interpolated, a row pair with a relay change is a step that starts `delay` s after the edge and settles with
 * time constant `tau` s; the edge of each relay lands on a random second inside its 10 s row. Returns the second of day of the first latch (0 none). */
static unsigned replay_1s(unsigned zi, unsigned start_sod, unsigned delay, float tau, unsigned seed)
{
    static const float *const rt[3] = {k_tcn_real_t0, k_tcn_real_t1, k_tcn_real_t2};
    static const unsigned char *const ro[3] = {k_tcn_real_on0, k_tcn_real_on1, k_tcn_real_on2};
    fz_t f; fz_init(&f);
    s_rng = seed * 2654435761u + zi * 977u + 13u;
    unsigned first = 0u;
    bool on_prev[3] = {false, false, false};
    bool on_init = false;
    for (unsigned i = 0; i + 1u < TCN_REAL_N; i++) {
        if (k_tcn_real_sod[i] < start_sod) continue;
        const unsigned n = k_tcn_real_sod[i + 1u] - k_tcn_real_sod[i];
        if (n > 15u) { tcn_off(&f.s); on_init = false; continue; } /* a gap in the log */
        unsigned te[3];
        bool chg[3];
        for (unsigned z = 0; z < 3u; z++) { chg[z] = ro[z][i + 1u] != ro[z][i]; te[z] = (unsigned)(rnd() * (float)n) % n; }
        if (!on_init) { for (unsigned z = 0; z < 3u; z++) on_prev[z] = ro[z][i] != 0u; on_init = true; (void)tcn_edge(&f.s, on_prev[zi]); }
        float v_prev_level = rt[zi][i];
        const float vi = rt[zi][i], vn = rt[zi][i + 1u];
        const bool step_pair = chg[zi];
        for (unsigned k = 0; k < n; k++) {
            const unsigned sec = k_tcn_real_sod[i] + k;
            int8_t e[3] = {0, 0, 0};
            bool on_now[3];
            for (unsigned z = 0; z < 3u; z++) {
                on_now[z] = chg[z] ? (k >= te[z] ? ro[z][i + 1u] != 0u : ro[z][i] != 0u) : ro[z][i] != 0u;
                e[z] = on_now[z] != on_prev[z] ? (on_now[z] ? (int8_t)1 : (int8_t)-1) : (int8_t)0;
                on_prev[z] = on_now[z];
            }
            float reading;
            if (!step_pair) {
                reading = vi + (vn - vi) * (float)k / (float)n;
            } else {
                /* before the step: the old level plus the slow drift; the jump starts delay seconds after the edge second (the reading of a tick is taken before that tick's command) */
                const float drift = 0.0f;
                const float t_since = (float)k - (float)(te[zi] + 1u + delay);
                float frac = t_since < 0.0f ? 0.0f : (tau <= 0.0f ? 1.0f : 1.0f - expf(-(t_since + 1.0f) / tau));
                reading = v_prev_level + drift + (vn - vi) * frac;
            }
            const int8_t ee = tcn_edge(&f.s, on_now[zi]);
            (void)e;
            int8_t pe[3] = {0, 0, 0};
            for (unsigned z = 0; z < 3u; z++) pe[z] = e[z];
            if (tcn_tick(&f.s, reading, true, ee, tcn_peer_edge(pe, 3u, (uint8_t)zi), 1.0f, 0.0f) && first == 0u) first = sec;
        }
        (void)on_init;
    }
    return first;
}

static void test_real_1s(void)
{
    const unsigned starts[3] = {6u * 3600u + 29u * 60u, 7u * 3600u + 30u * 60u, 8u * 3600u};
    printf("  1 s replay of the real raw extract, random edge second inside each 10 s row, step delay 0..3 s, transition tau 0 and 3 s, 40 draws each:\n");
    printf("  start    delay tau  top latched <=10min  top median s  middle latched  bottom latched\n");
    for (unsigned k = 0; k < 3u; k++) {
        for (unsigned ti = 0; ti < 2u; ti++) {
            const float tau = ti == 0u ? 0.0f : 3.0f;
            for (unsigned delay = 0; delay < 4u; delay++) {
                unsigned top_ok = 0u, mid = 0u, bot = 0u, draws = 0u;
                unsigned lat[40];
                for (unsigned d = 0; d < 40u; d++) {
                    const unsigned t0 = replay_1s(0u, starts[k], delay, tau, 100u + d);
                    if (t0 != 0u && t0 - starts[k] <= 600u) top_ok++;
                    lat[d] = t0 ? t0 - starts[k] : 99999u;
                    if (replay_1s(1u, starts[k], delay, tau, 200u + d) != 0u) mid++;
                    if (replay_1s(2u, starts[k], delay, tau, 300u + d) != 0u) bot++;
                    draws++;
                }
                for (unsigned a = 0; a < 40u; a++) for (unsigned b = a + 1u; b < 40u; b++) if (lat[b] < lat[a]) { const unsigned x = lat[a]; lat[a] = lat[b]; lat[b] = x; }
                printf("  %02u:%02uZ %5u %3.0f  %3u of %u            %5u          %2u             %2u\n", starts[k] / 3600u, starts[k] / 60u % 60u, delay, (double)tau, top_ok, draws, lat[20], mid, bot);
                if (k < 2u) TEST_CHECK(top_ok * 100u >= draws * 95u, "1 s replay: the top zone latches within 10 min in at least 95 percent of the draws");
                TEST_CHECK(mid == 0u && bot == 0u, "1 s replay: the middle and bottom zones never latch");
            }
        }
    }
    { unsigned early = 0u; for (unsigned d = 0; d < 20u; d++) { const unsigned t = replay_1s(0u, 6u * 3600u + 20u * 60u, 1u, 0.0f, 500u + d); if (t != 0u && t < 6u * 3600u + 29u * 60u) early++; }
      TEST_CHECK(early == 0u, "the top zone does not latch before the fault began (06:29Z)"); }
}

/* ---- final fixes: the pause memory, the slope rule, the seed, the clear, the fall memory, the end of the after-window (each negtested) ---- */
static float tr_level(unsigned t, unsigned edge, unsigned lag, float step, unsigned trans) /* a two-level offset that starts `lag` s after the edge and takes `trans` s */
{
    if (t <= edge + lag) return 0.0f;
    const unsigned d = t - edge - lag;
    return d >= trans ? step : step * (float)d / (float)trans;
}

static void test_final_fixes(void)
{
    fz_t f;
    /* M2: the sampling was reset (a pause, or one invalid reading) shortly after an own edge: the fault's own step, still arriving, is NOT a healthy rise. Without hold_t the edge before the reset was
     * forgotten (last_own_t far in the past) and the step was learned: the limit grew to 20 C or more and the fault was found after 30 min instead of 2 min. */
    { static const unsigned lag[4] = {2u, 2u, 1u, 2u}, trans[4] = {2u, 3u, 5u, 5u};
      for (unsigned mode = 0; mode < 2u; mode++) {
          for (unsigned c = 0; c < 4u; c++) {
              fz_init(&f);
              for (unsigned t = 0; t < 135u; t++) {
                  const bool on = t >= 100u;
                  const float r = 900.0f + tr_level(t, 100u, lag[c], 6.0f, trans[c]);
                  const int8_t ed = tcn_edge(&f.s, on);
                  if (mode == 0u && t == 101u) tcn_off(&f.s);           /* a pause: the edge memory is gone too (the first tick after it has no edge) */
                  (void)tcn_tick(&f.s, r, !(mode == 1u && t == 101u), mode == 0u && t == 101u ? (int8_t)0 : ed, 0, 1.0f, 0.0f); /* mode 1: one invalid reading */
              }
              TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f && tcn_dmin_c(&f.s, 0.0f) == TCN_D_MIN_C,
                         mode == 0u ? "pause and resume 1 s after an edge with a 2 to 5 s transition: the step is not learned as a healthy rise"
                                    : "one invalid reading 1 s after an edge with a 2 to 5 s transition: the step is not learned as a healthy rise");
          }
      } }
    /* M4: the slope rule. A plant that FALLS 0.35 C/s while the heater is off and is flat while it is on has no fault, but its edges show steps of 3.5 C against the trend measured before them: with the rule they are
     * quiet, without it (or with the slope signed) they latch. A real 4.5 C step on a 0.1 C/s climb must still latch (3 x 10 s x 0.1 = 3 C < 4.5 C), which x6 would miss (6 C). */
    { float v = 0.0f; bool prev = false;
      fz_init(&f);
      for (unsigned t = 0; t < 1800u; t++) {
          const bool on = ((t / 30u) % 2u) == 1u;
          if (!prev) v -= 0.35f;
          prev = on;
          (void)tcn_tick(&f.s, 1200.0f + v, true, tcn_edge(&f.s, on), 0, 1.0f, 0.0f);
      }
      TEST_CHECK(!f.s.latched && f.s.n_pos == 0u && f.s.n_neg == 0u && f.s.max_ratio < 1.0f, "a plant whose slope changes at its heater edges is quiet (the slope rule)");
      printf("  slope-change plant: largest step / limit %.2f\n", (double)f.s.max_ratio); }
    { static unsigned own[60];
      for (unsigned k = 0; k < 60u; k++) own[k] = 100u + 30u * k;
      scr_t sc = {own, NULL, 60u, 0u, 4.5f, 0.0f, 0.1f, 0.0f, NULL, NULL, NULL};
      fz_init(&f); scr_run(&f, &sc, 1800u);
      TEST_CHECK(f.s.latched, "a real 4.5 C step on a 0.1 C/s climb latches: the slope allowance (3 x 10 s of the slope) stays below it"); }
    /* L3: tcn_seed lands once, in the current bucket, and expires; tcn_clear forgets the seeded rise; the unexplained fall survives a dropout */
    { fz_init(&f);
      tcn_seed(&f.s, 0.2f);
      TEST_CHECK(f.s.seeded && tcn_rise_recent(&f.s) == 0.2f, "tcn_seed stores the rise");
      tcn_seed(&f.s, 0.5f);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.2f, "a second tcn_seed does nothing");
      for (unsigned t = 0; t < 2000u; t++) (void)tcn_tick(&f.s, 930.0f, true, 0, 0, 1.0f, 0.0f);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f, "the seeded rise expires like a measurement (30 min)");
      fz_init(&f); tcn_seed(&f.s, 0.2f); tcn_clear(&f.s);
      TEST_CHECK(!f.s.seeded && tcn_rise_recent(&f.s) == 0.0f, "tcn_clear forgets the seeded rise and the seeded flag");
      tcn_seed(&f.s, 0.1f);
      TEST_CHECK(tcn_rise_recent(&f.s) == 0.1f, "a seed after tcn_clear lands again");
      fz_init(&f); tcn_seed(&f.s, NAN); tcn_seed(&f.s, 0.4f);
      TEST_CHECK(f.s.seeded && tcn_rise_recent(&f.s) == 0.0f, "a non-finite seed stores nothing and still counts as the one seed"); }
    for (unsigned with_fall = 0; with_fall < 2u; with_fall++) {
        fz_init(&f);
        for (unsigned t = 0; t < 400u; t++) {
            float r = 900.0f;
            if (with_fall && t >= 60u) r -= (t < 70u ? 3.0f * (float)(t - 60u) : 30.0f);
            if (t >= 80u) r += 0.5f * (float)(t - 80u);
            (void)tcn_edge(&f.s, true); /* the heater is on all along (no edge after the first tick) */
            (void)tcn_tick(&f.s, r, t != 75u, 0, 0, 1.0f, 0.0f);
        }
        if (with_fall) TEST_CHECK(tcn_rise_recent(&f.s) == 0.0f, "an unexplained fall is remembered across a dropout: the climb after it is not learned for 10 min");
        else TEST_CHECK(tcn_rise_recent(&f.s) > 0.4f, "the same climb without the fall is learned (the check above is not vacuous)");
    }
    /* L3: the end of the after-window: an own edge ends the previous edge's after-window right there when it had TCN_MIN_AFTER_S (8 s), and not when it had less */
    for (unsigned half = 7u; half <= 10u; half += 1u) {
        unsigned own[200];
        const unsigned n = 120u;
        for (unsigned k = 0; k < n; k++) own[k] = 100u + half * k;
        scr_t sc = {own, NULL, n, 0u, 8.0f, 0.0f, 0.0f, 0.0f, NULL, NULL, NULL};
        fz_init(&f); scr_run(&f, &sc, 100u + half * n);
        if (half == 7u) TEST_CHECK(f.s.n_pos == 0u && f.s.n_neg == 0u && !f.s.latched, "an on and off time of 7 s is not evaluated at all (the after-window of 7 s is shorter than TCN_MIN_AFTER_S)");
        else TEST_CHECK(f.s.n_pos + f.s.n_neg > 0u, half == 8u ? "an on and off time of exactly 8 s is evaluated: the after-window ends at the next edge" : "an on and off time of 10 s is evaluated");
        printf("  on/off %u s: %u own events\n", half, (unsigned)(f.s.n_pos + f.s.n_neg));
    }
}

void run_test_tc_noise_detect(void);
void run_test_tc_noise_detect(void)
{
    printf("-- TCNOISE: the detector around the zone's own heater edges (raw two-level offset), advice only --\n");
    test_phase_duty_table();
    test_healthy_and_limits();
    test_random_spikes();
    test_invalid_and_state();
    test_rule_parts();
    test_learned_rise();
    test_door_cases();
    test_real_1s();
    test_final_fixes();
}
