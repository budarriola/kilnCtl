// G4CLIMB: the plateau shape test and the current rule (profile_executor_plateau.h). Pure, header-only. The executor integration (finish_short_plateau_end) is in
// test_profile_executor_prestart.c (test_g4climb_executor), the sim rows in sim_realexec.c.
#include "test_common.h"
#include "../drivers/control/profile_executor_plateau.h"

#include <math.h>

#define SHAPE_RUN_S 7200.0f /* two hours: the 45 minute history is the last of it */

/* Reading generators, t in seconds from the start of the run. Every one heats at 6 C/min for the first hour (so heating is proven) unless its name says otherwise. */
static float g_smooth_decay(float t) { return t < 3600.0f ? 650.0f + 0.1f * t : 1010.0f + 12.0f * (1.0f - expf(-(t - 3600.0f) / 1500.0f)); }       /* a smooth decay into the plateau */
static float g_abrupt_stop(float t) { return t < 4800.0f ? 650.0f + 0.1f * t : 1130.0f; }                                                           /* the climb stops dead: a frozen reading */
static float g_still_climbing(float t) { return 650.0f + 0.1f * t; }                                                                                 /* 6 C/min the whole time */
static float g_never_heated(float t) { (void)t; return 900.0f; }                                                                                     /* flat from the start */
static float g_below_600(float t) { return t < 3600.0f ? 300.0f + 0.08f * t : 588.0f; }                                                              /* heated 4.8 C/min, plateau at 588 C */
static float g_falling(float t) { return t < 3600.0f ? 650.0f + 0.1f * t : 1010.0f - 0.03f * (t - 3600.0f); }                                       /* heated, then falls 1.8 C/min */
static float g_noisy_decay(float t) { return g_smooth_decay(t) + 0.3f * sinf(t * 1.7f) + 0.2f * sinf(t * 0.31f); }                                  /* the same plateau under sensor noise of about 0.5 C */

static plateau_hist_t hist_of(float (*f)(float))
{
    plateau_hist_t h;
    plateau_hist_reset(&h);
    for (float t = 0.0f; t < SHAPE_RUN_S; t += 1.0f) plateau_hist_tick(&h, f(t), 1.0f);
    return h;
}

static void test_shape(void)
{
    TEST_SECTION("G4CLIMB plateau shape test");
    plateau_hist_t h = hist_of(g_smooth_decay);
    TEST_CHECK(h.n == PLATEAU_BUCKETS && h.best_climb_c >= PLATEAU_PROVEN_CLIMB_C, "the history is full and heating is proven");
    TEST_CHECK(plateau_shape_ok(&h, 1020.0f), "heated, then a smooth decay into the plateau: accepted");
    TEST_CHECK(!plateau_shape_ok(&h, 599.0f), "a reading under 600 C: rejected");
    TEST_CHECK(!plateau_shape_ok(&h, NAN), "a NaN reading: rejected");
    TEST_CHECK(!plateau_shape_ok(NULL, 1020.0f), "a missing history: rejected");
    h = hist_of(g_abrupt_stop);
    TEST_CHECK(!plateau_shape_ok(&h, 1130.0f), "a climb that stops abruptly (a frozen reading): rejected");
    h = hist_of(g_still_climbing);
    TEST_CHECK(h.best_climb_c >= PLATEAU_PROVEN_CLIMB_C && !plateau_shape_ok(&h, 1370.0f), "still climbing at 6 C/min: rejected");
    h = hist_of(g_never_heated);
    TEST_CHECK(h.best_climb_c < PLATEAU_PROVEN_CLIMB_C && !plateau_shape_ok(&h, 900.0f), "a reading that never climbed (heating never proven): rejected");
    h = hist_of(g_below_600);
    TEST_CHECK(!plateau_shape_ok(&h, 588.0f), "a kiln that sits under 600 C: rejected");
    h = hist_of(g_falling);
    TEST_CHECK(!plateau_shape_ok(&h, 960.0f), "a falling reading: rejected");
    h = hist_of(g_noisy_decay);
    TEST_CHECK(plateau_shape_ok(&h, 1020.0f), "the smooth plateau under 0.5 C of sensor noise: still accepted");
    plateau_hist_t part;
    plateau_hist_reset(&part);
    for (float t = 0.0f; t < 2400.0f; t += 1.0f) plateau_hist_tick(&part, g_smooth_decay(t), 1.0f);
    TEST_CHECK(part.n < PLATEAU_BUCKETS && !plateau_shape_ok(&part, 1000.0f), "under 45 minutes of history: rejected");
}

static void test_hist_edges(void)
{
    TEST_SECTION("G4CLIMB plateau history");
    plateau_hist_t h;
    plateau_hist_reset(&h);
    plateau_hist_tick(&h, NAN, 1.0f);
    plateau_hist_tick(&h, 800.0f, 0.0f);
    plateau_hist_tick(&h, 800.0f, -1.0f);
    TEST_CHECK(h.acc_s == 0.0f && h.n == 0, "a NaN reading or a non-positive step adds nothing");
    for (int i = 0; i < 300; i++) plateau_hist_tick(&h, 800.0f, 1.0f);
    TEST_CHECK(h.n == 1 && fabsf(h.mean_c[0] - 800.0f) < 1e-3f, "300 s close one bucket holding the mean");
    for (int i = 0; i < 300 * 12; i++) plateau_hist_tick(&h, 800.0f + (float)i * 0.01f, 1.0f);
    TEST_CHECK(h.n == PLATEAU_BUCKETS, "the ring never holds more than nine buckets");
    TEST_CHECK(h.best_climb_c > 0.0f, "the best climb is kept while the ring shifts");
    plateau_hist_reset(&h);
    TEST_CHECK(h.n == 0 && h.best_climb_c == 0.0f && h.acc_s == 0.0f, "reset clears the whole history");
}

static void test_current_rule(void)
{
    TEST_SECTION("G4CLIMB current rule");
    TEST_CHECK(plateau_current_ok(true, true, 0.0f), "current just read: ok");
    TEST_CHECK(plateau_current_ok(true, true, PLATEAU_ONCUR_MAX_AGE_S), "current at the age limit: ok (the lag of a new relay-on stretch)");
    TEST_CHECK(!plateau_current_ok(true, true, PLATEAU_ONCUR_MAX_AGE_S + 1.0f), "current older than the limit: a death before the trip is not excused");
    TEST_CHECK(!plateau_current_ok(true, false, 0.0f), "the sensor is not usable this tick: not ok");
    TEST_CHECK(!plateau_current_ok(false, true, 0.0f), "the sensor never showed current this run: not ok");
    TEST_CHECK(!plateau_current_ok(true, true, NAN), "a NaN age: not ok");
    /* a normal duty cycle: 60 s window, 10 s minimum on-time, the sampled current reads 0 in the off part. The executor's age counts relay-ON ticks only, so the off part never ages it;
     * what remains is the lag at the start of each stretch (current shows from the 3rd on-second here, one second worse than the 1 to 2 s the link gives). */
    float age = 0.0f;
    bool every_tick_ok = true;
    for (int window = 0; window < 5; window++) {
        for (int s = 0; s < 10; s++) {
            age = s >= 2 ? 0.0f : age + 1.0f;
            if (!plateau_current_ok(true, true, age)) every_tick_ok = false;
        }
    }
    TEST_CHECK(every_tick_ok, "a duty-cycled kiln (10 s on in 60 s, a 2 s lag at each start) never fails the current rule");
    TEST_CHECK(!plateau_current_ok(true, true, 8.0f), "an element that died 8 relay-on seconds before the trip fails it (the 6 s rule let this pass)");
}

void run_test_plateau_shape(void)
{
    test_shape();
    test_hist_edges();
    test_current_rule();
}
