// SAGCT: the mains sag judged from the zones' own on-current (profile_executor_sagct.h). Pure rule here; the firings are in sim_realexec.c (docs/sim/SAGCT_STUDY.md).
#include "test_common.h"
#include "../drivers/control/profile_executor_sagct.h"

#include <math.h>

typedef struct { sagct_t s; unsigned rng; float base[3]; int edges; } sg_rig_t;
static float sg_noise(sg_rig_t *r) { r->rng = r->rng * 1664525u + 1013904223u; return ((float)(r->rng >> 8) / 16777216.0f - 0.5f) * 0.02f; } /* +-1 percent */
/* one second for the three zones: share[i] of the base current, relay on for all, ok[i] = the sensor works */
static void sg_sec(sg_rig_t *r, const float *share, const bool *ok)
{
    for (int i = 0; i < 3; i++) sagct_note(&r->s.z[i], true, ok[i], r->base[i] * share[i] * (1.0f + sg_noise(r)), 1.0f);
    sagct_tick(&r->s, 1.0f);
    r->edges += r->s.edge ? 1 : 0;
}
static int sg_run(sg_rig_t *r, int secs, float a, float b, float c, const bool *ok) /* returns the seconds the hold was on */
{
    const float sh[3] = {a, b, c};
    int held = 0;
    for (int t = 0; t < secs; t++) { sg_sec(r, sh, ok); held += r->s.hold ? 1 : 0; }
    return held;
}
static void sg_init(sg_rig_t *r) { sagct_reset(&r->s); r->edges = 0; r->rng = 7u; r->base[0] = 13.4f; r->base[1] = 14.3f; r->base[2] = 14.7f; }

static void test_sagct_rule(void)
{
    static const bool ALL[3] = {true, true, true};
    sg_rig_t r;
    sg_init(&r);
    TEST_CHECK(sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL) == 0 && r.s.z[0].ref > 13.0f, "an hour at steady mains: no hold, the reference is the zone's own current");
    int held = sg_run(&r, 600, 0.894f, 0.894f, 0.894f, ALL);
    TEST_CHECK(held > 480 && held < 600, "10 percent less current on every zone: the hold starts within a minute");
    TEST_CHECK(r.s.z[0].ref > 13.2f, "the reference stood still during the sag (it is not following it)");
    TEST_CHECK(sagct_fall_max_c(&r.s) > 12.0f && sagct_fall_max_c(&r.s) < 13.5f, "20 percent less heat for 10 minutes explains a fall of about 13 C, no more");
    held = sg_run(&r, 600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(r.s.hold && sagct_fall_max_c(&r.s) > 3.5f && sagct_fall_max_c(&r.s) < 5.0f, "10 minutes after the return only the heat that was lost explains a fall: about 4 C (the elements are hot again)");
    r.s.owed = 5u; /* two zones had a trip put off */
    held += sg_run(&r, 600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(sagct_fall_max_c(&r.s) < 5.0f, "the wait is over: the return is not forgotten");
    TEST_CHECK(held >= (int)SAGCT_ALLOW_S - 60 && held <= (int)SAGCT_ALLOW_S + 150, "after the return the guards stay out for the allowance and no longer");
    TEST_CHECK(r.s.used_s > 1000.0f, "the wait was counted against the budget");
    TEST_CHECK(r.s.low > 0.88f && r.s.low < 0.90f, "the lowest share of the wait is remembered after the return");
    TEST_CHECK(r.edges == 1, "the end of the wait is announced once (the guards start a fresh window)");
    sg_run(&r, 600, 0.894f, 0.894f, 0.894f, ALL); /* second sag: the budget runs out */
    TEST_CHECK(r.s.low > 0.88f && r.s.low < 0.90f && r.s.owed == 0u, "the second sag is a new wait: no trip of the first one is owed any more");
    held = sg_run(&r, 3600, 0.894f, 0.894f, 0.894f, ALL);
    TEST_CHECK(r.s.used_s <= SAGCT_BUDGET_S + 2.0f && held < 500, "a sag that stays: the whole wait of a firing is bounded");
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    sg_run(&r, 200, 0.75f, 0.75f, 0.75f, ALL); sg_run(&r, 150, 0.9f, 0.9f, 0.9f, ALL);
    TEST_CHECK(r.s.hold && r.s.low < 0.77f, "a sag that gets smaller: the wait remembers its lowest share");
    sg_run(&r, 900, 1.0f, 1.0f, 1.0f, ALL);
    sg_run(&r, 200, 0.9f, 0.9f, 0.9f, ALL);
    TEST_CHECK(r.s.hold && r.s.low > 0.88f && r.s.low < 0.92f && r.s.sag_s <= 200.0f, "a second, smaller sag explains only its own share and its own time, not those of the first");
}

static void test_sagct_not_a_sag(void)
{
    static const bool ALL[3] = {true, true, true};
    static const bool BAD1[3] = {true, false, true};
    sg_rig_t r;
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(sg_run(&r, 1800, 1.0f, 0.7f, 1.0f, ALL) == 0, "one zone of three drops (a half-dead element): no hold");
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(sg_run(&r, 1200, 0.9f, 0.7f, 0.9f, ALL) == 0, "the zones drop by different shares: no hold");
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(sg_run(&r, 1200, 0.5f, 0.5f, 0.5f, ALL) == 0, "every zone under 60 percent of its reference (dead elements, a lost mains leg): no hold");
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(sg_run(&r, 1200, 0.97f, 0.97f, 0.97f, ALL) == 0, "3 percent is under the step: no hold");
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    sg_run(&r, 300, 0.894f, 0.894f, 0.894f, ALL);
    TEST_CHECK(r.s.hold, "(sag running)");
    sg_run(&r, 40, 0.894f, 0.0f, 0.894f, ALL); /* one element dies in the sag: its current is gone, not a share */
    TEST_CHECK(!r.s.hold && r.edges == 0, "the current of one zone is gone during the sag: the wait ends at once, with no fresh window for the guards");
    r.s.owed = 5u; /* two zones had a trip put off before that */
    sg_run(&r, 5, 0.894f, 0.894f, 0.894f, ALL); /* the current is back, the sag goes on */
    TEST_CHECK(r.s.hold && r.s.owed == 0u && r.s.sag_s <= 5.0f, "the current was gone for 40 s within the sag: a new wait, nothing is owed from the one that was broken off");
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    TEST_CHECK(sg_run(&r, 1200, 0.894f, 0.894f, 0.894f, BAD1) == 0, "a zone whose sensor stopped answering: no hold");
    sg_init(&r);
    TEST_CHECK(sg_run(&r, 300, 0.9f, 0.9f, 0.9f, ALL) == 0, "no reference earlier in this firing: no hold");
}

static void test_sagct_zone_not_looked_at(void) /* a zone that faulted while the others go on is not noted any more */
{
    static const bool ALL[3] = {true, true, true};
    sg_rig_t r;
    sg_init(&r); sg_run(&r, 3600, 1.0f, 1.0f, 1.0f, ALL);
    int held = 0;
    for (int t = 0; t < 600; t++) {
        for (int i = 0; i < 2; i++) sagct_note(&r.s.z[i], true, true, r.base[i] * 0.9f, 1.0f);
        sagct_tick(&r.s, 1.0f); held += r.s.hold ? 1 : 0;
    }
    TEST_CHECK(held > 350 && held < 500, "its last look counts for SAGCT_LOOK_S, then the other zones decide");
}

static void test_sagct_follows_ageing(void)
{
    static const bool ALL[3] = {true, true, true};
    sg_rig_t r;
    sg_init(&r);
    int held = 0;
    for (int m = 0; m < 6 * 60; m++) { const float k = 1.0f - 0.0004f * (float)m; held += sg_run(&r, 60, k, k, k, ALL); } /* 14 percent in 6 hours, 0.04 percent a minute */
    TEST_CHECK(held == 0, "the elements' current falls slowly for hours (ageing, resistance with the heat): no hold");
    sg_init(&r);
    for (int m = 0; m < 60; m++) { const float k = 1.0f - 0.0008f * (float)m; held += sg_run(&r, 60, k, k, k, ALL); }
    TEST_CHECK(held == 0, "the first hour of heat-up (5 percent): no hold");
    sg_init(&r);
    TEST_CHECK(sg_run(&r, 7200, 1.0f, 1.0f, 1.0f, ALL) == 0, "steady mains with 1 percent noise: no hold");
}

static void test_sagct_one_zone(void)
{
    static const bool ALL[3] = {true, true, true};
    sg_rig_t r;
    sg_init(&r); r.s.z[1].ref = 0.0f;
    sagct_reset(&r.s); r.base[1] = r.base[2] = 0.0f; /* two zones without a sensor: their notes see no current and have no reference */
    for (int i = 0; i < 3600; i++) { sagct_note(&r.s.z[0], true, true, 13.4f, 1.0f); sagct_tick(&r.s, 1.0f); }
    int held = 0;
    for (int i = 0; i < 600; i++) { sagct_note(&r.s.z[0], true, true, 13.4f * 0.9f, 1.0f); sagct_tick(&r.s, 1.0f); held += r.s.hold ? 1 : 0; }
    TEST_CHECK(held > 480, "a kiln of one zone with a sensor: the sag is the zone's own drop");
    (void)ALL;
}

void run_test_sagct(void)
{
    test_sagct_rule();
    test_sagct_not_a_sag();
    test_sagct_zone_not_looked_at();
    test_sagct_follows_ageing();
    test_sagct_one_zone();
}
