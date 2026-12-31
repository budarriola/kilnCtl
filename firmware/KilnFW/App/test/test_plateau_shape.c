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

/* C10G4: a full history whose four 10 minute climbs are exactly c[0..3] (index 3 = the last); heating proven. */
static plateau_hist_t hist_climbs(float c0, float c1, float c2, float c3)
{
    plateau_hist_t h;
    plateau_hist_reset(&h);
    h.n = PLATEAU_BUCKETS;
    h.mean_c[0] = 1000.0f;
    h.mean_c[2] = h.mean_c[0] + c0;
    h.mean_c[4] = h.mean_c[2] + c1;
    h.mean_c[6] = h.mean_c[4] + c2;
    h.mean_c[8] = h.mean_c[6] + c3;
    for (unsigned i = 1; i < PLATEAU_BUCKETS; i += 2u) h.mean_c[i] = 0.5f * (h.mean_c[i - 1u] + h.mean_c[i + 1u]);
    h.best_climb_c = 30.0f;
    return h;
}

static void test_shape_stalled_kiln(void)
{
    TEST_SECTION("G4SAG: a kiln stalled as a whole (the stored-gains cone 6 plateau, seed 2)");
    float pc[4] = {-0.3f, -0.3f, -1.21f, -1.02f};
    plateau_hist_t h = hist_climbs(4.4f, -0.5f, -0.96f, -0.92f); /* a 4.4 C climb 30 minutes ago, then flat and a slow sag at the rail */
    TEST_CHECK(!plateau_shape_ok(&h, 1099.7f) && !plateau_shape_ok_peers(&h, 1099.7f, NULL), "the abrupt stop from a 4.4 C climb with no peers: refused as before");
    TEST_CHECK(plateau_shape_ok_peers(&h, 1099.7f, pc), "peers sagging as much: accepted (the kiln has stalled, the old climb is the kiln's)");
    pc[2] = -0.3f; pc[3] = -0.3f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "peers flat while this zone sags 0.6 to 0.7 C more: refused (zone worse than the peers by over 0.25)");
    pc[2] = -1.21f; pc[3] = 0.6f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "a peer that still climbs 0.6 C per 10 min: not a stalled kiln, refused");
    pc[2] = -2.3f; pc[3] = -2.3f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "peers falling 1.3 C more than this zone: refused (the zone is not sagging with them)");
    pc[2] = -1.21f; pc[3] = -1.02f;
    h = hist_climbs(4.4f, -0.5f, 0.3f, 0.2f);
    pc[2] = -1.5f; pc[3] = -1.5f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "a frozen-looking zone (flat) beside peers that sag 1.5: not a sag, better by more than 1.0, refused");
    h = hist_climbs(4.4f, 1.5f, -0.96f, -0.92f);
    pc[2] = -1.21f; pc[3] = -1.02f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "the zone climbed 1.5 C in the window before the sag (it stopped only 20 minutes ago): refused");
    h = hist_climbs(6.97f, 1.01f, -0.94f, -1.27f); pc[0] = 6.81f; pc[1] = -1.61f; pc[2] = -1.39f; pc[3] = -1.54f; /* ok3_3z stored gains cone 6 seed 3 on the INTBAND tree, zone 2, 1104.6 C */
    TEST_CHECK(plateau_shape_ok_peers(&h, 1104.6f, pc), "seed 3: a 1.01 C window 30 minutes before a shared sag: accepted (the kiln stalled)");
    h = hist_climbs(6.97f, 1.3f, -0.94f, -1.27f);
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1104.6f, pc), "the same with a 1.3 C window (still climbing 30 minutes ago): refused");
    h = hist_climbs(4.4f, -0.5f, 0.4f, 0.4f);
    pc[2] = 0.4f; pc[3] = 0.4f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "peers and zone flat at +0.4, no sag: refused (a stop the history shows, nothing the kiln shares)");
    h = hist_climbs(4.4f, -0.5f, -3.4f, -3.4f);
    pc[2] = -3.4f; pc[3] = -3.4f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "a shared fall steeper than 3 C per 10 min: refused (not a plateau)");
    h = hist_climbs(4.4f, -0.5f, -0.96f, -0.92f);
    pc[2] = -1.21f; pc[3] = NAN;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "a non-finite peer climb: refused");
    pc[2] = -1.21f; pc[3] = -1.02f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 599.0f, pc), "under 600 C: refused");
    h = hist_climbs(4.4f, -0.5f, -0.96f, -0.92f); h.best_climb_c = 5.0f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "heating never proven (best climb under 10 C): refused");
}

/* G4WORN: the whole kiln turns over at its power limit (a worn kiln with the stored gains, cone 6 / 10: the zone climbed 4 C per 10 minutes, was flat for the window before and now sags 3 to 4 C while every peer sags too). Numbers are the
 * executor's own history values at the trip, measured in sim_realexec (docs/sim/data/g4worn/). */
static void test_shape_worn_kiln(void)
{
    TEST_SECTION("G4WORN: the whole kiln turns over at its power limit (plateau_worn_kiln)");
    float pc[4] = {4.40f, 4.06f, -1.63f, -5.01f};  /* ok3_3z stored gains, cone 10, zone 2 tripped; the backed-off middle zone falls fastest */
    const float best = -4.11f;
    plateau_hist_t h = hist_climbs(4.25f, 3.92f, 0.96f, -3.62f);
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1141.8f, pc), "without the best-peer figure the old clauses refuse this kiln (fall -3.62 under the -3 floor, a 3.92 C window 20 minutes ago)");
    TEST_CHECK(plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, best), "every zone sags in the last window, the zone stopped climbing in the window before: accepted");
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, NAN), "no best-peer figure: refused as before");
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, 0.5f), "the best peer still climbs +0.5: not a kiln-wide turn, refused");
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, -0.1f), "the best peer is flat (-0.1, within noise): refused");
    TEST_CHECK(!plateau_shape_ok_floor(&h, 599.0f, pc, PLATEAU_DECAY_FLOOR_C, best), "under 600 C: refused");
    h = hist_climbs(4.25f, 3.92f, 0.96f, -5.4f);
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, best), "a fall steeper than 5 C per 10 minutes: refused (the LEADBACK memory floor; an element that died falls faster than a kiln at its limit)");
    pc[3] = -5.4f;
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, -5.0f), "the same fall with the peers falling as much (-5.4 against a mean of -5.4): still refused, only the -5 floor does it");
    pc[3] = -5.01f;
    h = hist_climbs(4.25f, 3.92f, 1.4f, -3.62f);
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, best), "the zone still climbed 1.4 C in the window before: refused (it turned over only just now)");
    h = hist_climbs(4.25f, 3.92f, 0.96f, -2.0f);
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, best), "the zone falls 3 C less than the peers' mean (-2.0 against -5.01) and 2.1 more than the best peer: refused (better than the best peer by over 1.0)");
    h = hist_climbs(4.25f, 3.92f, 0.96f, -3.62f); pc[3] = -3.0f;
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, best), "the zone falls 0.6 C more than the peers' mean: refused (a sliding thermocouple)");
    h = hist_climbs(4.25f, 3.92f, 0.96f, -0.1f); pc[3] = -5.01f;
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1141.8f, pc, PLATEAU_DECAY_FLOOR_C, best), "a flat zone (-0.1) beside peers that fall 4 C: not a sag (a frozen reading), refused");
}

/* G4WORN-STEEP: every zone falls together within what lost power explains (plateau_steep_kiln). Numbers: ok_3z stored gains 0.88 power cone 10 hold 10 (own -4.1 after +2.7, best peer -6.1), natural cooling 1.5 C per minute. */
static void test_shape_steep_kiln(void)
{
    TEST_SECTION("G4WORN-STEEP: all zones fall together within the model's explained fall (plateau_steep_kiln)");
    const float c[4] = {4.4f, 4.2f, 2.7f, -4.1f};
    TEST_CHECK(plateau_steep_kiln(c, -8.2f, -6.1f, 1.5f), "own fall 4.1 within 0.42 x 1.5 x 10 = 6.3, every peer sags: accepted");
    TEST_CHECK(!plateau_steep_kiln(c, -8.2f, 0.1f, 1.5f), "the best peer still holds (+0.1): guard 4 stands");
    TEST_CHECK(!plateau_steep_kiln(c, -8.2f, -0.1f, 1.5f), "the best peer is flat (-0.1, inside noise): guard 4 stands");
    TEST_CHECK(!plateau_steep_kiln(c, -8.2f, -6.1f, 0.9f), "own fall 4.1 over 0.42 x 0.9 x 10 = 3.8: guard 4 stands");
    TEST_CHECK(!plateau_steep_kiln(c, -8.2f, NAN, 1.5f), "no peers (one-zone kiln): not offered");
    TEST_CHECK(!plateau_steep_kiln(c, -8.2f, -6.1f, NAN), "no natural cooling figure: refused");
    TEST_CHECK(!plateau_steep_kiln(c, -8.2f, -6.1f, 0.0f), "natural cooling 0: refused");
    TEST_CHECK(!plateau_steep_kiln(c, -3.0f, -2.5f, 1.5f), "the zone falls 1.1 more than the peers' mean (-4.1 against -3.0): a sliding thermocouple falls alone, refused");
    TEST_CHECK(plateau_steep_kiln(c, -4.2f, -4.1f, 1.5f), "within 0.25 of the peers' mean: accepted");
    const float c2[4] = {4.4f, 4.2f, 3.5f, -4.1f};
    TEST_CHECK(!plateau_steep_kiln(c2, -8.2f, -6.1f, 1.5f), "the window before still climbed 3.5: it has not turned over, refused");
    const float c3[4] = {4.4f, 4.2f, 2.7f, -0.1f};
    TEST_CHECK(!plateau_steep_kiln(c3, -8.2f, -6.1f, 1.5f), "the zone itself is flat (-0.1): not a sag, refused");
    const float c4[4] = {4.4f, 4.2f, 2.7f, 1.0f};
    TEST_CHECK(!plateau_steep_kiln(c4, -8.2f, -6.1f, 1.5f), "the zone itself climbs: refused");
}

static void test_sag_above_noise_and_stuck(void)
{
    TEST_SECTION("G4SAG-R1 L3: the sag of the stalled clause must exceed the zone's noise; M3: a flat reading beside moving peers is stuck");
    float pc[4] = {-0.3f, -0.3f, -0.3f, -0.3f};
    plateau_hist_t h = hist_climbs(4.4f, -0.5f, -0.03f, -0.05f); /* a reading that sits still with noise: both climbs negative by chance, within the peers' band */
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "climbs of -0.03 and -0.05 beside peers sagging 0.3: refused (a flat reading is no sag)");
    h = hist_climbs(4.4f, -0.5f, -0.25f, -0.22f);
    TEST_CHECK(plateau_shape_ok_peers(&h, 1099.7f, pc), "a real small sag (-0.25, -0.22) that the peers share: accepted");
    h = hist_climbs(4.4f, -0.5f, -0.19f, -0.25f);
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1099.7f, pc), "one of the two climbs only -0.19 (under the 0.2 noise bar): refused");
    float pk[4] = {1.5f, -1.2f, -1.0f, -0.9f};
    h = hist_climbs(0.1f, -0.1f, 0.05f, -0.2f);
    TEST_CHECK(plateau_reading_stuck(&h, pk), "four climbs within 0.3 C while the peers moved 1.5 C: stuck");
    TEST_CHECK(!plateau_reading_stuck(&h, NULL), "no peers: never stuck by this test (a kiln at its limit is flat too)");
    pk[0] = 0.2f; pk[1] = -0.3f; pk[2] = 0.1f; pk[3] = -0.2f;
    TEST_CHECK(!plateau_reading_stuck(&h, pk), "the peers are flat as well: not stuck (the whole kiln sits at its limit)");
    pk[0] = 1.5f;
    h = hist_climbs(0.1f, -0.1f, 0.05f, -0.4f);
    TEST_CHECK(!plateau_reading_stuck(&h, pk), "one climb of -0.4: the reading moves, not stuck");
    h = hist_climbs(0.1f, -0.1f, 0.05f, -0.2f); pk[3] = NAN;
    TEST_CHECK(!plateau_reading_stuck(&h, pk), "a non-finite peer climb: not judged stuck");
    h = hist_climbs(0.1f, -0.1f, 0.05f, -0.2f); h.n = 5; pk[3] = -0.9f;
    TEST_CHECK(!plateau_reading_stuck(&h, pk), "history not full: not judged");
}

static void test_goes_on(void)
{
    TEST_SECTION("PLATEAU-KNIFE: a kiln that still climbs enough to reach the peak goes on (plateau_goes_on)");
    const float need = PLATEAU_GOON_NEED_MAX_S;
    plateau_hist_t h = hist_climbs(6.0f, 3.0f, 2.4f, 2.0f); /* own2_1z cone 6 near 1103 C: 0.2 to 0.25 C/min and falling slowly */
    TEST_CHECK(plateau_goes_on(&h, 1103.0f, 1222.0f, need), "119 C to go at 2.0 C per 10 min (9.9 h, under the 12 h limit): goes on");
    TEST_CHECK(!plateau_goes_on(&h, 1103.0f, 1222.0f, 5.0f * 3600.0f), "the same with a 5 h limit: does not");
    h = hist_climbs(6.0f, 3.0f, 2.4f, 0.0f);
    TEST_CHECK(!plateau_goes_on(&h, 1103.0f, 1222.0f, need), "the last climb is 0: the kiln has stopped, does not go on");
    h = hist_climbs(6.0f, 3.0f, 0.0f, 2.0f);
    TEST_CHECK(!plateau_goes_on(&h, 1103.0f, 1222.0f, need), "the second-last climb is 0 (a reading that only just moved): does not go on");
    h = hist_climbs(6.0f, 3.0f, 2.4f, -0.3f);
    TEST_CHECK(!plateau_goes_on(&h, 1103.0f, 1222.0f, need), "the last climb is negative: does not go on");
    h = hist_climbs(6.0f, 3.0f, 2.4f, 2.0f);
    TEST_CHECK(!plateau_goes_on(&h, 1222.0f, 1222.0f, need), "at the peak: nothing left to climb to, does not go on");
    TEST_CHECK(!plateau_goes_on(&h, 1300.0f, 1222.0f, need), "above the peak: does not go on");
    TEST_CHECK(!plateau_goes_on(&h, NAN, 1222.0f, need) && !plateau_goes_on(&h, 1103.0f, NAN, need) && !plateau_goes_on(NULL, 1103.0f, 1222.0f, need), "NaN figures and a missing history: does not go on");
    h = hist_climbs(6.0f, 0.2f, 0.1f, 0.05f);
    TEST_CHECK(!plateau_goes_on(&h, 1103.0f, 1222.0f, need), "0.05 C per 10 min with 119 C to go (about 400 h): does not go on");
    h.n = PLATEAU_BUCKETS - 1u;
    plateau_hist_t g = hist_climbs(6.0f, 3.0f, 2.4f, 2.0f); g.n = PLATEAU_BUCKETS - 1u;
    TEST_CHECK(!plateau_goes_on(&g, 1103.0f, 1222.0f, need), "an unfull history: does not go on");
}

static void test_shape_peers(void)
{
    TEST_SECTION("C10G4 plateau shape against the peers");
    float pc[4];
    plateau_hist_t h = hist_climbs(1.8f, 0.6f, -1.2f, -1.2f); /* the sagging top zone of the study: the fall clause refuses it */
    TEST_CHECK(!plateau_shape_ok(&h, 1140.0f) && !plateau_shape_ok_peers(&h, 1140.0f, NULL), "a sag of -1.2 C per 10 min with no peers: refused, exactly today's test");
    pc[0] = 1.6f; pc[1] = 0.4f; pc[2] = -1.3f; pc[3] = -1.2f;
    TEST_CHECK(plateau_shape_ok_peers(&h, 1140.0f, pc), "the peers sag with it: accepted (the kiln, not the thermocouple)");
    pc[0] = pc[1] = pc[2] = pc[3] = 0.0f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "its own sag against flat peers: refused");
    pc[0] = pc[1] = pc[2] = pc[3] = 1.0f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "its sag against climbing peers: refused");
    pc[0] = 1.6f; pc[1] = 0.4f; pc[2] = -1.3f; pc[3] = NAN;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "a non-finite peer climb: refused");
    /* abrupt stop */
    h = hist_climbs(2.4f, 0.4f, 0.4f, 0.4f); /* 2.4 then 0.4: under a quarter of the first, an abrupt stop without a fall (2.4 is under the 2.5 own-climb limit) */
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, NULL), "an abrupt stop with no peers: refused");
    pc[0] = 0.9f; pc[1] = 0.4f; pc[2] = 0.4f; pc[3] = 0.4f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "an abrupt stop while the peers keep climbing (they fell 0.5 of the 2.0): refused");
    pc[0] = 2.4f;
    TEST_CHECK(plateau_shape_ok_peers(&h, 1140.0f, pc), "the same stop with the peers falling as much: accepted");
    pc[0] = 1.41f; /* the zone fell 2.0, half is 1.0: the peers fell 1.01 */
    TEST_CHECK(plateau_shape_ok_peers(&h, 1140.0f, pc), "the peers fell just over half as much (1.01 of 2.0): accepted");
    pc[0] = 1.39f; /* fell 0.99 */
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "the peers fell just under half as much (0.99 of 2.0): refused");
    /* today's accepts never change */
    h = hist_of(g_smooth_decay);
    pc[0] = pc[1] = pc[2] = pc[3] = 5.0f;
    TEST_CHECK(plateau_shape_ok_peers(&h, 1020.0f, pc), "a plateau today's test accepts is accepted whatever the peers do");
    /* the clauses the peers never relax */
    h = hist_climbs(1.8f, 0.6f, -1.2f, -1.2f);
    pc[0] = 1.6f; pc[1] = 0.4f; pc[2] = -1.3f; pc[3] = -1.2f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 599.0f, pc), "under 600 C: refused whatever the peers do");
    h.best_climb_c = 5.0f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "heating never proven: refused whatever the peers do");
    h = hist_climbs(1.8f, 0.6f, -1.2f, -1.2f);
    h.n = PLATEAU_BUCKETS - 1u;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "an incomplete own history: refused");
    h = hist_climbs(11.0f, 11.0f, 11.0f, 11.0f);
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "still climbing fast: refused");
    /* the two limits at their edges (0.01 C inside and outside) */
    h = hist_climbs(0.0f, 0.0f, -1.2f, -1.2f);
    pc[0] = pc[1] = 0.0f; /* 0.25 worse is the limit: the zone falls 1.2: peers at -0.96 leave it 0.24 worse (inside), at -0.94 it is 0.26 worse (outside) */
    pc[2] = pc[3] = -0.96f;
    TEST_CHECK(plateau_shape_ok_peers(&h, 1140.0f, pc), "0.24 C per 10 min worse than the peers: accepted");
    pc[2] = pc[3] = -0.94f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "0.26 C per 10 min worse than the peers: refused");
    pc[2] = -0.96f; pc[3] = -0.94f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "one of the last two climbs 0.26 worse: refused");
    pc[2] = -0.94f; pc[3] = -0.96f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "the other one of the last two climbs 0.26 worse: refused");
    h = hist_climbs(0.0f, 0.0f, -2.99f, -2.99f);
    pc[2] = pc[3] = -2.99f;
    TEST_CHECK(plateau_shape_ok_peers(&h, 1140.0f, pc), "a shared fall of 2.99 C per 10 min: accepted");
    h = hist_climbs(0.0f, 0.0f, -3.01f, -3.01f);
    pc[2] = pc[3] = -3.01f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "a shared fall of 3.01 C per 10 min: refused (the floor)");
    h = hist_climbs(0.0f, 0.0f, -2.99f, -3.01f);
    pc[2] = pc[3] = -3.01f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "the last climb under the floor: refused");
    /* M1: the peer rule is offered only when none of the zone's own four climbs exceeds 2.5 C per 10 min (the kiln was already near its ceiling) */
    pc[0] = 2.4f; pc[1] = 1.4f; pc[2] = -1.3f; pc[3] = -1.2f;
    h = hist_climbs(2.49f, 1.5f, -1.2f, -1.2f);
    TEST_CHECK(plateau_shape_ok_peers(&h, 1140.0f, pc), "own climbs all under 2.5 (2.49): the shared sag is accepted");
    h = hist_climbs(2.51f, 1.5f, -1.2f, -1.2f);
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "the oldest own climb 2.51: refused (a sudden loss on a climbing kiln)");
    h = hist_climbs(2.49f, 2.51f, -1.2f, -1.2f);
    pc[1] = 2.4f;
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1140.0f, pc), "the second own climb 2.51: refused");
    pc[1] = 1.4f; pc[2] = -1.3f;
    /* the climbs helper */
    float out[4];
    h = hist_climbs(1.0f, 2.0f, 3.0f, 4.0f);
    TEST_CHECK(plateau_climbs(&h, out) && fabsf(out[0] - 1.0f) < 1e-3f && fabsf(out[1] - 2.0f) < 1e-3f && fabsf(out[2] - 3.0f) < 1e-3f && fabsf(out[3] - 4.0f) < 1e-3f, "plateau_climbs reads the four climbs");
    h.n = 4;
    TEST_CHECK(!plateau_climbs(&h, out) && !plateau_climbs(NULL, out), "a history that is not full gives no climbs");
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

static void test_shape_onezone_floor(void)
{
    TEST_SECTION("ONEZONE-G1 plateau shape: the abrupt-stop clause on a one-zone kiln judges only climbs above PLATEAU_ONEZONE_DECAY_FLOOR_C");
    const float f = PLATEAU_ONEZONE_DECAY_FLOOR_C;
    plateau_hist_t h = hist_climbs(2.2f, 2.0f, 1.9f, 0.3f); /* a kiln at its power limit: 2 C per 10 min, then the climb stops (the rows of the study) */
    TEST_CHECK(!plateau_shape_ok_peers(&h, 1187.0f, NULL), "with peers' floor (1.0): an abrupt stop after 1.9 C refused (as before)");
    TEST_CHECK(plateau_shape_ok_floor(&h, 1187.0f, NULL, f, NAN), "one-zone floor: the same stop accepted");
    h = hist_climbs(6.7f, 6.3f, 4.8f, -0.8f);
    TEST_CHECK(plateau_shape_ok_floor(&h, 1031.0f, NULL, f, NAN), "a stop after 4.8 C per 10 min (the largest seen on a healthy weak kiln, 6.7 earlier): accepted");
    h = hist_climbs(9.0f, 9.0f, f + 0.1f, 0.0f);
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1031.0f, NULL, f, NAN), "a stop from a climb just above the floor: refused (a stuck thermocouple on a ramp)");
    h = hist_climbs(9.0f, 9.0f, f - 0.1f, 0.0f);
    TEST_CHECK(plateau_shape_ok_floor(&h, 1031.0f, NULL, f, NAN), "a stop from a climb just under the floor: accepted");
    h = hist_climbs(2.2f, 2.0f, 1.9f, -1.2f);
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1187.0f, NULL, f, NAN), "a FALL (-1.2 C per 10 min) is refused whatever the floor");
    h = hist_climbs(2.2f, 2.0f, 1.9f, 0.3f);
    TEST_CHECK(!plateau_shape_ok_floor(&h, 599.0f, NULL, f, NAN) && !plateau_shape_ok_floor(&h, NAN, NULL, f, NAN), "under 600 C and a NaN reading are refused whatever the floor");
    h.best_climb_c = 5.0f;
    TEST_CHECK(!plateau_shape_ok_floor(&h, 1187.0f, NULL, f, NAN), "heating never proven is refused whatever the floor");
    plateau_hist_t z;
    plateau_hist_reset(&z);
    TEST_CHECK(!plateau_shape_ok_floor(&z, 1187.0f, NULL, f, NAN), "an empty history is refused");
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
    /* the duty-cycled kiln (60 s window, 10 s on) runs the executor's own age counter: test_g4climb_duty_cycle_age in test_profile_executor_prestart.c */
    TEST_CHECK(!plateau_current_ok(true, true, 8.0f), "an element that died 8 relay-on seconds before the trip fails it (the 6 s rule let this pass)");
}

void run_test_plateau_shape(void)
{
    test_shape();
    test_shape_peers();
    test_shape_stalled_kiln();
    test_shape_worn_kiln();
    test_shape_steep_kiln();
    test_sag_above_noise_and_stuck();
    test_goes_on();
    test_hist_edges();
    test_shape_onezone_floor();
    test_current_rule();
}
