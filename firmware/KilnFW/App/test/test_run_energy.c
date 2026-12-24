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
} sim_t;

static void sim_reset(sim_t *s)
{
    memset(s, 0, sizeof(*s));
    s->now_ms = 1000000u;
    s->pico_power_w = 0.0f;
    s->total_w = 10800.0f;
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
    in.zone_duty = s_duty;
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
    in.zone_count = NZ; in.zone_duty = s_duty; in.zone_nameplate_w = s_plate;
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
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
