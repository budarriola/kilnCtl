// STALLEND: the stall window (profile_executor_stall_end.h) and the executor end (finish_short_stall_end). Pure window rule here; the sim rows are in sim_realexec.c (docs/sim/STALLEND_STUDY.md).
#include "test_common.h"
#include "../drivers/control/profile_executor_stall_end.h"

#include <math.h>

#define SE_TICK_S 10.0f
#define SE_WINDOW_S (STALLEND_BUCKET_S * (float)STALLEND_BUCKETS)

/* the heat-work figures: constant heat work against a far goal = a rate of zero = "never": the 3 h rule decides alone */
static const double SE_F_NOW[3] = {1.0, 1.0, 1.0}, SE_F_GOAL[3] = {1000.0, 1000.0, 1000.0};
static bool se_tick(stallend_t *s, bool el, uint8_t seg, uint8_t dr, uint8_t va, const float *c, const float *d, float sp, float dt, uint8_t *z)
{
    const bool cl = stallend_closing(s, dt);
    return stallend_tick(s, el, seg, dr, va, c, d, sp, dt, cl ? SE_F_NOW : NULL, cl ? SE_F_GOAL : NULL, STALLEND_NEED_MAX_H * 3600.0f, z, NULL);
}

typedef struct {
    stallend_t st;
    float c[3], d[3];
    float sp;
    uint8_t seg, drive, valid;
    bool eligible;
} se_rig_t;

static void rig_init(se_rig_t *r)
{
    stallend_reset(&r->st);
    for (int i = 0; i < 3; i++) { r->c[i] = 900.0f; r->d[i] = 1.0f; }
    r->sp = 1000.0f; r->seg = 2; r->drive = 0x07u; r->valid = 0x07u; r->eligible = true;
}

/* runs `secs`; `climb_c_h` is added to every zone's reading per hour; returns true the moment the rule fires */
static bool rig_run(se_rig_t *r, float secs, float climb_c_h)
{
    uint8_t z = 0;
    for (float t = 0.0f; t < secs; t += SE_TICK_S) {
        for (int i = 0; i < 3; i++) r->c[i] += climb_c_h * SE_TICK_S / 3600.0f;
        if (se_tick(&r->st, r->eligible, r->seg, r->drive, r->valid, r->c, r->d, r->sp, SE_TICK_S, &z)) return true;
    }
    return false;
}

static void test_stall_end_rule(void)
{
    TEST_SECTION("STALLEND: the stall window");
    se_rig_t r;
    rig_init(&r);
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S - 700.0f, 0.0f), "not before the 3 h window is full");
    TEST_CHECK(rig_run(&r, 1500.0f, 0.0f), "a flat reading at full duty under the lock, setpoint 100 C above: fires once the window is full");
    /* the zone named is the lowest */
    rig_init(&r); r.c[1] = 850.0f;
    uint8_t z = 9; bool fired = false;
    for (float t = 0.0f; t < SE_WINDOW_S + 1200.0f && !fired; t += SE_TICK_S) fired = se_tick(&r.st, true, 2, 7, 7, r.c, r.d, r.sp, SE_TICK_S, &z);
    TEST_CHECK(fired && z == 1, "the lowest driving zone is named");
    /* climbing */
    rig_init(&r);
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S + 7200.0f, 1.0f), "a climb of 1 C/h (3 C in 3 h) never fires");
    rig_init(&r);
    TEST_CHECK(rig_run(&r, SE_WINDOW_S + 1200.0f, 0.5f), "a climb of 0.5 C/h (1.5 C in 3 h, under the limit) fires");
    rig_init(&r); r.c[2] = 900.0f;
    {   /* one zone climbing is enough to stay out: the others flat */
        bool f = false; uint8_t zz;
        for (float t = 0.0f; t < SE_WINDOW_S * 2.0f && !f; t += SE_TICK_S) { r.c[0] += 1.0f * SE_TICK_S / 3600.0f; f = se_tick(&r.st, true, 2, 7, 7, r.c, r.d, r.sp, SE_TICK_S, &zz); }
        TEST_CHECK(!f, "one driving zone climbing 3 C in 3 h keeps the firing going although the others are flat");
    }
    /* duty */
    rig_init(&r); r.d[1] = 0.85f;
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 2.0f, 0.0f), "a zone at 0.85 duty (not full): never fires");
    rig_init(&r); r.d[1] = 0.91f;
    TEST_CHECK(rig_run(&r, SE_WINDOW_S + 1200.0f, 0.0f), "a zone at 0.91 duty counts as full (gentle gains average 0.91 to 0.94 at the rail)");
    rig_init(&r); r.d[1] = 0.96f;
    TEST_CHECK(rig_run(&r, SE_WINDOW_S + 1200.0f, 0.0f), "a zone at 0.96 duty counts as full");
    /* setpoint gap */
    rig_init(&r); r.sp = 910.0f;
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 2.0f, 0.0f), "setpoint 10 C above the readings: never fires");
    rig_init(&r); r.sp = 920.0f;
    TEST_CHECK(rig_run(&r, SE_WINDOW_S + 1200.0f, 0.0f), "setpoint 20 C above the readings: fires");
}

static void test_stall_end_restarts(void)
{
    TEST_SECTION("STALLEND: the window restarts");
    se_rig_t r;
    uint8_t zz;
    const float half = SE_WINDOW_S * 0.9f;
    rig_init(&r);
    rig_run(&r, half, 0.0f); r.eligible = false; rig_run(&r, SE_TICK_S, 0.0f); r.eligible = true;
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 0.2f, 0.0f), "a pause or a tick without the lock restarts the window (not eligible once)");
    TEST_CHECK(rig_run(&r, SE_WINDOW_S, 0.0f), "and it fires after a full new window");
    rig_init(&r);
    rig_run(&r, half, 0.0f); r.seg = 3;
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 0.2f, 0.0f), "a segment change restarts the window");
    rig_init(&r);
    rig_run(&r, half, 0.0f); r.valid = 0x05u; /* zone 1 reading invalid */
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 2.0f, 0.0f), "a zone with an invalid reading: never fires while it is invalid");
    r.valid = 0x07u;
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 0.5f, 0.0f), "its reading becoming valid again restarts the window");
    rig_init(&r);
    rig_run(&r, half, 0.0f); r.valid = 0x05u; rig_run(&r, SE_TICK_S, 0.0f); r.valid = 0x07u;
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 0.2f, 0.0f), "a momentary drop of one reading restarts the window, no fault");
    rig_init(&r);
    rig_run(&r, half, 0.0f); r.drive = 0x03u; /* zone 2 starts riding through on a neighbour's duty */
    TEST_CHECK(!rig_run(&r, SE_WINDOW_S * 0.2f, 0.0f), "a change of the set of driving zones restarts the window");
    rig_init(&r); r.drive = 0x03u; r.valid = 0x03u; r.c[2] = NAN; r.d[2] = 0.0f; /* a lost thermocouple riding through: not driving, never evidence */
    TEST_CHECK(rig_run(&r, SE_WINDOW_S + 1200.0f, 0.0f), "a ride-through zone is left out of the rule; the driving zones decide");
    rig_init(&r);
    TEST_CHECK(!se_tick(&r.st, true, 2, 0u, 0u, r.c, r.d, r.sp, SE_TICK_S, &zz), "no driving zone: never fires");
    rig_init(&r); rig_run(&r, half, 0.0f); r.c[0] = NAN;
    TEST_CHECK(!se_tick(&r.st, true, 2, 7, 7, r.c, r.d, r.sp, SE_TICK_S, &zz) && r.st.n == 0, "a NaN reading with the valid bit set restarts the window");
}

static void test_stall_end_noise(void)
{
    TEST_SECTION("STALLEND: a disturbed thermocouple is judged by whole-bucket means");
    se_rig_t r;
    rig_init(&r);
    bool f = false; uint8_t zz;
    /* zone 0 jumps by +6 C for a few seconds every minute (a switching edge): the means barely move, the rule still fires */
    for (float t = 0.0f; t < SE_WINDOW_S + 1500.0f && !f; t += SE_TICK_S) {
        float c[3] = { r.c[0] + (((int)(t / SE_TICK_S)) % 6 == 0 ? 6.0f : 0.0f), r.c[1], r.c[2] };
        f = se_tick(&r.st, true, 2, 7, 7, c, r.d, r.sp, SE_TICK_S, &zz);
    }
    TEST_CHECK(f, "single spikes of +6 C do not hide a stall");
    rig_init(&r); f = false;
    for (float t = 0.0f; t < SE_WINDOW_S * 1.5f && !f; t += SE_TICK_S) {
        float c[3] = { r.c[0] + (t > SE_WINDOW_S - 600.0f ? 4.0f : 0.0f), r.c[1], r.c[2] }; /* a lasting +4 C step in the last 10 min of the first window: it is a rise of the mean */
        f = se_tick(&r.st, true, 2, 7, 7, c, r.d, r.sp, SE_TICK_S, &zz);
    }
    TEST_CHECK(!f, "a lasting step of +4 C counts as a rise of the mean: no end while the step is inside the window");
}

static void test_stall_end_eligible(void)
{
    TEST_SECTION("STALLEND: only a held ramp is eligible");
    TEST_CHECK(stallend_eligible(true, false, false, true, false), "running ramp with the lock held: eligible");
    TEST_CHECK(!stallend_eligible(false, false, false, true, false), "not running (paused, done): not eligible");
    TEST_CHECK(!stallend_eligible(true, true, false, true, false), "an autotune run: not eligible");
    TEST_CHECK(!stallend_eligible(true, false, true, true, false), "a hold (dwelling): not eligible");
    TEST_CHECK(!stallend_eligible(true, false, false, false, false), "the lock not held: not eligible");
    TEST_CHECK(!stallend_eligible(true, false, false, true, true), "a cooling segment: not eligible");
}

/* the heat-work condition: run a flat, full-duty ramp for `secs`; each zone's heat work grows by rate[z] per second from f0, goals g[z]; returns the time (s) it fired or -1 */
static double se_hw_run_r(const double *rate, double f0, const double *g, uint8_t drive, double secs, bool *reached)
{
    se_rig_t r;
    rig_init(&r);
    r.drive = drive; r.valid = drive;
    double t = 0.0;
    for (; t < secs; t += SE_TICK_S) {
        double fn_[3];
        for (int z = 0; z < 3; z++) fn_[z] = f0 + rate[z] * t;
        uint8_t zz;
        const bool cl = stallend_closing(&r.st, SE_TICK_S);
        if (stallend_tick(&r.st, true, 2, drive, drive, r.c, r.d, r.sp, SE_TICK_S, cl ? fn_ : NULL, cl ? g : NULL, STALLEND_NEED_MAX_H * 3600.0f, &zz, reached)) return t;
    }
    return -1.0;
}
static double se_hw_run(const double *rate, double f0, const double *g, uint8_t drive, double secs, double *unused)
{
    (void)unused;
    return se_hw_run_r(rate, f0, g, drive, secs, NULL);
}

static void test_stall_end_heat_work(void)
{
    TEST_SECTION("STALLEND: the heat-work condition (the firing must still need more than the limit)");
    const double L_S = (double)STALLEND_NEED_MAX_H * 3600.0;
    const double g3[3] = {100.0, 100.0, 100.0};
    const double z3[3] = {0.0, 0.0, 0.0};
    /* the need helper */
    TEST_CHECK(stallend_need_s(1.0, 1.0, 5.0) == INFINITY, "a zero rate is never, not done");
    TEST_CHECK(stallend_need_s(2.0, 1.0, 5.0) == INFINITY, "a falling heat work is never");
    TEST_CHECK(stallend_need_s(1.0, 6.0, 5.0) == 0.0, "already at the goal: nothing needed");
    TEST_CHECK(stallend_need_s(5.0, 5.0, 5.0) == 0.0 && stallend_need_s(6.0, 5.0, 5.0) == 0.0, "exactly at the goal, with a zero or falling rate: reached, nothing needed");
    TEST_CHECK(isnan(stallend_need_s(NAN, 1.0, 5.0)) && isnan(stallend_need_s(1.0, NAN, 5.0)) && isnan(stallend_need_s(1.0, 2.0, NAN)) && isnan(stallend_need_s(1.0, 2.0, 0.0)), "a missing figure or a goal of zero is unknown");
    TEST_CHECK(stallend_need_s(0.0, 1e-300, 1e300) == INFINITY && stallend_need_s(-1e308, 1e308, 1.7e308) >= 0.0, "overflow: an infinite quotient is never, no NaN");
    {   /* 100 h to go at the window's rate */
        const double rate = (100.0 - 1.0) / (90.0 * 3600.0);
        const double rt[3] = {rate, rate, rate};
        TEST_CHECK(se_hw_run(rt, 1.0, g3, 7, 12.0 * 3600.0, NULL) < 0.0, "90 h still to go (under the 100 h limit): a flat reading does not end the firing");
        const double rate1 = (100.0 - 1.0) / (110.0 * 3600.0);
        const double rt1[3] = {rate1, rate1, rate1};
        TEST_CHECK(se_hw_run(rt1, 1.0, g3, 7, 12.0 * 3600.0, NULL) > 0.0, "110 h still to go (just over the 100 h limit): ends when the 3 h window is full");
        const double rate2 = (100.0 - 1.0) / (400.0 * 3600.0);
        const double rt2[3] = {rate2, rate2, rate2};
        const double t = se_hw_run(rt2, 1.0, g3, 7, 12.0 * 3600.0, NULL);
        TEST_CHECK(t > 0.0 && t < 3.3 * 3600.0, "400 h still to go (over the limit): ends when the 3 h window is full");
    }
    TEST_CHECK(se_hw_run(z3, 1.0, g3, 7, 5.0 * 3600.0, NULL) > 0.0, "a heat work that does not grow ends it at 3 h");
    {
        const double fall[3] = {-1e-4, -1e-4, -1e-4};
        TEST_CHECK(se_hw_run(fall, 50.0, g3, 7, 5.0 * 3600.0, NULL) > 0.0, "a falling heat work ends it (never reaches the goal)");
        const double g_done[3] = {10.0, 10.0, 10.0};
        bool reached = false;
        const double t = se_hw_run_r(z3, 50.0, g_done, 7, 8.0 * 3600.0, &reached);
        TEST_CHECK(t > 0.0 && t < 3.3 * 3600.0 && reached, "heat work already past the goal (review H1): the ramp is held for ever and over-fires, so it ends at 3 h, reported as the cone reached");
        reached = true;
        (void)se_hw_run_r(z3, 1.0, g3, 7, 5.0 * 3600.0, &reached);
        TEST_CHECK(!reached, "an end far from the goal is not reported as the cone reached (the flag is cleared)");
        const double g_one[3] = {10.0, 100.0, 10.0}; /* only one zone at its goal, another still far: the slowest decides, rate zero = never: ends, but not as reached */
        reached = true;
        const double t2 = se_hw_run_r(z3, 50.0, g_one, 7, 5.0 * 3600.0, &reached);
        TEST_CHECK(t2 > 0.0 && !reached, "one zone at its goal and another far from it: the slowest zone decides, not reported as the cone reached");
        {   /* the slowest zone is at its goal and the other zones are on schedule: 0 h needed everywhere */
            const double g_all[3] = {10.0, 10.0, 10.0}, f_grow[3] = {1e-3, 1e-3, 1e-3};
            reached = false;
            const double t3 = se_hw_run_r(f_grow, 50.0, g_all, 7, 8.0 * 3600.0, &reached);
            TEST_CHECK(t3 > 0.0 && reached, "past the goal with the heat work still growing: reached");
        }
    }
    {   /* the slowest driving zone decides; a zone that is not driving does not count */
        const double r2[3] = {(99.0) / (4.0 * 3600.0), (99.0) / (4.0 * 3600.0), 0.0};
        TEST_CHECK(se_hw_run(r2, 1.0, g3, 7, 8.0 * 3600.0, NULL) > 0.0, "one slow zone out of three decides: ends");
        TEST_CHECK(se_hw_run(r2, 1.0, g3, 3, 3.8 * 3600.0, NULL) < 0.0, "the same slow zone not driving: it is ignored, the others are on schedule (1 h to go at 3 h, they reach the goal only at 4 h)");
    }
    {   /* a zone whose heat work is not counted: the longer flat window */
        double gn[3] = {100.0, NAN, 100.0};
        const double t = se_hw_run(z3, 1.0, gn, 7, 8.0 * 3600.0, NULL);
        TEST_CHECK(t > 5.5 * 3600.0 && t < 6.5 * 3600.0, "a zone without a heat-work goal: ends after 6 h flat, not 3 h");
        const double t0 = se_hw_run(z3, 1.0, NULL, 7, 8.0 * 3600.0, NULL);
        TEST_CHECK(t0 > 5.5 * 3600.0 && t0 < 6.5 * 3600.0, "no heat-work figures at all: 6 h flat");
    }
    {   /* a restart in the second half of the 6 h restarts the flat count */
        se_rig_t r; rig_init(&r);
        double fn_[3] = {1.0, NAN, 1.0}; const double gn[3] = {100.0, 100.0, 100.0};
        uint8_t zz; bool fired = false;
        for (double t = 0.0; t < 8.0 * 3600.0 && !fired; t += SE_TICK_S) {
            if (t == 4.0 * 3600.0) r.seg = 3; /* a segment change at 4 h */
            const bool cl = stallend_closing(&r.st, SE_TICK_S);
            fired = stallend_tick(&r.st, true, r.seg, 7, 7, r.c, r.d, r.sp, SE_TICK_S, cl ? fn_ : NULL, cl ? gn : NULL, STALLEND_NEED_MAX_H * 3600.0f, &zz, NULL);
        }
        TEST_CHECK(!fired, "no heat-work figure: a segment change at 4 h restarts the 6 h count (4 h after it, still running)");
    }
}

static void test_stall_end_offset_change(void)
{
    TEST_SECTION("STALLEND: a changed cone offset restarts the window");
    stallend_t s; stallend_reset(&s);
    const float c[3] = {900.0f, 900.0f, 900.0f}, d[3] = {1.0f, 1.0f, 1.0f};
    float off[3] = {6.0f, 6.0f, 6.0f};
    uint8_t zz = 0;
    bool end = false;
    for (int step = 0; step < 6 * 60; step++) { /* 6 buckets, 10 s ticks */
        if (stallend_closing(&s, SE_TICK_S)) stallend_note_offsets(&s, 7, off);
        end |= se_tick(&s, true, 2, 7, 7, c, d, 1000.0f, SE_TICK_S, &zz);
    }
    TEST_CHECK(!end && s.n == 6, "six buckets at one offset");
    off[1] = 6.0f;
    for (int step = 0; step < 60; step++) { if (stallend_closing(&s, SE_TICK_S)) stallend_note_offsets(&s, 7, off); se_tick(&s, true, 2, 7, 7, c, d, 1000.0f, SE_TICK_S, &zz); }
    TEST_CHECK(s.n == 7, "the same offset again: the window goes on");
    off[2] = 10.0f;
    for (int step = 0; step < 60; step++) { if (stallend_closing(&s, SE_TICK_S)) stallend_note_offsets(&s, 7, off); se_tick(&s, true, 2, 7, 7, c, d, 1000.0f, SE_TICK_S, &zz); }
    TEST_CHECK(s.n == 0, "a zone's offset changed 6 to 10: the window restarted (empty, not seven buckets)");
    off[0] = NAN;
    for (int step = 0; step < 60; step++) { if (stallend_closing(&s, SE_TICK_S)) stallend_note_offsets(&s, 7, off); se_tick(&s, true, 2, 7, 7, c, d, 1000.0f, SE_TICK_S, &zz); }
    TEST_CHECK(s.n == 0, "an offset that stops being finite restarted it again");
    off[0] = 6.0f;
    for (int step = 0; step < 60; step++) { if (stallend_closing(&s, SE_TICK_S)) stallend_note_offsets(&s, 7, off); se_tick(&s, true, 2, 7, 7, c, d, 1000.0f, SE_TICK_S, &zz); }
    TEST_CHECK(s.n == 0, "an offset that becomes finite restarted it again");
    for (int step = 0; step < 60; step++) { if (stallend_closing(&s, SE_TICK_S)) stallend_note_offsets(&s, 7, off); se_tick(&s, true, 2, 7, 7, c, d, 1000.0f, SE_TICK_S, &zz); }
    TEST_CHECK(s.n == 1, "and with the offsets steady it collects buckets again");
}

void run_test_stall_end(void)
{
    test_stall_end_rule();
    test_stall_end_restarts();
    test_stall_end_noise();
    test_stall_end_eligible();
    test_stall_end_heat_work();
    test_stall_end_offset_change();
}
