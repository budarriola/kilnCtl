// Host tests for persist/run_energy.c (cost-e1): run energy accounting in 15 minute buckets.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "../drivers/persist/run_energy.h"

#define NZ 3
static float s_duty[NZ];
static float s_plate[NZ];
static run_energy_snapshot_t s_snap;
static uint32_t s_scratch[RUN_ENERGY_BUCKETS]; /* L3: the snapshot's caller-provided scratch */
#define SNAP(p) run_energy_get_snapshot((p), s_scratch)

/* One simulated clock + counter, stepped like the telemetry task does. */
typedef struct {
    uint32_t now_ms;
    uint32_t utc;
    uint64_t key;
    bool active;
    bool pico_valid;
    double pico_wh;
    float pico_power_w;
    float total_w;
    bool trusted;
} sim_t;

static void sim_reset(sim_t *s)
{
    memset(s, 0, sizeof(*s));
    s->now_ms = 1000000u;
    s->pico_power_w = 0.0f;
    s->total_w = 10800.0f;
    s->trusted = true;
    for (int i = 0; i < NZ; i++) { s_duty[i] = 0.0f; s_plate[i] = 3600.0f; }
    run_energy_init();
}

static void sim_tick(sim_t *s, uint32_t dt_ms)
{
    s->now_ms += dt_ms;
    run_energy_in_t in;
    memset(&in, 0, sizeof(in));
    in.run_active = s->active;
    in.run_key = s->key;
    in.now_ms = s->now_ms;
    in.now_utc = s->utc ? s->utc + (s->now_ms / 1000u) * 0u : 0u;
    in.pico_valid = s->pico_valid;
    in.pico_wh = s->pico_wh;
    in.pico_power_w = s->pico_power_w;
    in.zone_count = NZ;
    in.measured_trusted = s->trusted;
    in.zone_on = s_duty;
    in.zone_nameplate_w = s_plate;
    in.nameplate_total_w = s->total_w;
    run_energy_tick(&in);
}

/* `sec` one-second ticks; in measured mode the counter advances by pwr_w per second. */
static void sim_run(sim_t *s, uint32_t sec, double pwr_w)
{
    for (uint32_t i = 0; i < sec; i++) {
        if (s->pico_valid) { s->pico_wh += pwr_w / 3600.0; }
        sim_tick(s, 1000u);
    }
}

static uint32_t bucket_sum(const run_energy_snapshot_t *p)
{
    uint32_t t = 0;
    for (unsigned i = 0; i < RUN_ENERGY_BUCKETS; i++) { t += p->buckets[i]; }
    return t;
}

static void start_run(sim_t *s, uint64_t key)
{
    s->key = key;
    s->active = true;
    sim_tick(s, 1000u); /* the first tick of a run */
}

static void test_measured_across_bucket_edge(void)
{
    TEST_SECTION("run_energy: measured accumulation equals the counter delta across a 15 minute bucket edge");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_wh = 5000.0; s.pico_power_w = 3600.0f;
    sim_tick(&s, 1000u); /* idle: baseline */
    start_run(&s, 1);
    sim_run(&s, 899, 7200.0); /* 2 Wh per second */
    sim_run(&s, 2, 7200.0);   /* crosses 900 s */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.valid && s_snap.active, "snapshot valid and active");
    TEST_CHECK(s_snap.elapsed_s == 901, "elapsed 901 s");
    TEST_CHECK(s_snap.total_wh == 1802, "total = counter delta (901 s x 2 Wh)");
    TEST_CHECK(s_snap.buckets[0] == 1800 && s_snap.buckets[1] == 2, "bucket 0 holds 900 s (1800 Wh), bucket 1 the next second (2 Wh)");
    TEST_CHECK(s_snap.measured_s == 901 && s_snap.estimated_s == 0, "all seconds measured");
    TEST_CHECK(s_snap.flags == 0, "no flags");
}

static void test_fallback_known_answer(void)
{
    TEST_SECTION("run_energy: fallback 3 zones x 3600 W at duty 0.5 for 1 h = 5400 Wh, 1350 per bucket");
    sim_t s; sim_reset(&s);
    s.pico_valid = false; s.pico_power_w = NAN;
    for (int i = 0; i < NZ; i++) s_duty[i] = 0.5f;
    sim_tick(&s, 1000u);
    start_run(&s, 7);
    sim_run(&s, 3600, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 5400, "total 5400 Wh");
    TEST_CHECK(s_snap.buckets[0] == 1350 && s_snap.buckets[1] == 1350 && s_snap.buckets[2] == 1350 && s_snap.buckets[3] == 1350, "1350 Wh in each of the first four buckets");
    TEST_CHECK(s_snap.buckets[4] == 0, "nothing after the hour");
    TEST_CHECK(s_snap.estimated_s == 3600 && s_snap.measured_s == 0, "all seconds estimated");
    TEST_CHECK(s_snap.elapsed_s == 3600, "elapsed 3600 s");
}

static void test_fallback_uses_duty(void)
{
    TEST_SECTION("run_energy: fallback follows each zone's duty and nameplate");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_duty[1] = 0.0f; s_duty[2] = 0.25f;
    s_plate[0] = 1000.0f; s_plate[1] = 5000.0f; s_plate[2] = 2000.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 3);
    sim_run(&s, 3600, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 1500, "1000 W x 1.0 + 2000 W x 0.25 = 1500 Wh over 1 h; the idle zone adds nothing");
}

static void test_nameplate_missing_flag(void)
{
    TEST_SECTION("run_energy: a zone with duty and no nameplate counts 0 and sets the flag");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_plate[0] = 0.0f; s_duty[1] = 1.0f; s_plate[1] = 1000.0f; s_duty[2] = 0.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 3);
    sim_run(&s, 3600, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 1000, "only the zone with a nameplate counts");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_NAMEPLATE_MISSING) != 0, "nameplate-missing flag set");
}

/* The feed's own chain (share, counted relays, on fractions, tick) for two heaters and a running vent without a power of its own. */
static void test_vent_without_power(void)
{
    TEST_SECTION("run_energy: a running vent without a power of its own adds nothing and does not end the estimate");
    const bool onoff[NZ] = { false, false, true };
    const uint8_t mask[NZ] = { 0x01u, 0x02u, 0x04u };
    const bool none[NZ] = { false, false, false };
    uint8_t counted[NZ];
    for (int pass = 0; pass < 2; pass++) {
        const float vent_w = pass ? 300.0f : 0.0f;
        sim_t s; sim_reset(&s);
        s.pico_power_w = NAN;
        for (int z = 0; z < NZ; z++) {
            s_plate[z] = run_energy_zone_nameplate_w(onoff[z] ? vent_w : 0.0f, true, 9000.0f, 2, onoff[z]);
            counted[z] = run_energy_zone_relays(mask[z], s_plate[z], onoff[z]);
        }
        run_energy_zone_on_fractions(NZ, counted, 0x07u, true, none, s_duty);
        s.total_w = run_energy_jump_total_w(NZ, counted, s_plate);
        TEST_CHECK(s.total_w == 9000.0f + vent_w, "the whole-kiln power stays known");
        sim_tick(&s, 1000u);
        start_run(&s, 3);
        sim_run(&s, 3600, 0.0);
        SNAP(&s_snap);
        TEST_CHECK(s_snap.total_wh == 9000u + (uint32_t)vent_w, "one hour: the two heaters, plus the vent only when it has a power");
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_NAMEPLATE_MISSING) == 0, "no nameplate-missing flag");
    }
    TEST_CHECK(run_energy_zone_relays(0x01u, 0.0f, false) == 0x01u, "a heater of unknown power still counts as one (flag set)");
}

static void test_source_switch(void)
{
    TEST_SECTION("run_energy: counter becomes invalid mid-run, comes back with a different base");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_wh = 100.0; s.pico_power_w = 3600.0f;
    for (int i = 0; i < NZ; i++) s_duty[i] = 1.0f; /* 10800 W estimated */
    sim_tick(&s, 1000u);
    start_run(&s, 11);
    sim_run(&s, 100, 3600.0);          /* measured: 100 Wh */
    s.pico_valid = false; s.pico_power_w = NAN;
    sim_run(&s, 100, 0.0);              /* estimated: 10800 W x 100 s = 300 Wh */
    s.pico_valid = true; s.pico_wh = 9000.0; s.pico_power_w = 3600.0f; /* back with an unrelated base */
    sim_tick(&s, 1000u);                /* first valid tick: baseline only, one estimated second (3 Wh) */
    sim_run(&s, 100, 3600.0);          /* measured again: 100 Wh */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 100 + 300 + 3 + 100, "measured + estimated + one estimated tick + measured; the base jump adds nothing");
    TEST_CHECK(s_snap.measured_s == 200, "200 measured seconds");
    TEST_CHECK(s_snap.estimated_s == 101, "101 estimated seconds");
}

static void test_pico_reboot(void)
{
    TEST_SECTION("run_energy: Pico reboot (counter drops) loses nothing and double-counts nothing");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_wh = 500.0; s.pico_power_w = 3600.0f;
    for (int i = 0; i < NZ; i++) s_duty[i] = 1.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 5);
    sim_run(&s, 60, 3600.0); /* 60 Wh */
    s.pico_wh = 0.0;         /* the Pico rebooted: counter restarts at 0 */
    sim_tick(&s, 1000u);     /* this tick is an estimate: 3 Wh */
    sim_run(&s, 60, 3600.0); /* 60 Wh measured from the new base */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 60 + 3 + 60, "no negative step, no re-count of the old base, one estimated tick");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_REBASED) != 0, "rebase flagged");
    /* an implausible upward jump is treated the same way */
    s.pico_wh += 1.0e6;
    sim_tick(&s, 1000u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 60 + 3 + 60 + 3, "a jump past the physical bound is not added; the estimate is");
}

static void test_missed_ticks(void)
{
    TEST_SECTION("run_energy: missed ticks lose nothing measured, and are bounded when estimated");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 3600.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 9);
    sim_run(&s, 10, 3600.0);
    s.pico_wh += 3600.0 * 40.0 / 3600.0; /* a 40 s gap at 3600 W = 40 Wh */
    sim_tick(&s, 40000u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 50 && s_snap.elapsed_s == 50 && s_snap.measured_s == 50, "the counter delta covers the 40 s gap");

    sim_t e; sim_reset(&e);
    e.pico_power_w = NAN;
    for (int i = 0; i < NZ; i++) s_duty[i] = 1.0f; /* 10800 W */
    sim_tick(&e, 1000u);
    start_run(&e, 9);
    sim_tick(&e, 600000u); /* a 10 minute stall */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 30, "estimated: only RUN_ENERGY_EST_MAX_DT_S (10 s x 10800 W = 30 Wh) is invented for the stall");
    TEST_CHECK(s_snap.estimated_s == RUN_ENERGY_EST_MAX_DT_S && s_snap.elapsed_s == 600, "estimated_s bounded; the run clock still advances the real time");
}

static void test_restart_and_freeze(void)
{
    TEST_SECTION("run_energy: a new run resets; the end freezes; the last run stays readable");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 3600.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 100, 3600.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 100, "first run 100 Wh");
    s.active = false;
    sim_run(&s, 50, 3600.0); /* energy keeps flowing on the counter, the run is over */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 100 && !s_snap.active && s_snap.valid && s_snap.elapsed_s == 100, "frozen after the end, still valid");
    TEST_CHECK(s_snap.ended_ago_s == 49, "cost-e2: ended_ago_s counts from the end tick to the last idle tick (50 idle ticks, the first is the end itself)");
    sim_run(&s, 11, 3600.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.ended_ago_s == 60, "cost-e2: ended_ago_s keeps growing while idle");
    start_run(&s, 2);
    sim_run(&s, 20, 3600.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh >= 20 && s_snap.total_wh <= 21 && s_snap.active, "the second run starts from zero (one idle second may be credited)");
    TEST_CHECK(s_snap.ended_ago_s == 0, "cost-e2: ended_ago_s is 0 again once a run is active");
    TEST_CHECK(bucket_sum(&s_snap) == s_snap.total_wh, "buckets add up to the total");
    TEST_CHECK(s_snap.elapsed_s == 20, "elapsed restarted");
    /* a new key without an idle tick in between also resets */
    s.key = 3;
    sim_tick(&s, 1000u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.elapsed_s == 0 && s_snap.total_wh <= 2, "a changed run key starts a fresh accounting");
}

static void test_overflow_48h(void)
{
    TEST_SECTION("run_energy: past 48 h energy is in total and overflow_wh, flagged, and in no bucket");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_plate[0] = 3600.0f; /* 1 Wh per second */
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 48 * 3600 + 100, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 48 * 3600 + 100, "total counts everything");
    TEST_CHECK(s_snap.overflow_wh == 100, "the last 100 s are in overflow");
    TEST_CHECK(bucket_sum(&s_snap) == 48 * 3600, "buckets hold exactly 48 h");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_OVERFLOW_48H) != 0, "overflow flagged");
    TEST_CHECK(s_snap.buckets[RUN_ENERGY_BUCKETS - 1] == 900, "last bucket full, not larger");
}

static void test_epoch_backfill(void)
{
    TEST_SECTION("run_energy: run_start_epoch is the UTC at start, or back-filled as now minus elapsed");
    run_energy_in_t in;
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    /* run starts with unknown time */
    s.key = 1; s.active = true;
    sim_tick(&s, 1000u);
    sim_run(&s, 99, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.run_start_epoch == 0, "unknown at start");
    memset(&in, 0, sizeof(in));
    in.run_active = true; in.run_key = 1; in.now_ms = s.now_ms + 1000u; in.now_utc = 1800000100u;
    in.zone_count = NZ; in.zone_on = s_duty; in.zone_nameplate_w = s_plate;
    run_energy_tick(&in);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.elapsed_s == 100 && s_snap.run_start_epoch == 1800000000u, "back-filled: now minus 100 s elapsed");
    in.now_ms += 1000u; in.now_utc += 1u;
    run_energy_tick(&in);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.run_start_epoch == 1800000000u, "kept once known");
    /* known at start */
    sim_reset(&s);
    s.utc = 1800005000u; s.key = 2; s.active = true;
    sim_tick(&s, 1000u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.run_start_epoch == 1800005000u, "UTC at start taken as is");
}

static void test_bucket_saturation(void)
{
    TEST_SECTION("run_energy: a bucket saturates at 65535 Wh, never wraps; the total keeps counting");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_plate[0] = 3.6e6f; /* 1000 Wh per second */
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 900, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.buckets[0] == 65535, "bucket 0 pinned at 65535");
    TEST_CHECK(s_snap.total_wh == 900000, "total unaffected by the clamp");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_BUCKET_SATURATED) != 0, "saturation flagged");
}

static void test_edge_bucket_index(void)
{
    TEST_SECTION("run_energy: energy ending exactly on a bucket edge belongs to the earlier bucket");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_plate[0] = 3600.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 900, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.buckets[0] == 900 && s_snap.buckets[1] == 0, "900 s of 1 Wh/s: all in bucket 0, none in bucket 1");
    sim_run(&s, 1, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.buckets[0] == 900 && s_snap.buckets[1] == 1, "the 901st second is bucket 1");
}

static void test_no_drift(void)
{
    TEST_SECTION("run_energy: sub-mWh remainders do not drift over a long run");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 0.333f; s_plate[0] = 1000.0f; /* 0.0925 mWh... per second: 92.5 mWh */
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 36000, 0.0);
    SNAP(&s_snap);
    /* 333 W x 10 h = 3330 Wh */
    TEST_CHECK(s_snap.total_wh == 3330, "10 h at 333 W is 3330 Wh");
}


/* ---- review fixes ---- */

/* Frames like the Pico's: the counter is published every `frame_s` seconds (every `drop_every`-th frame lost; 0 = none), the tick is 1 Hz. */
typedef struct { double hidden_wh; unsigned frame; } frames_t;
static void frames_run(sim_t *s, frames_t *f, uint32_t sec, double pwr_w, unsigned frame_s, unsigned drop_every)
{
    for (uint32_t i = 0; i < sec; i++) {
        f->hidden_wh += pwr_w / 3600.0;
        if (frame_s != 0u && (i + 1u) % frame_s == 0u) {
            f->frame++;
            if (drop_every == 0u || (f->frame % drop_every) != 0u) {
                s->pico_wh = f->hidden_wh;
            }
        }
        sim_tick(s, 1000u);
    }
}

static void full_power(void)
{
    for (int i = 0; i < NZ; i++) { s_duty[i] = 1.0f; s_plate[i] = 3600.0f; }
}

static void test_h1_two_second_frames(void)
{
    TEST_SECTION("run_energy H1: 2 s counter steps at full nameplate power for 1 h are all counted");
    sim_t s; sim_reset(&s);
    full_power();
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 10800.0f;
    frames_t f = { 0.0, 0 };
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    frames_run(&s, &f, 3600, 10800.0, 2u, 0u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh >= 10692 && s_snap.total_wh <= 10908, "total within 1 percent of 10800 Wh");
    TEST_CHECK(s_snap.estimated_s == 0, "no second estimated");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_REBASED) == 0, "no rebase");
    /* the same with every third frame dropped (4 s steps) */
    sim_reset(&s); full_power();
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 10800.0f;
    frames_t g = { 0.0, 0 };
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    frames_run(&s, &g, 3600, 10800.0, 2u, 3u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh >= 10500 && s_snap.total_wh <= 10908, "every third frame dropped: total within 3 percent of 10800 Wh");
    TEST_CHECK(s_snap.estimated_s == 0 && (s_snap.flags & RUN_ENERGY_FLAG_REBASED) == 0, "no estimate, no rebase with dropped frames");
}

static void test_h1_jitter_and_bogus_jump(void)
{
    TEST_SECTION("run_energy H1: late/early frames (1 s and 3 s between changes) are accepted; a bogus jump is not");
    sim_t s; sim_reset(&s);
    full_power();
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 10800.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    /* counter publishes 2 s of energy (6 Wh) at tick offsets 1, 3(+2), 5... alternating gaps of 1 and 3 ticks */
    uint32_t t = 0;
    unsigned k = 0;
    while (t < 600) {
        const uint32_t gap = (k & 1u) ? 1u : 3u;
        for (uint32_t i = 0; i + 1u < gap; i++) { sim_tick(&s, 1000u); t++; }
        s.pico_wh += 6.0; sim_tick(&s, 1000u); t++;
        k++;
    }
    SNAP(&s_snap);
    TEST_CHECK(s_snap.estimated_s == 0 && (s_snap.flags & RUN_ENERGY_FLAG_REBASED) == 0, "jittered 6 Wh steps are never rejected (floor on the bound's dt)");
    /* a genuine bogus jump: 10 x nameplate x dt (dt = 2 s) */
    const uint32_t before = s_snap.total_wh;
    s.pico_wh += 10.0 * 10800.0 * 2.0 / 3600.0;
    sim_tick(&s, 1000u);
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_REBASED) != 0, "the bogus jump is rejected and flagged");
    TEST_CHECK(s_snap.total_wh >= before && s_snap.total_wh <= before + 4, "only one estimated second is added for it");
}

static void test_h2_untrusted_and_nan(void)
{
    TEST_SECTION("run_energy H2a: an untrusted (no sensors) board uses the estimate and says so; NaN power with a valid link is an estimate");
    sim_t s; sim_reset(&s);
    full_power();
    s.trusted = false;
    s.pico_valid = true; s.pico_wh = 100.0; s.pico_power_w = 0.0f; /* what a board without current sensors reports: finite 0, counter frozen */
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 3600, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.total_wh == 10800, "total equals the estimate (3 x 3600 W x 1 h)");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_UNTRUSTED) != 0, "untrusted flag set");
    TEST_CHECK(s_snap.measured_s == 0 && s_snap.estimated_s == 3600, "no second measured");
    /* NaN power while the link and the counter are valid */
    sim_reset(&s); full_power();
    s.pico_valid = true; s.pico_wh = 100.0; s.pico_power_w = NAN;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 600, 3600.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.measured_s == 0 && s_snap.estimated_s == 600 && s_snap.total_wh == 1800, "NaN power: every second estimated (10800 W x 600 s = 1800 Wh)");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_UNTRUSTED) == 0, "NaN power is not an untrusted-sensor case");
}

static void test_sensing_rule(void)
{
    TEST_SECTION("run_energy H2a: sensing must cover every zone with a heater relay");
    const uint8_t relay[3] = { 1, 2, 4 };
    const uint8_t ct_all[3] = { 1, 2, 4 };
    const uint8_t ct_two[3] = { 1, 2, 0 };
    const float k_ok[3] = { 0.1f, 0.1f, 0.1f };
    const float k_two[3] = { 0.1f, 0.1f, 0.0f };
    TEST_CHECK(run_energy_sensing_covers_heaters(3, relay, ct_all, k_ok, true, false), "all zones sensed and commissioned: trusted");
    TEST_CHECK(!run_energy_sensing_covers_heaters(3, relay, ct_two, k_ok, true, false), "sensors on 2 of 3 zones: not trusted");
    TEST_CHECK(!run_energy_sensing_covers_heaters(3, relay, ct_all, k_two, true, false), "a mapped channel without k_ct: not trusted");
    TEST_CHECK(!run_energy_sensing_covers_heaters(3, relay, ct_all, k_ok, false, false), "ct not installed: not trusted");
    TEST_CHECK(!run_energy_sensing_covers_heaters(3, relay, ct_all, k_ok, true, true), "summed topology: not trusted");
    TEST_CHECK(run_energy_measured_trusted(true, true, true, true), "Pico calibrated, mains configured, config covers heaters: trusted");
    TEST_CHECK(!run_energy_measured_trusted(true, false, true, true), "Pico not calibrated: not trusted");
    TEST_CHECK(!run_energy_measured_trusted(true, true, false, true), "mains voltage not configured: not trusted");
    TEST_CHECK(!run_energy_measured_trusted(true, true, true, false), "a heater zone without a sensor: not trusted");
    TEST_CHECK(!run_energy_measured_trusted(false, true, true, true), "counter not valid: not trusted");
    const uint8_t relay_none[3] = { 0, 0, 0 };
    TEST_CHECK(!run_energy_sensing_covers_heaters(3, relay_none, ct_all, k_ok, true, false), "no heater relay at all: not trusted");
    const uint8_t relay_two[3] = { 1, 2, 0 };
    TEST_CHECK(run_energy_sensing_covers_heaters(3, relay_two, ct_two, k_ok, true, false), "a zone without a heater relay needs no sensor");
}

static void test_h2_high_flag_info_only(void)
{
    TEST_SECTION("run_energy H2b: measured above 150 percent of the estimate is flagged, never discarded");
    sim_t s; sim_reset(&s);
    full_power();
    for (int i = 0; i < NZ; i++) s_plate[i] = 1000.0f; /* a nameplate far too low: estimate 3000 W */
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 10800.0f;
    frames_t f = { 0.0, 0 };
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    frames_run(&s, &f, 600, 10800.0, 2u, 0u);
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_HIGH) != 0, "high flag set");
    TEST_CHECK(s_snap.estimated_s == 0 && s_snap.total_wh >= 1780 && s_snap.total_wh <= 1820, "the measurement is kept (10800 W x 600 s = 1800 Wh)");
}

static void test_m1_zone_on_fractions(void)
{
    TEST_SECTION("run_energy M1: the estimate follows the relay state; blocked heat and a dead safety side count nothing");
    const uint8_t rm[3] = { 1, 2, 12 };
    const bool none[3] = { false, false, false };
    const bool blk1[3] = { false, true, false };
    float on[3];
    run_energy_zone_on_fractions(3, rm, 0x05u, true, none, on);
    TEST_CHECK(on[0] == 1.0f && on[1] == 0.0f && on[2] == 0.5f, "relay 1 on = zone 0 full; relay 3 of {3,4} = zone 2 half");
    run_energy_zone_on_fractions(3, rm, 0x07u, true, blk1, on);
    TEST_CHECK(on[0] == 1.0f && on[1] == 0.0f, "a heat_blocked zone counts nothing even with its relay shown on");
    run_energy_zone_on_fractions(3, rm, 0x0Fu, false, none, on);
    TEST_CHECK(on[0] == 0.0f && on[1] == 0.0f && on[2] == 0.0f, "heat not ok (E-stop, trip, K4 off): nothing counts");
    run_energy_zone_on_fractions(3, rm, 0x00u, true, none, on);
    TEST_CHECK(on[0] == 0.0f && on[2] == 0.0f, "all relays off: nothing");
}

static void test_m2_handover(void)
{
    TEST_SECTION("run_energy M2: the autotune hand-over does not end or restart the run; a profile after it is a new run");
    TEST_CHECK(run_energy_run_active(false, true), "executor IDLE with the engine active is an active run");
    TEST_CHECK(run_energy_run_active(true, false) && !run_energy_run_active(false, false), "executor alone, and neither");
    sim_t s; sim_reset(&s);
    s.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_duty[1] = 0.0f; s_duty[2] = 0.0f; s_plate[0] = 3600.0f;
    sim_tick(&s, 1000u);
    s.key = 41; s.active = run_energy_run_active(true, true);
    sim_tick(&s, 1000u);
    sim_run(&s, 100, 0.0); /* executor bring-up phase: 100 Wh */
    s.active = run_energy_run_active(false, true); /* hand-over: executor IDLE, engine active, same key */
    sim_run(&s, 100, 0.0); /* relay phase: relay shadow drives zone 1 now */
    s_duty[0] = 0.0f; s_duty[1] = 0.5f; s_plate[1] = 3600.0f;
    sim_run(&s, 100, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.active && s_snap.elapsed_s == 300, "one run: elapsed carries on through the hand-over");
    TEST_CHECK(s_snap.total_wh == 100 + 100 + 50, "energy continues (100 + 100 + 50 Wh), no reset");
    TEST_CHECK(s_snap.buckets[0] == 250, "same bucket");
    s.active = run_energy_run_active(false, false);
    sim_run(&s, 30, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(!s_snap.active && s_snap.total_wh == 250, "frozen at the end of the session");
    s.key = 42; s.active = run_energy_run_active(true, false); s_duty[1] = 0.0f; s_duty[0] = 1.0f;
    sim_tick(&s, 1000u);
    sim_run(&s, 10, 0.0);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.active && s_snap.elapsed_s == 10 && s_snap.total_wh == 10, "a profile firing started after an autotune is a new run from zero");
}

static void test_m3_gap_across_bucket_edge(void)
{
    TEST_SECTION("run_energy M3: a 40 s gap spanning the 900 s edge puts each bucket's share in it");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 3600.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 880, 3600.0);          /* 880 Wh in bucket 0 */
    s.pico_wh += 40.0;                 /* 40 s gap at 3600 W */
    sim_tick(&s, 40000u);              /* elapsed 880 -> 920: 20 s each side of the edge */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.elapsed_s == 920 && s_snap.total_wh == 920, "920 s, 920 Wh");
    TEST_CHECK(s_snap.buckets[0] == 900 && s_snap.buckets[1] == 20, "880 + 20 Wh in bucket 0, 20 Wh in bucket 1");
    /* the same in estimated mode */
    sim_t e; sim_reset(&e);
    e.pico_power_w = NAN;
    s_duty[0] = 1.0f; s_plate[0] = 3600.0f;
    sim_tick(&e, 1000u);
    start_run(&e, 1);
    sim_run(&e, 895, 0.0);
    sim_tick(&e, 10000u);              /* bounded at 10 s: 5 s before the edge, 5 s after */
    SNAP(&s_snap);
    TEST_CHECK(s_snap.buckets[0] == 900 && s_snap.buckets[1] == 5, "estimated gap split 5 s / 5 s");
}

static void test_l1_buckets_add_up(void)
{
    TEST_SECTION("run_energy L1: buckets + overflow_wh == total_wh at every tick of a pseudo-random 6 h run");
    sim_t s; sim_reset(&s);
    uint32_t rnd = 12345u;
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 5000.0f;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    unsigned bad = 0;
    uint32_t elapsed = 0;
    while (elapsed < 6u * 3600u) {
        rnd = rnd * 1664525u + 1013904223u;
        const uint32_t dt = 1000u + ((rnd >> 8) % 4u == 0u ? ((rnd >> 12) % 40u) * 1000u : 0u);
        for (int i = 0; i < NZ; i++) {
            rnd = rnd * 1664525u + 1013904223u;
            s_duty[i] = (float)((rnd >> 10) % 101u) / 100.0f;
            s_plate[i] = 500.0f + (float)((rnd >> 4) % 4000u);
        }
        rnd = rnd * 1664525u + 1013904223u;
        s.pico_valid = ((rnd >> 9) % 10u) != 0u; /* now and then the counter is invalid: estimated ticks */
        if (s.pico_valid) { s.pico_wh += (double)((rnd >> 3) % 3000u) * (double)dt / 3.6e6; }
        s.pico_power_w = s.pico_valid ? 5000.0f : NAN;
        sim_tick(&s, dt);
        elapsed += dt / 1000u;
        SNAP(&s_snap);
        if (bucket_sum(&s_snap) + s_snap.overflow_wh != s_snap.total_wh) { bad++; }
    }
    TEST_CHECK(bad == 0, "the sum of the buckets plus overflow equals the total at every tick");
    TEST_CHECK(s_snap.total_wh > 1000, "the sequence did accumulate energy");
}


/* ---- HIGH-1: a Pico model that produces the counter the way current_sense.c does ----
 * Per second the Pico's window (CS_POWER_WINDOW_S = 120 samples of what the sensor reads) is averaged (divided by the samples seen until the
 * window is full) and that average is added to the counter; the counter is published every 2 s. `gain` is the sensor's gain (1 = perfect). */
typedef struct {
    float  ring[RUN_ENERGY_PICO_AVG_S];
    unsigned head, n;
    double sum;
    double wh;          /* the Pico's counter */
    double true_wh;     /* ground truth: what the heaters really drew */
    unsigned sec;
} rig_t;

static void rig_init(rig_t *r, bool window_filled)
{
    memset(r, 0, sizeof(*r));
    if (window_filled) { r->n = RUN_ENERGY_PICO_AVG_S; } /* the Pico has been up (idle) for longer than the window */
}

/* One second: the relays are `on` (all zones) drawing `draw_w`; the sensor reads gain x draw. */
static void rig_sec(sim_t *s, rig_t *r, bool on, double draw_w, double gain, bool tick_link)
{
    const double actual = on ? draw_w : 0.0;
    if (r->n == RUN_ENERGY_PICO_AVG_S) { r->sum -= r->ring[r->head]; } else { r->n++; }
    r->ring[r->head] = (float)(actual * gain);
    r->sum += (double)r->ring[r->head];
    r->head = (r->head + 1u) % RUN_ENERGY_PICO_AVG_S;
    r->wh += (r->sum / (double)RUN_ENERGY_PICO_AVG_S) / 3600.0; /* PICOPWR: full window as divisor while it fills */
    r->true_wh += actual / 3600.0;
    r->sec++;
    if ((r->sec & 1u) == 0u) { s->pico_wh = r->wh; }
    for (int i = 0; i < NZ; i++) { s_duty[i] = on ? 1.0f : 0.0f; } /* nameplate 3 x 3600 W */
    if (tick_link) { sim_tick(s, 1000u); } else { s->now_ms += 1000u; }
}

typedef bool (*pattern_fn)(uint32_t t);
static bool pat_full(uint32_t t) { (void)t; return true; }
static bool pat_30_60(uint32_t t) { return (t % 60u) < 30u; }
static bool pat_20_60(uint32_t t) { return (t % 60u) < 20u; }
static bool pat_burst(uint32_t t) { return (t % 300u) < 10u; }

static void rig_start(sim_t *s, rig_t *r, bool filled, uint32_t idle_s)
{
    sim_reset(s);
    s->pico_valid = true; s->pico_power_w = 1.0f;
    rig_init(r, filled);
    for (uint32_t i = 0; i < idle_s; i++) { rig_sec(s, r, false, 0.0, 1.0, true); }
    start_run(s, 1);
}

static double pct(double a, double b) { return b > 0.0 ? 100.0 * (a - b) / b : 0.0; }

static void case_pattern(const char *name, pattern_fn pat, double draw_w, uint32_t run_s, bool filled, uint32_t idle_s, double tol_pct)
{
    sim_t s; rig_t r;
    rig_start(&s, &r, filled, idle_s);
    for (uint32_t t = 0; t < run_s; t++) { rig_sec(&s, &r, pat(t), draw_w, 1.0, true); }
    SNAP(&s_snap);
    const double err = pct((double)s_snap.total_wh, r.true_wh);
    printf("  [case] %-34s true %.0f Wh counted %u Wh err %+.2f%% flags 0x%04X est_s %u\n", name, r.true_wh, (unsigned)s_snap.total_wh, err,
           (unsigned)s_snap.flags, (unsigned)s_snap.estimated_s);
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: within %.1f percent of the true energy", name, tol_pct);
    TEST_CHECK(fabs(err) <= tol_pct, msg);
    snprintf(msg, sizeof(msg), "%s: MEASURED_LOW never set, no second estimated", name);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s == 0, msg);
}

static void test_net_pico_model_cases(void)
{
    TEST_SECTION("run_energy HIGH-1: against a Pico that averages power over 120 s, a correct sensor never trips the net (6 h runs, error bound 1 percent)");
    const uint32_t six_h = 21600u;
    case_pattern("perfect, full power, idle first", pat_full, 10800.0, six_h, true, 300u, 1.0);
    case_pattern("perfect, full power, fresh Pico", pat_full, 10800.0, six_h, false, 0u, 1.0);
    case_pattern("PWM 30 s of 60 s", pat_30_60, 10800.0, six_h, true, 300u, 1.0);
    case_pattern("PWM 20 s of 60 s", pat_20_60, 10800.0, six_h, true, 300u, 1.0);
    case_pattern("10 s bursts every 300 s", pat_burst, 10800.0, 72u * 300u + 150u, true, 300u, 1.0);
    case_pattern("true draw 0.70 x nameplate", pat_full, 0.70 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true draw 0.55 x nameplate", pat_full, 0.55 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true draw 0.40 x nameplate", pat_full, 0.40 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true draw 0.55 x, PWM 30 of 60", pat_30_60, 0.55 * 10800.0, six_h, true, 300u, 1.0);

    /* cold start: the very first minutes of a run after a long idle, window of zeros in the Pico */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 600u);
        for (uint32_t t = 0; t < 300u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        SNAP(&s_snap);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s == 0, "cold start, 300 s at full power: no MEASURED_LOW, nothing estimated");
        /* what the counter has really delivered: the lag is inherent, the module must report the counter (within 1 Wh) */
        TEST_CHECK(fabs((double)s_snap.total_wh - r.wh) <= 1.5, "cold start: the total is the counter's own delta");
    }
    /* a run shorter than the window */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 600u);
        for (uint32_t t = 0; t < 90u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        SNAP(&s_snap);
        printf("  [case] run of 90 s: true %.0f Wh counted %u Wh\n", r.true_wh, (unsigned)s_snap.total_wh);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s == 0, "90 s run: net never acts (window not full), nothing estimated");
        TEST_CHECK(fabs((double)s_snap.total_wh - r.wh) <= 1.5 && r.wh > 0.30 * r.true_wh && r.wh < 0.45 * r.true_wh, "90 s run: counter delta only (lag is 55 to 70 percent), no invented energy");
    }
}

static void test_net_collapse_and_recovery(void)
{
    TEST_SECTION("run_energy HIGH-1: sensor collapses to zero at full power: low mode entered, extra error <= 420 Wh (about 185 s to detect at 10 percent), recovers");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0, "good hour: no flag");
    const double lag_end_good = r.true_wh - (double)s_snap.total_wh;
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); } /* the sensor reads 0 for an hour */
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "collapse: MEASURED_LOW set");
    const double extra = (r.true_wh - (double)s_snap.total_wh) - lag_end_good;
    printf("  [case] collapse hour: extra error %.0f Wh (bound 420), estimated_s %u\n", extra, (unsigned)s_snap.estimated_s);
    TEST_CHECK(extra >= -5.0 && extra <= 420.0, "collapse: extra error (beyond the inherent lag) bounded by 420 Wh");
    TEST_CHECK(s_snap.estimated_s >= 3600u - 220u, "collapse: the estimate is used from about 190 s after the collapse (window must fall below 10 percent)");
    const uint32_t meas_before = s_snap.measured_s;
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); } /* the sensor is back */
    SNAP(&s_snap);
    printf("  [case] recovery hour: measured_s +%u of 3600, total error %+.2f%%\n", (unsigned)(s_snap.measured_s - meas_before),
           pct((double)s_snap.total_wh, r.true_wh));
    TEST_CHECK(s_snap.measured_s - meas_before >= 3600u - 170u, "recovery: measured again within about 150 s of the sensor returning");
    const double extra_all = (r.true_wh - (double)s_snap.total_wh) - lag_end_good;
    TEST_CHECK(extra_all >= -5.0 && extra_all <= 720.0, "after recovery: extra error still bounded by 720 Wh (collapse + ramp)");
}

static void test_net_never_at_start_or_after_outage(void)
{
    TEST_SECTION("run_energy HIGH-1: low mode is not entered at run start or after a link outage until the window holds data on both sides");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 100u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); } /* dead sensor from the first second */
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0, "dead sensor from run start: no switch within the first 100 s (window not full)");
    for (uint32_t t = 0; t < 100u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "dead sensor: switched once the window is full");
    /* healthy for 10 min, link outage 150 s, dead sensor on return */
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
    s.pico_valid = false;
    for (uint32_t t = 0; t < 150u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
    s.pico_valid = true;
    for (uint32_t t = 0; t < 60u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0, "dead sensor 60 s after a link outage: no switch yet (window refilling)");
    for (uint32_t t = 0; t < 200u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "dead sensor: switched after the window refilled");
}

static void test_net_min_estimate_and_partial_recovery(void)
{
    TEST_SECTION("run_energy HIGH-1: under 20 Wh of averaged estimate the mode does not change; recovery needs 30 percent");
    /* a 600 W kiln, 10 s bursts every 300 s: about 1.7 Wh per window, a dead sensor reads zero: nothing to judge */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 300u);
        for (int i = 0; i < NZ; i++) { s_plate[i] = 200.0f; }
        for (uint32_t t = 0; t < 7200u; t++) { rig_sec(&s, &r, pat_burst(t), 600.0, 0.0, true); }
        SNAP(&s_snap);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s == 0, "estimate window under 20 Wh: mode unchanged (stays measured, no flag)");
    }
    /* collapse, then the sensor returns reading 25 percent (under 30): stays on the estimate; back to full: measured again */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 300u);
        for (uint32_t t = 0; t < 600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        for (uint32_t t = 0; t < 600u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
        SNAP(&s_snap);
        const uint32_t m0 = s_snap.measured_s;
        for (uint32_t t = 0; t < 900u; t++) { rig_sec(&s, &r, true, 10800.0, 0.25, true); }
        SNAP(&s_snap);
        TEST_CHECK(s_snap.measured_s == m0, "sensor back at 25 percent (< 30): still on the estimate for 15 min");
        for (uint32_t t = 0; t < 400u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        SNAP(&s_snap);
        TEST_CHECK(s_snap.measured_s > m0 + 200u, "sensor back at 100 percent: measured again within 200 s");
    }
}


static void test_net_switch_no_double_count(void)
{
    TEST_SECTION("run_energy HIGH-1: switches continue the counter's series (no gap, no double count); a link outage empties the window");
    /* collapse at full power, heaters off while still on the estimate, run carries on 300 s: the averaged estimate delivers the tail the Pico
     * would have delivered (nothing is left in the window at the end) */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 300u);
        for (uint32_t t = 0; t < 1800u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        for (uint32_t t = 0; t < 400u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
        for (uint32_t t = 0; t < 300u; t++) { rig_sec(&s, &r, false, 10800.0, 0.0, true); }
        SNAP(&s_snap);
        const double err = (double)s_snap.total_wh - r.true_wh;
        printf("  [case] low mode, heaters off, +300 s: true %.0f counted %u err %+.0f Wh\n", r.true_wh, (unsigned)s_snap.total_wh, err);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "low mode was used");
        /* the loss is the detection delay of the collapse (about 377 Wh with the 10 percent rule); the 180 Wh tail (60 s x 10.8 kW) of the averaged estimate after the heaters stop is counted, so the
         * total is within [-420, +10] Wh; an instant estimate would end at about -442 Wh */
        TEST_CHECK(err >= -420.0 && err <= 10.0, "the estimate's tail after the heaters stop is counted once (error between -420 and +10 Wh)");
    }
    /* dead sensor 100 s, a 5 s outage, dead 20 s: the window was emptied by the outage, so no switch yet */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 300u);
        for (uint32_t t = 0; t < 100u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
        s.pico_valid = false;
        for (uint32_t t = 0; t < 5u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
        s.pico_valid = true;
        for (uint32_t t = 0; t < 20u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
        SNAP(&s_snap);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0, "a short outage empties the window: no switch on the 100 s that came before it");
    }
}


/* ---- THIRD ROUND: M1 (net only for a dead sensor), L1 (idle ring), L2 (Pico restart), tests the review listed ---- */
static void rig_reboot(rig_t *r) /* the Pico restarts: its window and counter start from nothing */
{
    memset(r->ring, 0, sizeof(r->ring));
    r->head = 0; r->n = 0; r->sum = 0.0; r->wh = 0.0; r->sec = 0;
}

static void test_m1_wrong_nameplate_keeps_measurement(void)
{
    TEST_SECTION("run_energy M1: a nameplate too high (true/nameplate 0.25, 0.293, 0.15, 0.12) never replaces a correct measurement (6 h, PWM 30/60, 1 percent)");
    const uint32_t six_h = 21600u;
    case_pattern("true/nameplate 0.25", pat_30_60, 0.25 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true/nameplate 0.293", pat_30_60, 0.293 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true/nameplate 0.15", pat_30_60, 0.15 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true/nameplate 0.12", pat_30_60, 0.12 * 10800.0, six_h, true, 300u, 1.0);
    case_pattern("true/nameplate 0.25, full power", pat_full, 0.25 * 10800.0, six_h, true, 300u, 1.0);
    /* dead sensor (0) and one reading 5 percent: both enter low mode, with the stated bound (120 s x 10.8 kW = 360 Wh beyond the inherent lag) */
    const double gains[2] = { 0.0, 0.05 };
    for (int k = 0; k < 2; k++) {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 300u);
        for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        SNAP(&s_snap);
        const double lag_good = r.true_wh - (double)s_snap.total_wh;
        for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, true, 10800.0, gains[k], true); }
        SNAP(&s_snap);
        const double extra = (r.true_wh - (double)s_snap.total_wh) - lag_good;
        printf("  [case] sensor gain %.2f for an hour: extra error %.0f Wh, flags 0x%04X, estimated_s %u\n", gains[k], extra, (unsigned)s_snap.flags, (unsigned)s_snap.estimated_s);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "sensor reading under 10 percent: MEASURED_LOW set, estimate used");
        TEST_CHECK(extra >= -5.0 && extra <= 420.0, "sensor reading under 10 percent: extra error bounded by 420 Wh (about 185 s of detection delay at 10.8 kW)");
    }
    /* a sensor that returns at 35 percent leaves low mode; at 25 percent it stays on the estimate */
    {
        sim_t s; rig_t r;
        rig_start(&s, &r, true, 300u);
        for (uint32_t t = 0; t < 600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
        for (uint32_t t = 0; t < 600u; t++) { rig_sec(&s, &r, true, 10800.0, 0.0, true); }
        SNAP(&s_snap);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "dead sensor: low mode");
        const uint32_t m0 = s_snap.measured_s;
        for (uint32_t t = 0; t < 900u; t++) { rig_sec(&s, &r, true, 10800.0, 0.25, true); }
        SNAP(&s_snap);
        TEST_CHECK(s_snap.measured_s == m0, "sensor back at 25 percent (< 30): still on the estimate for 15 min");
        for (uint32_t t = 0; t < 400u; t++) { rig_sec(&s, &r, true, 10800.0, 0.35, true); }
        SNAP(&s_snap);
        printf("  [case] sensor back at 35 percent: measured_s +%u of 400\n", (unsigned)(s_snap.measured_s - m0));
        TEST_CHECK(s_snap.measured_s > m0 + 150u, "sensor back at 35 percent: leaves low mode, measured again within 250 s");
    }
}

static void test_l1_idle_ring_follows_relays(void)
{
    TEST_SECTION("run_energy L1: a relay test before a run does not credit the run with a false MEASURED_HIGH; the remaining credit is stated");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u); /* run started: reset the baseline of the test below */
    sim_reset(&s);
    s.pico_valid = true; s.pico_power_w = 1.0f;
    rig_init(&r, true);
    for (uint32_t t = 0; t < 300u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); } /* 300 s relay test, no run */
    SNAP(&s_snap);
    TEST_CHECK(!s_snap.valid, "no run during the relay test: nothing accounted");
    const double true0 = r.true_wh;
    start_run(&s, 1);
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, (t % 60u) < 6u, 10800.0, 1.0, true); } /* 10 percent duty, 1 h */
    SNAP(&s_snap);
    const double run_true = r.true_wh - true0;
    const double credit = (double)s_snap.total_wh - run_true;
    printf("  [case] relay test then 1 h at 10 percent: true %.0f counted %u credit %+.0f Wh flags 0x%04X\n", run_true, (unsigned)s_snap.total_wh, credit, (unsigned)s_snap.flags);
    TEST_CHECK((s_snap.flags & (RUN_ENERGY_FLAG_MEASURED_HIGH | RUN_ENERGY_FLAG_MEASURED_LOW)) == 0, "no false MEASURED_HIGH or MEASURED_LOW");
    TEST_CHECK(credit >= 0.0 && credit <= 60.0 * 10800.0 / 3600.0 + 5.0, "the remaining credit is at most about 60 s x power (180 Wh): what the Pico's average still held at run start");
}

static void test_l2_pico_restart_resets_ring(void)
{
    TEST_SECTION("run_energy L2: a Pico restart (counter lower after an outage) resets the ring: no false MEASURED_LOW");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); }
    s.pico_valid = false; /* the Pico restarts: link down 10 s, its window and counter empty (it samples nothing while down) */
    rig_reboot(&r);
    for (uint32_t t = 0; t < 10u; t++) { s.now_ms += 1000u; sim_tick(&s, 0u); r.true_wh += 10800.0 / 3600.0; }
    s.pico_valid = true;
    s.pico_wh = 0.0;
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, (t % 60u) >= 54u, 10800.0, 1.0, true); } /* 10 percent duty starting with the off phase */
    SNAP(&s_snap);
    printf("  [case] Pico restart then 10 percent duty: flags 0x%04X estimated_s %u\n", (unsigned)s_snap.flags, (unsigned)s_snap.estimated_s);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s <= 11u, "no false MEASURED_LOW after the restart (only the 10 s outage is estimated)");
}


/* PICOPWR (LOW 4): after a Pico reboot mid-run the Pico's counter fills from zero over 120 s; the ESP ring is restarted by the counter decrease and fills
 * the same way, so a healthy sensor sets no flag, a sensor at 12 percent does not latch MEASURED_LOW in the fill window, and a dead sensor still does. */
static uint16_t pico_reboot_case(double gain, uint32_t after_s)
{
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 600u; t++) { rig_sec(&s, &r, true, 10800.0, gain, true); }
    s.pico_valid = false;
    rig_reboot(&r);
    for (uint32_t t = 0; t < 10u; t++) { s.now_ms += 1000u; sim_tick(&s, 0u); }
    s.pico_valid = true;
    s.pico_wh = 0.0;
    for (uint32_t t = 0; t < after_s; t++) { rig_sec(&s, &r, true, 10800.0, gain, true); }
    SNAP(&s_snap);
    return s_snap.flags;
}

static void test_picopwr_pico_reboot_fill_window(void)
{
    TEST_SECTION("run_energy PICOPWR: Pico reboot mid-run, the Pico window fills from zero, the ring fills the same way");
    TEST_CHECK((pico_reboot_case(1.0, 200u) & (RUN_ENERGY_FLAG_MEASURED_LOW | RUN_ENERGY_FLAG_MEASURED_HIGH)) == 0, "healthy sensor: no flag after a Pico reboot");
    TEST_CHECK((pico_reboot_case(0.12, 200u) & RUN_ENERGY_FLAG_MEASURED_LOW) == 0, "sensor at 12 percent: MEASURED_LOW not latched in the fill window");
    TEST_CHECK((pico_reboot_case(0.0, 400u) & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "dead sensor after a reboot: MEASURED_LOW still latches");
}

static void test_esp_reboot_with_full_pico_window(void)
{
    TEST_SECTION("run_energy: ESP reboot while the Pico window is full (ring empty on our side): no switch to the estimate");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    sim_reset(&s);
    s.pico_valid = true; s.pico_power_w = 1.0f;
    rig_init(&r, true);
    for (uint32_t t = 0; t < 300u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); } /* relay test, Pico window full of full power */
    run_energy_init();                                                                 /* the ESP restarts: ring and baseline empty */
    start_run(&s, 1);
    for (uint32_t t = 0; t < 3600u; t++) { rig_sec(&s, &r, (t % 60u) < 30u, 10800.0, 1.0, true); }
    SNAP(&s_snap);
    printf("  [case] ESP reboot, Pico window full: flags 0x%04X estimated_s %u total %u Wh\n", (unsigned)s_snap.flags, (unsigned)s_snap.estimated_s, (unsigned)s_snap.total_wh);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s == 0, "no switch to the estimate (measured only ever above the estimate here)");
}

static void test_back_to_back_runs_pass_on_a_tail(void)
{
    TEST_SECTION("run_energy: back-to-back runs: the second run is credited the first run's tail (at most 60 s x power), no flag");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 900u; t++) { rig_sec(&s, &r, (t % 60u) < 30u, 10800.0, 1.0, true); }
    s.active = false;
    for (uint32_t t = 0; t < 20u; t++) { rig_sec(&s, &r, false, 10800.0, 1.0, true); }
    const double true1 = r.true_wh;
    start_run(&s, 2);
    for (uint32_t t = 0; t < 1800u; t++) { rig_sec(&s, &r, (t % 60u) < 30u, 10800.0, 1.0, true); }
    SNAP(&s_snap);
    const double credit = (double)s_snap.total_wh - (r.true_wh - true1);
    printf("  [case] second run: credit %+.0f Wh flags 0x%04X\n", credit, (unsigned)s_snap.flags);
    TEST_CHECK((s_snap.flags & (RUN_ENERGY_FLAG_MEASURED_HIGH | RUN_ENERGY_FLAG_MEASURED_LOW)) == 0, "second run: no net flag");
    TEST_CHECK(credit >= -185.0 && credit <= 185.0, "second run: credit of the first run's tail minus its own uncounted tail, each within 60 s x power (180 Wh)");
}

static void test_late_ticks_multi_second_pushes(void)
{
    TEST_SECTION("run_energy: late ticks (3 s pushes into the ring every 5th tick) keep the mirror consistent: 6 h within 1.5 percent, no flag");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (uint32_t t = 0; t < 21600u; t++) {
        const bool late = (t % 5u) >= 3u; /* two quiet seconds then a tick covering 3 s */
        rig_sec(&s, &r, (t % 60u) < 30u, 10800.0, 1.0, !late || (t % 5u) == 4u);
    }
    SNAP(&s_snap);
    const double err = pct((double)s_snap.total_wh, r.true_wh);
    printf("  [case] late ticks: err %+.2f%% flags 0x%04X estimated_s %u\n", err, (unsigned)s_snap.flags, (unsigned)s_snap.estimated_s);
    TEST_CHECK(fabs(err) <= 1.5, "late ticks: within 1.5 percent");
    TEST_CHECK((s_snap.flags & (RUN_ENERGY_FLAG_MEASURED_LOW | RUN_ENERGY_FLAG_MEASURED_HIGH)) == 0 && s_snap.estimated_s == 0, "late ticks: no flag, nothing estimated");
}

/* The Pico's own power definition (current_sense.c): per channel p = V x held conducting current x conduction fraction over the window; the held
 * current is the last value read while conducting, so it is NOT an average. Two zones (3600 W each) share channel A, one zone is alone on B. */
typedef struct { uint8_t on[RUN_ENERGY_PICO_AVG_S]; unsigned head, n, cnt; double held; } chan_t;
static void chan_step(chan_t *c, double amps_w, bool conducting)
{
    if (c->n == RUN_ENERGY_PICO_AVG_S) { c->cnt -= c->on[c->head]; } else { c->n++; }
    c->on[c->head] = conducting ? 1u : 0u;
    c->cnt += c->on[c->head];
    c->head = (c->head + 1u) % RUN_ENERGY_PICO_AVG_S;
    if (conducting) { c->held = amps_w; }
}
static double chan_power(const chan_t *c) { return c->n ? c->held * ((double)c->cnt / (double)c->n) : 0.0; }

static void test_two_zones_on_one_channel_pico_model(void)
{
    TEST_SECTION("run_energy: Pico model per current_sense.c (held current x conduction fraction), two zones on one channel, 6 h: no flag, 2 percent");
    sim_t s; sim_reset(&s);
    s.pico_valid = true; s.pico_power_w = 1.0f;
    chan_t a, b; memset(&a, 0, sizeof(a)); memset(&b, 0, sizeof(b));
    double wh = 0.0, true_wh = 0.0;
    for (uint32_t t = 0; t < 21900u; t++) {
        const bool z0 = (t % 60u) < 30u, z1 = (t % 100u) < 70u, z2 = (t % 90u) < 45u;
        const double wa = (z0 ? 3600.0 : 0.0) + (z1 ? 3600.0 : 0.0), wb = z2 ? 3600.0 : 0.0;
        chan_step(&a, wa, wa > 0.0);
        chan_step(&b, wb, wb > 0.0);
        wh += (chan_power(&a) + chan_power(&b)) / 3600.0;
        if (t >= 300u) { true_wh += (wa + wb) / 3600.0; }
        if ((t & 1u) == 0u) { s.pico_wh = wh; }
        s_duty[0] = z0 ? 1.0f : 0.0f; s_duty[1] = z1 ? 1.0f : 0.0f; s_duty[2] = z2 ? 1.0f : 0.0f;
        if (t == 300u) { start_run(&s, 1); } else { sim_tick(&s, 1000u); }
    }
    SNAP(&s_snap);
    const double err = pct((double)s_snap.total_wh, true_wh);
    printf("  [case] two zones on one channel: true %.0f counted %u err %+.2f%% flags 0x%04X\n", true_wh, (unsigned)s_snap.total_wh, err, (unsigned)s_snap.flags);
    TEST_CHECK(fabs(err) <= 2.0, "within 2 percent of the true energy");
    TEST_CHECK((s_snap.flags & (RUN_ENERGY_FLAG_MEASURED_LOW | RUN_ENERGY_FLAG_MEASURED_HIGH)) == 0 && s_snap.estimated_s == 0, "no flag, nothing estimated");
}

static void test_snapshot_needs_scratch(void)
{
    TEST_SECTION("run_energy L3: the snapshot takes a caller scratch; NULL scratch or out is refused");
    sim_t s; sim_reset(&s);
    TEST_CHECK(!run_energy_get_snapshot(&s_snap, NULL), "NULL scratch refused");
    TEST_CHECK(!run_energy_get_snapshot(NULL, s_scratch), "NULL out refused");
}

/* ---- MEDIUM-1: the order of refresh and link read ---- */
typedef struct { int calls; int refresh_seq; int counter_seq; bool trusted; run_energy_counter_t c; } gather_ctx_t;
static bool g_refresh(void *ctx) { gather_ctx_t *g = (gather_ctx_t *)ctx; g->refresh_seq = ++g->calls; return g->trusted; }
static bool g_counter(void *ctx, run_energy_counter_t *out) { gather_ctx_t *g = (gather_ctx_t *)ctx; g->counter_seq = ++g->calls; *out = g->c; return true; }

static void test_m1_first_tick_trust(void)
{
    TEST_SECTION("run_energy MEDIUM-1: the first tick of a run is judged against this run's configuration; sensing changed between runs");
    run_energy_gather_t g; memset(&g, 0, sizeof(g));
    gather_ctx_t c; memset(&c, 0, sizeof(c));
    c.trusted = true;
    c.c.valid = true; c.c.energy_wh = 10.0; c.c.power_total_w = 100.0f; c.c.calibrated = true; c.c.mains_configured = true;
    run_energy_in_t in; memset(&in, 0, sizeof(in));
    run_energy_gather(&g, false, g_refresh, g_counter, &c, &in); /* idle after boot */
    TEST_CHECK(c.refresh_seq == 0 && !in.measured_trusted, "idle: no refresh, not trusted");
    c.calls = 0;
    run_energy_gather(&g, true, g_refresh, g_counter, &c, &in); /* first tick of the first run after boot, fully commissioned kiln */
    TEST_CHECK(c.refresh_seq == 1 && c.counter_seq == 2, "refresh runs before the counter read");
    TEST_CHECK(in.measured_trusted && in.pico_valid, "first run after boot on a commissioned kiln: trusted from tick one");
    /* a whole first run through the module: no untrusted flag */
    {
        sim_t s; sim_reset(&s);
        run_energy_gather_t g2; memset(&g2, 0, sizeof(g2));
        gather_ctx_t c2 = c;
        for (int i = 0; i < 40; i++) {
            c2.c.energy_wh += 0.5;
            run_energy_in_t x; memset(&x, 0, sizeof(x));
            x.run_active = i >= 1; x.run_key = 1; x.now_ms = 1000000u + 1000u * (uint32_t)i; x.zone_count = NZ; x.zone_on = s_duty; x.zone_nameplate_w = s_plate; x.nameplate_total_w = 10800.0f;
            run_energy_gather(&g2, x.run_active, g_refresh, g_counter, &c2, &x);
            run_energy_tick(&x);
        }
        SNAP(&s_snap);
        TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_UNTRUSTED) == 0 && s_snap.measured_s > 30, "first run: MEASURED_UNTRUSTED never set");
    }
    /* sensing changed between runs: the second run's first tick uses the new answer */
    run_energy_gather(&g, false, g_refresh, g_counter, &c, &in); /* run ends */
    c.trusted = false;
    run_energy_gather(&g, true, g_refresh, g_counter, &c, &in);
    TEST_CHECK(!in.measured_trusted, "sensing no longer covers the heaters: untrusted from the first tick of the next run");
    c.trusted = true;
    c.c.calibrated = false;
    run_energy_gather(&g, false, g_refresh, g_counter, &c, &in);
    run_energy_gather(&g, true, g_refresh, g_counter, &c, &in);
    TEST_CHECK(!in.measured_trusted, "Pico not calibrated: untrusted");
    c.c.calibrated = true;
    c.trusted = false;
    const int seq_before = c.refresh_seq;
    run_energy_gather(&g, true, g_refresh, g_counter, &c, &in); /* same run, within 30 s: no refresh, the run keeps the configuration read at its start */
    TEST_CHECK(c.refresh_seq == seq_before && in.measured_trusted, "same run, within 30 s: no refresh, trust kept");
    c.c.valid = false;
    run_energy_gather(&g, true, g_refresh, g_counter, &c, &in);
    TEST_CHECK(!in.measured_trusted && !in.pico_valid, "counter invalid: untrusted, not valid");
}

static void test_l1_partial_nameplate_jump_bound(void)
{
    TEST_SECTION("run_energy LOW-1: a zone with an unknown nameplate does not shrink the jump bound");
    const uint8_t relay[3] = { 1, 2, 4 };
    const float plate[3] = { 1000.0f, 0.0f, 0.0f };
    const float full[3] = { 1000.0f, 2000.0f, 3000.0f };
    TEST_CHECK(run_energy_jump_total_w(3, relay, plate) == 0.0f, "one known zone, two unknown heater zones: whole-kiln unknown (0)");
    TEST_CHECK(run_energy_jump_total_w(3, relay, full) == 6000.0f, "all known: the sum");
    const uint8_t relay_two[3] = { 1, 2, 0 };
    const float two[3] = { 1000.0f, 2000.0f, 0.0f };
    TEST_CHECK(run_energy_jump_total_w(3, relay_two, two) == 3000.0f, "a zone without a heater relay and no nameplate is ignored");
    sim_t s; rig_t r;
    rig_start(&s, &r, true, 300u);
    for (int i = 0; i < NZ; i++) { s_plate[i] = plate[i]; }
    s.total_w = run_energy_jump_total_w(3, relay, plate);
    for (uint32_t t = 0; t < 10800u; t++) { rig_sec(&s, &r, true, 10800.0, 1.0, true); for (int i = 0; i < NZ; i++) { s_duty[i] = 1.0f; } }
    SNAP(&s_snap);
    printf("  [case] partial nameplates: true %.0f Wh counted %u Wh flags 0x%04X\n", r.true_wh, (unsigned)s_snap.total_wh, (unsigned)s_snap.flags);
    TEST_CHECK(fabs(pct((double)s_snap.total_wh, r.true_wh)) <= 1.0, "one zone 1000 W, others unknown, real draw 10.8 kW: measured total within 1 percent");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_REBASED) == 0, "no rebase");
}

static void test_l5_pure_rules(void)
{
    TEST_SECTION("run_energy LOW-5: equal-share rule, heat_ok composition, sensing parse (summed topology)");
    TEST_CHECK(run_energy_zone_nameplate_w(2000.0f, true, 9000.0f, 3, false) == 2000.0f, "own coil power wins");
    TEST_CHECK(run_energy_zone_nameplate_w(0.0f, true, 9000.0f, 3, false) == 3000.0f, "own 0 (sentinel): equal share of the kiln nameplate");
    TEST_CHECK(run_energy_zone_nameplate_w(0.0f, false, 9000.0f, 2, false) == 4500.0f, "not configured: equal share across 2 zones");
    TEST_CHECK(run_energy_zone_nameplate_w(0.0f, false, 0.0f, 3, false) == 0.0f, "no kiln nameplate: 0, never a divide by it");
    TEST_CHECK(run_energy_zone_nameplate_w(0.0f, false, 9000.0f, 0, false) == 0.0f, "no zones: 0");
    TEST_CHECK(run_energy_zone_nameplate_w(NAN, true, 9000.0f, 3, false) == 3000.0f, "NaN own power: equal share");
    TEST_CHECK(run_energy_zone_nameplate_w(0.0f, true, 9000.0f, 2, true) == 0.0f, "on/off zone without a power of its own: 0 W");
    TEST_CHECK(run_energy_zone_nameplate_w(0.0f, true, 9000.0f, 2, false) == 4500.0f, "the share divides by the heating zones only (2 heaters + a vent: 4500 W each)");
    TEST_CHECK(run_energy_zone_nameplate_w(300.0f, true, 9000.0f, 2, true) == 300.0f, "on/off zone with its own stored power keeps it");
    TEST_CHECK(run_energy_heat_ok(true, false, true), "io present, not blocked, granted: heat ok");
    TEST_CHECK(!run_energy_heat_ok(false, false, true), "no relay shadow source: not ok");
    TEST_CHECK(!run_energy_heat_ok(true, true, true), "safety side blocks relays: not ok");
    TEST_CHECK(!run_energy_heat_ok(true, false, false), "K4 / heat enable not granted: not ok");

    run_energy_sensing_t t;
    run_energy_sensing_init(&t);
    run_energy_sensing_add(&t, 0x0109u, 1u, 0.0f);
    run_energy_sensing_add(&t, 0x0308u, 0u, 0.1f);
    run_energy_sensing_add(&t, 0x0309u, 0u, 0.2f);
    run_energy_sensing_add(&t, 0x030Au, 0u, 0.3f);
    TEST_CHECK(t.installed && t.k_ct[0] == 0.1f && t.k_ct[1] == 0.2f && t.k_ct[2] == 0.3f, "ct_installed and k_ct parsed");
    TEST_CHECK(!run_energy_sensing_summed(&t), "nothing about topology: not summed");
    run_energy_sensing_add(&t, 0x031Fu, 1u, 0.0f);
    TEST_CHECK(run_energy_sensing_summed(&t), "0x031F = 1 with the zone map not fully set: summed");
    run_energy_sensing_add(&t, 0x0320u, 2u, 0.0f);
    run_energy_sensing_add(&t, 0x0321u, 2u, 0.0f);
    TEST_CHECK(run_energy_sensing_summed(&t), "two of three map entries set: 0x031F still decides");
    run_energy_sensing_add(&t, 0x0322u, 2u, 0.0f);
    TEST_CHECK(run_energy_sensing_summed(&t), "all three map entries 2: summed");
    run_energy_sensing_add(&t, 0x0322u, 1u, 0.0f);
    TEST_CHECK(!run_energy_sensing_summed(&t), "a fully set map that is not all 2 decides: not summed (even with 0x031F = 1)");
    const uint8_t relay[3] = { 1, 2, 4 }, ct[3] = { 1, 2, 4 };
    TEST_CHECK(run_energy_sensing_covers_heaters(3, relay, ct, t.k_ct, t.installed, run_energy_sensing_summed(&t)), "parsed config covers the heaters");
    run_energy_sensing_add(&t, 0x0322u, 2u, 0.0f);
    TEST_CHECK(!run_energy_sensing_covers_heaters(3, relay, ct, t.k_ct, t.installed, run_energy_sensing_summed(&t)), "summed topology parsed: not trusted");
}

/* M4b: information-only flag, a state, no number and no mode changes. Healthy = 10800 W counter against 10800 W of nameplate at full duty. */
static void below_run(sim_t *s, uint32_t sec, double pwr_w, uint64_t key)
{
    for (int i = 0; i < NZ; i++) { s_duty[i] = 1.0f; }
    s->pico_valid = true;
    s->pico_power_w = (float)pwr_w;
    /* PICOPWR: the estimate's mirror of the Pico's 120 s window fills from zero (full window as divisor). Warm it before the run so the
     * thresholds below are tested on a full window, as on a kiln that has been powered for two minutes or more. */
    for (int i = 0; i < 130; i++) { s->pico_wh += pwr_w / 3600.0; sim_tick(s, 1000u); }
    sim_tick(s, 1000u);
    s->pico_wh += pwr_w / 3600.0; /* the counter also covers the second before the run's first tick */
    start_run(s, key);
    sim_run(s, sec, pwr_w);
}
static bool below_flag(void) { SNAP(&s_snap); return (s_snap.flags & RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE) != 0; }

static void test_below_nameplate(void)
{
    TEST_SECTION("run_energy M4b: MEASURED_BELOW_NAMEPLATE below 70 percent of the estimate; information only");
    sim_t s;
    sim_reset(&s); below_run(&s, 1200, 10800.0, 1);
    TEST_CHECK(!below_flag(), "healthy run (100 percent): not set");
    sim_reset(&s); below_run(&s, 1200, 9180.0, 1);
    TEST_CHECK(!below_flag(), "aged kiln at 85 percent: not set");
    sim_reset(&s); below_run(&s, 1200, 7200.0, 1);
    TEST_CHECK(below_flag(), "one of three sensors dead (about 67 percent): set");
    SNAP(&s_snap);
    TEST_CHECK(s_snap.measured_s >= 1190 && (s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0, "the measurement is still used (no mode change, no MEASURED_LOW)");
    TEST_CHECK(s_snap.total_wh >= 2395 && s_snap.total_wh <= 2404, "and the total is the counter's, 7200 W x 1200 s = 2400 Wh");
    sim_reset(&s); below_run(&s, 1200, 7500.0, 1);
    TEST_CHECK(below_flag(), "69.4 percent: set");
    sim_reset(&s); below_run(&s, 1200, 7700.0, 1);
    TEST_CHECK(!below_flag(), "71.3 percent: not set");
    sim_reset(&s); below_run(&s, 1200, 8200.0, 1);
    TEST_CHECK(!below_flag(), "75.9 percent: not set");
    /* hysteresis: once set, a ratio over the run between 70 and 75 percent keeps it; above 75 percent clears it */
    sim_reset(&s); below_run(&s, 600, 7200.0, 1);
    TEST_CHECK(below_flag(), "set at 67 percent");
    sim_run(&s, 200, 10800.0); /* the cumulative ratio climbs: (7200*600+10800*200)/3600 / (10800*800/3600) = 0.75 .. just reached */
    sim_run(&s, 20, 10800.0);
    TEST_CHECK(!below_flag(), "cleared once the run-so-far ratio is above 75 percent");
    sim_reset(&s); below_run(&s, 600, 7200.0, 1);
    sim_run(&s, 150, 10800.0); /* about 73 percent: between the thresholds */
    TEST_CHECK(below_flag(), "between 70 and 75 percent after being set: stays set");
    /* nameplate missing never sets it */
    sim_reset(&s);
    for (int i = 0; i < NZ; i++) { s_plate[i] = 0.0f; }
    s.total_w = 0.0f;
    below_run(&s, 1200, 3000.0, 1);
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE) == 0, "nameplate unknown: never set");
    /* a nameplate gap earlier in the run (flag NAMEPLATE_MISSING) keeps the information flag off for the whole run */
    sim_reset(&s);
    for (int i = 0; i < NZ; i++) { s_duty[i] = 1.0f; s_plate[i] = 0.0f; }
    s.total_w = 0.0f;
    s.key = 1; s.active = true;
    sim_run(&s, 30, 0.0); /* no counter: estimated ticks with an unknown nameplate */
    for (int i = 0; i < NZ; i++) { s_plate[i] = 3600.0f; }
    s.total_w = 10800.0f;
    s.pico_valid = true; s.pico_power_w = 3000.0f;
    sim_run(&s, 700, 3000.0);
    SNAP(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_NAMEPLATE_MISSING) != 0 && s_snap.measured_s > 600 &&
                   (s_snap.flags & RUN_ENERGY_FLAG_MEASURED_BELOW_NAMEPLATE) == 0,
               "NAMEPLATE_MISSING earlier in the run: measured seconds at 28 percent still never set it");
    /* too little estimate */
    sim_reset(&s); below_run(&s, 5, 1000.0, 1);
    TEST_CHECK(!below_flag(), "under 20 Wh of estimate: not evaluated");
}

/* M1: the idle age must not wrap with the 32 bit tick clock (49.7 days). */
static void test_ended_ago_no_wrap(void)
{
    TEST_SECTION("run_energy M1: ended_ago_s survives the 32 bit millisecond clock wrapping while idle");
    sim_t s; sim_reset(&s);
    s.now_ms = 0xFFFFFF00u;
    start_run(&s, 1);
    sim_run(&s, 30, 0.0);
    s.active = false;
    sim_tick(&s, 1000u); /* the end tick */
    uint64_t idle_s = 0;
    for (int i = 0; i < 1200; i++) { sim_tick(&s, 3600000u); idle_s += 3600u; } /* 1200 h = 50 days, the clock wraps once */
    SNAP(&s_snap);
    TEST_CHECK(idle_s == 4320000u && s_snap.ended_ago_s == 4320000u, "50 days idle across the wrap: ended_ago_s is exact");
    sim_tick(&s, 7000u);
    SNAP(&s_snap);
    TEST_CHECK(s_snap.ended_ago_s == 4320007u, "and keeps counting");
}

int main(void)
{
    test_measured_across_bucket_edge();
    test_below_nameplate();
    test_ended_ago_no_wrap();
    test_fallback_known_answer();
    test_fallback_uses_duty();
    test_nameplate_missing_flag();
    test_vent_without_power();
    test_source_switch();
    test_pico_reboot();
    test_missed_ticks();
    test_restart_and_freeze();
    test_overflow_48h();
    test_epoch_backfill();
    test_bucket_saturation();
    test_edge_bucket_index();
    test_no_drift();
    test_h1_two_second_frames();
    test_h1_jitter_and_bogus_jump();
    test_h2_untrusted_and_nan();
    test_sensing_rule();
    test_net_pico_model_cases();
    test_net_collapse_and_recovery();
    test_net_never_at_start_or_after_outage();
    test_net_min_estimate_and_partial_recovery();
    test_net_switch_no_double_count();
    test_m1_wrong_nameplate_keeps_measurement();
    test_l1_idle_ring_follows_relays();
    test_l2_pico_restart_resets_ring();
    test_picopwr_pico_reboot_fill_window();
    test_esp_reboot_with_full_pico_window();
    test_back_to_back_runs_pass_on_a_tail();
    test_late_ticks_multi_second_pushes();
    test_two_zones_on_one_channel_pico_model();
    test_snapshot_needs_scratch();
    test_m1_first_tick_trust();
    test_l1_partial_nameplate_jump_bound();
    test_l5_pure_rules();
    test_h2_high_flag_info_only();
    test_m1_zone_on_fractions();
    test_m2_handover();
    test_m3_gap_across_bucket_edge();
    test_l1_buckets_add_up();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
