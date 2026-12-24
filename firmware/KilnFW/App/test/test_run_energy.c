// Host tests for persist/run_energy.c (cost-e1): run energy accounting in 15 minute buckets.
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh == 1000, "only the zone with a nameplate counts");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_NAMEPLATE_MISSING) != 0, "nameplate-missing flag set");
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh == 60 + 3 + 60, "no negative step, no re-count of the old base, one estimated tick");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_REBASED) != 0, "rebase flagged");
    /* an implausible upward jump is treated the same way */
    s.pico_wh += 1.0e6;
    sim_tick(&s, 1000u);
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh == 50 && s_snap.elapsed_s == 50 && s_snap.measured_s == 50, "the counter delta covers the 40 s gap");

    sim_t e; sim_reset(&e);
    e.pico_power_w = NAN;
    for (int i = 0; i < NZ; i++) s_duty[i] = 1.0f; /* 10800 W */
    sim_tick(&e, 1000u);
    start_run(&e, 9);
    sim_tick(&e, 600000u); /* a 10 minute stall */
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh == 100, "first run 100 Wh");
    s.active = false;
    sim_run(&s, 50, 3600.0); /* energy keeps flowing on the counter, the run is over */
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh == 100 && !s_snap.active && s_snap.valid && s_snap.elapsed_s == 100, "frozen after the end, still valid");
    start_run(&s, 2);
    sim_run(&s, 20, 3600.0);
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh >= 20 && s_snap.total_wh <= 21 && s_snap.active, "the second run starts from zero (one idle second may be credited)");
    TEST_CHECK(bucket_sum(&s_snap) == s_snap.total_wh, "buckets add up to the total");
    TEST_CHECK(s_snap.elapsed_s == 20, "elapsed restarted");
    /* a new key without an idle tick in between also resets */
    s.key = 3;
    sim_tick(&s, 1000u);
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.run_start_epoch == 0, "unknown at start");
    memset(&in, 0, sizeof(in));
    in.run_active = true; in.run_key = 1; in.now_ms = s.now_ms + 1000u; in.now_utc = 1800000100u;
    in.zone_count = NZ; in.zone_on = s_duty; in.zone_nameplate_w = s_plate;
    run_energy_tick(&in);
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.elapsed_s == 100 && s_snap.run_start_epoch == 1800000000u, "back-filled: now minus 100 s elapsed");
    in.now_ms += 1000u; in.now_utc += 1u;
    run_energy_tick(&in);
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.run_start_epoch == 1800000000u, "kept once known");
    /* known at start */
    sim_reset(&s);
    s.utc = 1800005000u; s.key = 2; s.active = true;
    sim_tick(&s, 1000u);
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.buckets[0] == 900 && s_snap.buckets[1] == 0, "900 s of 1 Wh/s: all in bucket 0, none in bucket 1");
    sim_run(&s, 1, 0.0);
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.estimated_s == 0 && (s_snap.flags & RUN_ENERGY_FLAG_REBASED) == 0, "jittered 6 Wh steps are never rejected (floor on the bound's dt)");
    /* a genuine bogus jump: 10 x nameplate x dt (dt = 2 s) */
    const uint32_t before = s_snap.total_wh;
    s.pico_wh += 10.0 * 10800.0 * 2.0 / 3600.0;
    sim_tick(&s, 1000u);
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.total_wh == 10800, "total equals the estimate (3 x 3600 W x 1 h)");
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_UNTRUSTED) != 0, "untrusted flag set");
    TEST_CHECK(s_snap.measured_s == 0 && s_snap.estimated_s == 3600, "no second measured");
    /* NaN power while the link and the counter are valid */
    sim_reset(&s); full_power();
    s.pico_valid = true; s.pico_wh = 100.0; s.pico_power_w = NAN;
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    sim_run(&s, 600, 3600.0);
    run_energy_get_snapshot(&s_snap);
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

static void test_h2_net_collapse_and_recover(void)
{
    TEST_SECTION("run_energy H2b: measured collapses to 0 with relays on: estimate takes over within ~84 s, loss bounded by the window, recovers");
    sim_t s; sim_reset(&s);
    full_power();
    s.pico_valid = true; s.pico_wh = 0.0; s.pico_power_w = 10800.0f;
    frames_t f = { 0.0, 0 };
    sim_tick(&s, 1000u);
    start_run(&s, 1);
    frames_run(&s, &f, 600, 10800.0, 2u, 0u);       /* A: good */
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) == 0 && s_snap.estimated_s == 0, "no false alarm while measured matches");
    uint32_t est_before = s_snap.estimated_s;
    frames_run(&s, &f, 300, 0.0, 2u, 0u);           /* B: the counter stops (sensor gone) with the relays on */
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK((s_snap.flags & RUN_ENERGY_FLAG_MEASURED_LOW) != 0, "implausibly-low flag set");
    TEST_CHECK(s_snap.estimated_s - est_before >= 200 && s_snap.estimated_s - est_before <= 300 - 60, "switched to the estimate within about 120 s");
    const double true_b = 10800.0 * 900.0 / 3600.0; /* 2700 Wh over A + B */
    TEST_CHECK(s_snap.total_wh + 360u >= (uint32_t)true_b && s_snap.total_wh <= (uint32_t)true_b + 4u,
               "total loses at most 120 s of the estimated power (360 Wh) against the true energy");
    frames_run(&s, &f, 400, 10800.0, 2u, 0u);       /* C: the sensor is back */
    run_energy_get_snapshot(&s_snap);
    const uint32_t meas_c = s_snap.measured_s;
    frames_run(&s, &f, 100, 10800.0, 2u, 0u);
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.measured_s - meas_c >= 95, "measured is used again after the recovery time");
    const double true_all = 10800.0 * 1300.0 / 3600.0;
    TEST_CHECK(s_snap.total_wh + 360u >= (uint32_t)(true_all + 10800.0 * 100.0 / 3600.0) && s_snap.total_wh <= (uint32_t)(true_all + 3000.0 + 8.0), "total after recovery stays within the same bound");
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(s_snap.active && s_snap.elapsed_s == 300, "one run: elapsed carries on through the hand-over");
    TEST_CHECK(s_snap.total_wh == 100 + 100 + 50, "energy continues (100 + 100 + 50 Wh), no reset");
    TEST_CHECK(s_snap.buckets[0] == 250, "same bucket");
    s.active = run_energy_run_active(false, false);
    sim_run(&s, 30, 0.0);
    run_energy_get_snapshot(&s_snap);
    TEST_CHECK(!s_snap.active && s_snap.total_wh == 250, "frozen at the end of the session");
    s.key = 42; s.active = run_energy_run_active(true, false); s_duty[1] = 0.0f; s_duty[0] = 1.0f;
    sim_tick(&s, 1000u);
    sim_run(&s, 10, 0.0);
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
    run_energy_get_snapshot(&s_snap);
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
        run_energy_get_snapshot(&s_snap);
        if (bucket_sum(&s_snap) + s_snap.overflow_wh != s_snap.total_wh) { bad++; }
    }
    TEST_CHECK(bad == 0, "the sum of the buckets plus overflow equals the total at every tick");
    TEST_CHECK(s_snap.total_wh > 1000, "the sequence did accumulate energy");
}

int main(void)
{
    test_measured_across_bucket_edge();
    test_fallback_known_answer();
    test_fallback_uses_duty();
    test_nameplate_missing_flag();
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
    test_h2_net_collapse_and_recover();
    test_h2_high_flag_info_only();
    test_m1_zone_on_fractions();
    test_m2_handover();
    test_m3_gap_across_bucket_edge();
    test_l1_buckets_add_up();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
