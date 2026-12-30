// Host tests for persist/element_watch_feed.c, element_watch_state.c and element_watch_store.c (AGEFW-1): the REAL feed code driven with fake sources, over a
// real cfg_fs scratch directory. Written in the order production calls it: a tick per second, the firing's relays cycling, the executor state changing.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"

int g_test_failures = 0;
int g_test_count = 0;

#include "cfg_fs.h"
#include "stubs/flash_hop_host_stub.h"
#include "../drivers/persist/element_watch_feed.h"
#include "../drivers/persist/element_watch_state.h"
#include "../drivers/persist/element_watch_store.h"

bool uart_bridge_ext_flash_worker_started(void) { return true; }

#ifdef _WIN32
#include <direct.h>
#define EWT_MKDIR(p) _mkdir(p)
#define EWT_RMDIR(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define EWT_MKDIR(p) mkdir((p), 0755)
#define EWT_RMDIR(p) rmdir(p)
#endif
#include <stdio.h>

static const char *SCRATCH = "cfg_fs_test_element_watch";

static void mount_fresh(void)
{
    cfg_fs_deinit();
    char path[600];
    snprintf(path, sizeof(path), "%s/.tmp/%s", SCRATCH, ELEMENT_WATCH_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/%s", SCRATCH, ELEMENT_WATCH_FILE_PATH);
    remove(path);
    snprintf(path, sizeof(path), "%s/.tmp", SCRATCH);
    EWT_RMDIR(path);
    EWT_RMDIR(SCRATCH);
    EWT_MKDIR(SCRATCH);
    (void)cfg_fs_init(SCRATCH, NULL);
}

static bool file_exists(void)
{
    bool e = false;
    return cfg_fs_exists(ELEMENT_WATCH_FILE_PATH, &e) == ESP_OK && e;
}

static size_t read_file(uint8_t *buf, size_t cap)
{
    size_t len = 0;
    if (cfg_fs_read(ELEMENT_WATCH_FILE_PATH, buf, cap, &len) != ESP_OK) return 0;
    return len;
}

/* ---- the fake world ---- */
static ewf_in_t IN;
static uint32_t HASH = 0x00C0FFEEu;

static void world_reset(void)
{
    memset(&IN, 0, sizeof(IN));
    IN.now_ms = 100000u;
    IN.k4_on = true;
    IN.relay_known = true;
    IN.cfg_known = true;
    for (int z = 0; z < 3; z++) IN.zone_hash[z] = HASH + (uint32_t)z;
    for (int z = 0; z < 3; z++) {
        IN.zone[z].eligible = true;
        IN.zone[z].amps_fresh = true;
        IN.zone[z].temp_valid = true;
        IN.zone[z].amps = 14.0f;
        IN.zone[z].temp_c = 200.0f;
    }
}

static void reboot(void)
{
    element_watch_feed_reset_for_test();
    element_watch_state_reset_for_test();
}

static void tick(void)
{
    IN.now_ms += 1000u;
    element_watch_feed_tick(&IN);
}

static uint32_t total_samples(int z)
{
    uint32_t t = 0;
    const element_watch_t *w = element_watch_feed_peek_for_test();
    for (int b = 0; b < (int)EW_BANDS; b++) t += w->col[z][b].total;
    return t;
}

typedef struct {
    int ticks;
    float t0, rate;          /* zone temperature: t0 + rate * tick */
    float gain[3];           /* amps = 14 x gain x (1 - 0.03 T / 1100) */
    int stale_until;         /* the current is not fresh before this tick (-1: always fresh), INT32_MAX: never fresh */
    uint8_t inelig;          /* zones without a usable channel */
    bool k4_off, relay_unknown;
    int pause_from, pause_to;/* ticks of a pause (-1: none) */
    bool always_on;          /* the relays stay on (a zone at full power) */
    ewf_run_t end;           /* the run state after the last tick */
    int fault_zone_at;       /* tick at which zone 0 reports its own trip (-1: none) */
    int autotune_at;         /* tick from which the autotune flag is set (-1: none) */
    int clear_at;            /* tick at which "Measure again" is pressed (-1: none) */
} fspec_t;

static fspec_t spec_default(void)
{
    fspec_t s;
    memset(&s, 0, sizeof(s));
    s.ticks = 4000;
    s.t0 = 160.0f;
    s.rate = 0.3f;
    s.gain[0] = s.gain[1] = s.gain[2] = 1.0f;
    s.stale_until = -1;
    s.pause_from = s.pause_to = -1;
    s.end = EWF_RUN_DONE;
    s.fault_zone_at = -1;
    s.autotune_at = -1;
    s.clear_at = -1;
    return s;
}

/* Ticks [from, to) of a firing as the telemetry task sees it: each zone's relay on 45 s of every 60 s (or always), the zone temperature rising. */
static void fire_range(const fspec_t *s, int from, int to)
{
    for (int t = from; t < to; t++) {
        const bool paused = s->pause_from >= 0 && t >= s->pause_from && t < s->pause_to;
        IN.run = paused ? EWF_RUN_PAUSED : EWF_RUN_RUNNING;
        IN.autotune = s->autotune_at >= 0 && t >= s->autotune_at;
        IN.k4_on = !s->k4_off;
        IN.relay_known = !s->relay_unknown;
        if (s->clear_at == t) element_watch_restart();
        for (int z = 0; z < 3; z++) {
            const float temp = s->t0 + s->rate * (float)t;
            ewf_zone_in_t *zi = &IN.zone[z];
            zi->temp_c = temp;
            zi->eligible = !(s->inelig & (1u << z));
            zi->relay_on = s->always_on || (t % 60) < 45;
            zi->amps_fresh = !(s->stale_until >= 0 && t < s->stale_until);
            zi->amps = 14.0f * s->gain[z] * (1.0f - 0.03f * temp / 1100.0f);
            zi->faulted = (z == 0 && s->fault_zone_at >= 0 && t >= s->fault_zone_at);
        }
        tick();
    }
}

/* The run ends; the executor stays in its end state for a tick, then is idle again. */
static void fire_finish(ewf_run_t end)
{
    IN.run = end;
    IN.autotune = false;
    for (int z = 0; z < 3; z++) IN.zone[z].relay_on = false, IN.zone[z].faulted = false;
    tick();
    if (end != EWF_RUN_IDLE) {
        IN.run = EWF_RUN_IDLE;
        tick();
    }
}

static void fire(const fspec_t *s)
{
    fire_range(s, 0, s->ticks);
    fire_finish(s->end);
}

static void setup(void)
{
    mount_fresh();
    reboot();
    world_reset();
    element_watch_feed_tick(&IN); /* the first tick reads the (absent) file */
}

static ew_out_t got(void)
{
    ew_out_t o;
    (void)element_watch_get(&o);
    return o;
}

static const ew_rec_t *rec(void)
{
    return &element_watch_feed_peek_for_test()->rec;
}

static void test_cadence(void)
{
    TEST_SECTION("first tick publishes; samples 4 s after a relay-on, then every 30 s; no file during a firing");
    mount_fresh();
    reboot();
    world_reset();
    ew_out_t o;
    TEST_CHECK(!element_watch_get(&o) && o.state == EW_ST_NONE, "nothing published before the first tick");
    tick();
    TEST_CHECK(element_watch_get(&o) && o.state == EW_ST_MEASURING && o.counted == 0 && o.needed == EW_REF_N && o.stage == 0,
               "an empty record with current sensors publishes 'measuring 0 of 3' once the file is found absent (AGEFW-3 L9: also after Measure again and a reload)");
    TEST_CHECK(!file_exists(), "no file is created for an empty record");
    fspec_t s = spec_default();
    fire_range(&s, 0, 600);
    TEST_CHECK(total_samples(0) == 20, "10 relay cycles of 45 s on give 2 samples each (4 s after the edge, 30 s later)");
    TEST_CHECK(total_samples(1) == 20 && total_samples(2) == 20, "the same for every zone");
    TEST_CHECK(!file_exists(), "nothing is written during a firing");
}

static void test_three_firings_and_file(void)
{
    TEST_SECTION("three firings make the reference; one write at the end of each, none during");
    setup();
    const fspec_t s = spec_default();
    uint8_t a[1024], b[1024];
    size_t la = 0;
    for (int k = 0; k < 3; k++) {
        fire_range(&s, 0, 2000);
        const size_t lb = read_file(b, sizeof(b));
        TEST_CHECK(k == 0 ? !file_exists() : (lb == la && memcmp(a, b, la) == 0), "the file is as it was in the middle of the firing");
        fire_range(&s, 2000, s.ticks);
        fire_finish(EWF_RUN_DONE);
        la = read_file(a, sizeof(a));
        TEST_CHECK(la == sizeof(ew_rec_t) + 4u, "after the firing the file is rev + record");
    }
    TEST_CHECK(got().state == EW_ST_MEASURING && got().stage == 1 && got().counted == 0, "references done: the first result is three ratios away");
    TEST_CHECK(rec()->zone[0].has_ref && rec()->zone[1].has_ref && rec()->zone[2].has_ref, "every zone has its reference");
    TEST_CHECK(rec()->zone_hash[0] == HASH && rec()->zone_hash[2] == HASH + 2u, "the record carries each zone's hash");
    for (int k = 0; k < 3; k++) fire(&s);
    TEST_CHECK(got().state == EW_ST_NORMAL, "three equal firings later: normal");
    fspec_t w = s;
    w.gain[0] = w.gain[1] = w.gain[2] = 0.85f;
    for (int k = 0; k < 3; k++) fire(&w);
    TEST_CHECK(got().state == EW_ST_WEAKER && got().percent == 15, "15 percent less current in the real firings: weaker, 15");
}

static void test_sources(void)
{
    TEST_SECTION("what is not sampled: stale current, uncommissioned or summed channel, K4 off, relay unknown");
    fspec_t s = spec_default();
    setup();
    s.stale_until = 1000000;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 0 && rec()->n_hist == 0 && rec()->last_use == EW_USE_OTHER, "stale current all firing: nothing learned, only the reason (no current values: other) is recorded");
    setup();
    s = spec_default();
    s.inelig = 0x2u;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && rec()->zone[2].n_cand == 1 && rec()->zone[1].n_cand == 0, "an unusable channel on zone 2: no samples, no record; the others count");
    setup();
    s = spec_default();
    s.k4_off = true;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 0, "K4 off all firing: nothing counted");
    setup();
    s = spec_default();
    s.relay_unknown = true;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 0, "relay state unknown all firing: nothing counted");
    setup();
    s = spec_default();
    s.stale_until = 2000;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && rec()->zone[0].band[0][0] == 0 && rec()->zone[0].band[0][5] != 0, "stale for the first half: only the bands sampled while fresh");
    /* the first fresh tick takes a due sample */
    setup();
    IN.run = EWF_RUN_RUNNING;
    for (int z = 0; z < 3; z++) { IN.zone[z].relay_on = true; IN.zone[z].temp_c = 500.0f; IN.zone[z].amps_fresh = false; }
    for (int t = 0; t < 10; t++) tick();
    TEST_CHECK(total_samples(0) == 0, "no sample while the current is stale");
    for (int z = 0; z < 3; z++) IN.zone[z].amps_fresh = true;
    tick();
    TEST_CHECK(total_samples(0) == 1, "the first fresh tick after the due time takes the sample");
}

static void test_pause(void)
{
    TEST_SECTION("pause: no samples while paused, the 4 s clock starts again after it");
    setup();
    IN.run = EWF_RUN_RUNNING;
    uint32_t last = 0;
    int first_after = -1, in_pause = 0;
    for (int t = 0; t < 400; t++) {
        const bool paused = t >= 100 && t < 220;
        IN.run = paused ? EWF_RUN_PAUSED : EWF_RUN_RUNNING;
        for (int z = 0; z < 3; z++) { IN.zone[z].temp_c = 300.0f + 0.1f * (float)t; IN.zone[z].relay_on = true; }
        tick();
        const uint32_t n = total_samples(0);
        if (paused && n != last) in_pause++;
        if (t >= 220 && first_after < 0 && n != last) first_after = t;
        last = n;
    }
    TEST_CHECK(in_pause == 0, "no sample while paused");
    TEST_CHECK(first_after == 224, "the first sample after the resume comes 4 s later, not at the resume tick");
    TEST_CHECK(element_watch_feed_peek_for_test() != NULL && !file_exists(), "a pause does not end the firing (no file)");
}

static void test_run_ends(void)
{
    TEST_SECTION("how a firing ends: done and stopped count; a fault, a zone trip, autotune, Measure again do not");
    setup();
    fspec_t s = spec_default();
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && file_exists(), "done: counted and written");
    s.end = EWF_RUN_IDLE;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 2, "stopped by the user: used (the bands are met)");
    uint8_t a[1024], b[1024];
    const size_t la = read_file(a, sizeof(a));
    s.end = EWF_RUN_FAULTED;
    fire(&s);
    const size_t lb = read_file(b, sizeof(b));
    TEST_CHECK(rec()->zone[0].n_cand == 2 && la == lb && rec()->last_use == EW_USE_FAULT && !element_watch_feed_dirty_for_test(), "a fault or a trip: not used, only the reason (fault) is written");
    s = spec_default();
    s.fault_zone_at = 1500;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 2, "a zone's own trip in an otherwise finished firing: not used");
    s = spec_default();
    s.autotune_at = 0;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 2, "an autotune run is not a firing: not used");
    s = spec_default();
    s.autotune_at = 3000;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 2, "autotune flagged in the middle: not used");
    s = spec_default();
    s.clear_at = 2000;
    fire_range(&s, 0, 2500);
    TEST_CHECK(file_exists() && rec()->zone[0].n_cand == 0, "Measure again in the middle: the record is gone at once, the stale file waits for idle");
    fire_range(&s, 2500, s.ticks);
    fire_finish(EWF_RUN_DONE);
    TEST_CHECK(rec()->n_post == 0 && rec()->zone[0].n_cand == 0 && !file_exists(), "that firing is not used and the stale file is deleted once idle");
    s = spec_default();
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && file_exists(), "the next firing starts the record again");
}

static void test_last_use(void)
{
    TEST_SECTION("AGEFW-1R3: whether the last finished firing was used, and why");
    setup();
    fspec_t s = spec_default();
    TEST_CHECK(got().last_use == EW_USE_NONE, "none yet at the start");
    fire(&s);
    TEST_CHECK(got().last_use == EW_USE_USED && rec()->last_use == EW_USE_USED, "a counted firing: used");
    fire(&s);
    fire(&s);
    const ew_hist_t h_before = rec()->hist[rec()->n_hist - 1];
    const uint8_t nh = rec()->n_hist;
    const uint16_t np = rec()->n_post;
    fspec_t f = s;
    f.fault_zone_at = 2000; /* a zone guard trips in the firing */
    fire(&f);
    TEST_CHECK(got().last_use == EW_USE_FAULT, "a faulted firing: fault");
    TEST_CHECK(rec()->n_hist == nh && rec()->n_post == np && rec()->hist[nh - 1].C == h_before.C, "and the ratios stay as they were");
    reboot();
    element_watch_feed_tick(&IN);
    TEST_CHECK(got().last_use == EW_USE_FAULT && rec()->last_use == EW_USE_FAULT, "a restart keeps it (it is in the record file)");
    fire(&s);
    TEST_CHECK(got().last_use == EW_USE_USED, "the next good firing: used");
    fspec_t a = s;
    a.autotune_at = 100;
    fire(&a);
    TEST_CHECK(got().last_use == EW_USE_OTHER, "an autotune run: other");
    fspec_t sh = s;
    sh.ticks = 60;
    fire(&sh);
    TEST_CHECK(got().last_use == EW_USE_SHORT, "a firing too short to measure: short");
    fire(&s);
    fspec_t nl = s;
    nl.stale_until = INT32_MAX;
    fire(&nl);
    TEST_CHECK(got().last_use == EW_USE_OTHER, "a full firing with no current value from the safety link: other, not 'too short'");
    fire(&s);
    fspec_t ns = s;
    ns.inelig = 0x7u;
    fire(&ns);
    TEST_CHECK(got().last_use == EW_USE_OTHER, "a full firing without a usable current sensor: other, not 'too short'");
    element_watch_restart();
    tick();
    TEST_CHECK(got().last_use == EW_USE_NONE && rec()->last_use == EW_USE_NONE, "'Measure again' clears it with the record");
}

static void test_restart_mid_firing(void)
{
    TEST_SECTION("restart in mid firing: what was seen since counts when the band rule is met");
    setup();
    const fspec_t s = spec_default();
    fire(&s);
    fire(&s);
    fire(&s);
    fire(&s);
    TEST_CHECK(rec()->zone[0].has_ref && rec()->n_post == 1, "three references and one ratio");
    reboot(); /* the board restarts; the file stays */
    world_reset();
    fspec_t h = spec_default();
    h.t0 = 700.0f; /* the firing carries on at 700 C: bands 700-1300 */
    h.ticks = 2000;
    fire(&h);
    TEST_CHECK(rec()->n_post == 2 && rec()->last_ok, "after the restart the firing counts with what was seen (three bands)");
    TEST_CHECK(fabsf(rec()->hist[rec()->n_hist - 1].C - 1.0f) < 0.01f, "and gives a ratio against the reference stored before the restart");
    reboot();
    world_reset();
    h = spec_default();
    h.t0 = 1200.0f; /* one band only */
    h.ticks = 500;
    fire(&h);
    TEST_CHECK(rec()->n_post == 2 && rec()->last_ok && !element_watch_feed_dirty_for_test(), "a firing that only met one band gives no ratio and changes nothing");
    reboot();
    world_reset();
    tick();
    TEST_CHECK(rec()->n_post == 2 && got().state == EW_ST_MEASURING, "a power loss with no firing resumed counts nothing and keeps the record");
}

static void test_empty_record_with_and_without_sensors(void)
{
    TEST_SECTION("AGEFW-3 L9: an empty record says 'measuring 0 of 3' only where a current sensor can measure; no file is written for it");
    mount_fresh();
    reboot();
    world_reset();
    for (int z = 0; z < 3; z++) IN.zone[z].eligible = false; /* a kiln without current sensors */
    tick();
    TEST_CHECK(got().state == EW_ST_NONE, "no usable current sensor: nothing to say, no card");
    IN.zone[1].eligible = true; /* a sensor is commissioned */
    tick();
    TEST_CHECK(got().state == EW_ST_MEASURING && got().counted == 0 && got().stage == 0, "the sensor appears: the card shows measuring at once");
    IN.zone[1].eligible = false;
    tick();
    TEST_CHECK(got().state == EW_ST_NONE, "the sensor is gone again: no card");
    TEST_CHECK(!file_exists(), "no file was written for any of it");
    setup(); /* with sensors: two firings, then Measure again, then a page reload (a plain read of the published result) */
    const fspec_t s = spec_default();
    fire(&s);
    fire(&s);
    TEST_CHECK(got().state == EW_ST_MEASURING && got().counted == 2, "two firings counted");
    element_watch_restart();
    tick();
    TEST_CHECK(got().state == EW_ST_MEASURING && got().counted == 0 && got().stage == 0 && got().last_use == EW_USE_NONE, "after Measure again the result is 'measuring 0 of 3', not 'nothing'");
    TEST_CHECK(!file_exists(), "the file is gone and none is written for the empty record");
    tick();
    tick();
    TEST_CHECK(got().state == EW_ST_MEASURING && got().counted == 0 && !file_exists(), "it stays so for a reload; still no file");
}

static void test_hash_and_requests(void)
{
    TEST_SECTION("changed configuration, Measure again, a switch, a factory reset");
    setup();
    const fspec_t s = spec_default();
    fire(&s);
    fire(&s);
    TEST_CHECK(file_exists() && rec()->zone[0].n_cand == 2, "two firings recorded");
    IN.zone_hash[0] = HASH + 100u; /* one zone's relay, thermocouple, current channel changed */
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 2, "a changed hash seen on one tick only changes nothing (the masks are read without a lock)");
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && rec()->zone_hash[0] == HASH + 100u && rec()->zone[1].n_cand == 2 && rec()->zone[2].n_cand == 2,
               "seen on two ticks: only that zone starts again, the others go on");
    TEST_CHECK(file_exists(), "the file is not touched by the change (a switch back before any firing loses nothing)");
    IN.zone_hash[0] = HASH;
    tick();
    tick();
    TEST_CHECK(file_exists() && rec()->zone[0].n_cand == 2 && rec()->zone[1].n_cand == 2 && rec()->zone_hash[0] == HASH, "switching back with no firing in between: the zone's record is there again");
    IN.zone_hash[0] = HASH + 100u;
    tick();
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && rec()->zone_hash[0] == HASH + 100u, "(changed again)");
    IN.zone_hash[0] = HASH;
    IN.cfg_known = false; /* configuration load failed: unknown, nothing cleared, nothing counted */
    IN.zone_hash[1] = 0u;
    tick();
    tick();
    TEST_CHECK(rec()->zone[1].n_cand == 2 && rec()->zone_hash[1] == HASH + 1u, "an unknown configuration clears nothing");
    IN.cfg_known = true;
    IN.zone_hash[1] = HASH + 1u;
    IN.zone_hash[2] = 0u; /* the kiln has two zones now */
    tick();
    tick();
    TEST_CHECK(rec()->zone[2].n_cand == 0 && rec()->zone[0].n_cand == 2 && rec()->zone[1].n_cand == 2 && rec()->zone_hash[2] == 0u,
               "a lower zone count drops only the zone that is gone");
    world_reset();
    fire(&s);
    TEST_CHECK(rec()->zone[0].has_ref && rec()->zone[1].has_ref, "the next firing completes the references");
    IN.zone_hash[0] = HASH + 5u; /* another configuration, used for a firing: only now is the old record of that zone replaced */
    tick();
    tick();
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && !rec()->zone[0].has_ref && rec()->zone[1].has_ref, "a firing in the new configuration counts per zone: the restarted zone one, the others go on");
    IN.zone_hash[0] = HASH;
    tick();
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && rec()->zone[1].has_ref, "switching back after a firing: that zone starts again");
    element_watch_restart();
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && !file_exists() && rec()->zone_hash[0] == HASH, "'Measure again': record and file gone, hash kept");
    fire(&s);
    TEST_CHECK(file_exists(), "(a new record)");
    element_watch_request_clear();
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && !file_exists(), "a switch to another kiln (posted by the configuration store): the same");
    fire(&s);
    TEST_CHECK(file_exists(), "(a new record)");
    TEST_CHECK(element_watch_store_erase_for_reset() == ESP_OK && !file_exists(), "a kiln factory reset deletes the file");
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && !file_exists(), "...and the next tick drops the RAM record without recreating the file");
    TEST_CHECK(element_watch_store_erase_for_reset() == ESP_ERR_NOT_FOUND, "a reset with nothing stored reports not found");
    /* a write built before a reset cannot recreate the file */
    ew_rec_t r;
    memset(&r, 0, sizeof(r));
    element_watch_seal(&r);
    const uint32_t g0 = element_watch_state_gen();
    element_watch_request_clear();
    TEST_CHECK(element_watch_store_write(&r, g0) && !file_exists(), "a queued write with an older generation is dropped");
    TEST_CHECK(element_watch_store_write(&r, element_watch_state_gen()) && file_exists(), "a write with the current generation lands");
}

static void test_store_damage(void)
{
    TEST_SECTION("store: write, read, CRC error, newer version, wrong size, never blocks");
    setup();
    const fspec_t s = spec_default();
    fire(&s);
    ew_rec_t r;
    memset(&r, 0xAA, sizeof(r));
    TEST_CHECK(element_watch_store_read(&r) == EWS_READ_OK && element_watch_rec_valid(&r, sizeof(r)) && r.zone[0].n_cand == 1, "the written record reads back and validates");
    uint8_t buf[1024];
    const size_t len = read_file(buf, sizeof(buf));
    /* CRC error */
    buf[4 + EW_HDR_LEN + 20] ^= 0x10u;
    TEST_CHECK(cfg_fs_write_atomic(ELEMENT_WATCH_FILE_PATH, buf, len) == ESP_OK && element_watch_store_read(&r) == EWS_READ_BAD, "a flipped body byte reads as unusable");
    reboot();
    world_reset();
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 0 && got().state == EW_ST_MEASURING && got().counted == 0, "a damaged file: start empty (measuring from the start)");
    TEST_CHECK(file_exists(), "the damaged file stays until the next write");
    fire(&s);
    TEST_CHECK(element_watch_store_read(&r) == EWS_READ_OK && r.zone[0].n_cand == 1, "the next firing's write replaces it with a good record");
    /* newer version (properly sealed) */
    ew_rec_t nv = r;
    nv.version = EW_VERSION + 1u;
    nv.crc = 0;
    uint8_t fb[4 + sizeof(ew_rec_t)];
    memset(fb, 0, 4);
    fb[0] = 1;
    memcpy(fb + 4, &nv, sizeof(nv));
    TEST_CHECK(cfg_fs_write_atomic(ELEMENT_WATCH_FILE_PATH, fb, sizeof(fb)) == ESP_OK && element_watch_store_read(&r) == EWS_READ_BAD, "a newer version reads as unusable");
    reboot();
    world_reset();
    tick();
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && element_watch_store_read(&r) == EWS_READ_OK, "a newer-version file never blocks the measurement");
    /* wrong size */
    TEST_CHECK(cfg_fs_write_atomic(ELEMENT_WATCH_FILE_PATH, buf, len - 9u) == ESP_OK && element_watch_store_read(&r) == EWS_READ_BAD, "a truncated file reads as unusable");
    TEST_CHECK(cfg_fs_delete(ELEMENT_WATCH_FILE_PATH) == ESP_OK && element_watch_store_read(&r) == EWS_READ_ABSENT, "no file reads as absent");
}

static void test_write_retry(void)
{
    TEST_SECTION("a write that fails stays pending and is retried when idle");
    setup();
    const fspec_t s = spec_default();
    cfg_fs_deinit(); /* the partition is not available */
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 1 && element_watch_feed_dirty_for_test(), "the firing is counted in RAM and the write is still pending");
    (void)cfg_fs_init(SCRATCH, NULL);
    for (int i = 0; i < 30; i++) tick();
    TEST_CHECK(element_watch_feed_dirty_for_test() && !file_exists(), "no retry before the wait is over");
    for (int i = 0; i < 40; i++) tick();
    TEST_CHECK(!element_watch_feed_dirty_for_test() && file_exists(), "retried after 60 s, written");
    /* a retry never runs during a firing */
    setup();
    cfg_fs_deinit();
    fire(&s);
    (void)cfg_fs_init(SCRATCH, NULL);
    fire_range(&s, 0, 200);
    TEST_CHECK(element_watch_feed_dirty_for_test() && !file_exists(), "pending writes wait for the end of the next firing");
    fire_range(&s, 200, s.ticks);
    fire_finish(EWF_RUN_DONE);
    TEST_CHECK(!element_watch_feed_dirty_for_test() && file_exists() && rec()->zone[0].n_cand == 2, "and then the record with both firings is written");
}

static void test_unmounted_and_backoff(void)
{
    TEST_SECTION("a store that is not mounted at the first tick hides no good record; failed writes back off");
    setup();
    const fspec_t s = spec_default();
    fire(&s);
    fire(&s);
    cfg_fs_deinit();
    reboot();
    world_reset();
    tick();
    ew_rec_t r;
    TEST_CHECK(element_watch_store_read(&r) == EWS_READ_RETRY, "not mounted: the file's state is unknown, not damaged");
    (void)cfg_fs_init(SCRATCH, NULL);
    for (int i = 0; i < 70; i++) tick();
    TEST_CHECK(rec()->zone[0].n_cand == 2, "read once the store is there: the two firings are kept");
    /* a store that stays broken: attempts at 0, 60, 180, 420, 900 ... s */
    setup();
    cfg_fs_deinit();
    fire(&s);
    for (int i = 0; i < 100; i++) tick(); /* the second attempt fails too, the third is due 180 s after the first */
    (void)cfg_fs_init(SCRATCH, NULL);
    for (int i = 0; i < 60; i++) tick();
    TEST_CHECK(element_watch_feed_dirty_for_test(), "160 s after the first failure: still waiting (60 s, then 120 s)");
    for (int i = 0; i < 40; i++) tick();
    TEST_CHECK(!element_watch_feed_dirty_for_test() && file_exists(), "written at the third attempt");
}

static void test_sensor_factor(void)
{
    TEST_SECTION("a changed sensor factor: the record stays as measured, later firings are converted, only the firing it falls into is spoiled");
    const float k[3] = {0.01f, 0.02f, 0.0f}, g[3] = {0.0f, 0.715f, 0.715f}, c[3] = {0.0f, 2.0f, 0.0f};
    TEST_CHECK(fabsf(element_watch_zone_cal(1, k, g, c) - 1.0f / 0.00715f) < 0.1f, "one channel, default gain, no correction");
    TEST_CHECK(fabsf(element_watch_zone_cal(3, k, g, c) - 1.0f / 0.00715f) < 0.1f, "two channels: the mean");
    TEST_CHECK(element_watch_zone_cal(4, k, g, c) == 0.0f && element_watch_zone_cal(0, k, g, c) == 0.0f, "no factor or no channel: unknown");
    setup();
    fspec_t s = spec_default();
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 100.0f;
    fire(&s);
    fire(&s);
    const uint16_t b0 = rec()->zone[0].band[0][2];
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 110.0f;
    tick();
    ew_rec_t r;
    TEST_CHECK(rec()->zone[0].band[0][2] == b0 && !element_watch_feed_dirty_for_test(), "the stored bands and the file stay as they are");
    TEST_CHECK(element_watch_store_read(&r) == EWS_READ_OK && r.zone[0].cal == 100.0f, "with the factor they were measured with");
    fire_range(&s, 0, 2000);
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 100.0f;
    fire_range(&s, 2000, s.ticks);
    fire_finish(EWF_RUN_DONE);
    TEST_CHECK(rec()->zone[0].n_cand == 2, "a factor changed inside a firing: that firing is not used");
    for (int k = 0; k < 4; k++) fire(&s);
    TEST_CHECK(got().state == EW_ST_NORMAL || got().state == EW_ST_MEASURING, "(three ratios are needed)");
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 0.1f; /* 1000 times too small by mistake, corrected before the next firing */
    tick();
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 100.0f;
    tick();
    fire(&s);
    TEST_CHECK(fabsf(rec()->hist[rec()->n_hist - 1].C - 1.0f) < 0.005f, "a factor wrong by 1000 and corrected leaves the reference exact");
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 80.0f; /* the heater test: the same element now reads 0.8 times the amps */
    s.gain[0] = s.gain[1] = s.gain[2] = 0.8f;
    fire(&s);
    TEST_CHECK(fabsf(rec()->hist[rec()->n_hist - 1].C - 1.0f) < 0.005f, "a new factor between firings changes no ratio");
    reboot();
    world_reset();
    for (int z = 0; z < 3; z++) IN.zone[z].cal = 80.0f;
    fire(&s);
    TEST_CHECK(fabsf(rec()->hist[rec()->n_hist - 1].C - 1.0f) < 0.005f, "nor after a restart");
}

static void test_eligibility_and_hash(void)
{
    TEST_SECTION("zone eligibility rules and the configuration hash");
    const uint8_t relay[3] = {1, 2, 4}, ct3[3] = {1, 2, 4};
    const float k[3] = {0.1f, 0.1f, 0.1f};
    TEST_CHECK(element_watch_zone_eligible(0, 3, true, false, ct3, relay, k), "a commissioned, own channel: usable");
    TEST_CHECK(!element_watch_zone_eligible(0, 3, false, false, ct3, relay, k), "sensing not installed");
    TEST_CHECK(!element_watch_zone_eligible(0, 3, true, true, ct3, relay, k), "summed topology (one sensor on the supply)");
    const float k0[3] = {0.1f, 0.0f, 0.1f};
    TEST_CHECK(!element_watch_zone_eligible(1, 3, true, false, ct3, relay, k0) && element_watch_zone_eligible(0, 3, true, false, ct3, relay, k0), "an uncommissioned channel (k_ct 0) rules out only its zone");
    const uint8_t shared[3] = {1, 1, 4};
    TEST_CHECK(!element_watch_zone_eligible(0, 3, true, false, shared, relay, k) && element_watch_zone_eligible(2, 3, true, false, shared, relay, k), "a channel shared with another zone is not that zone's current");
    const uint8_t noct[3] = {0, 2, 4};
    TEST_CHECK(!element_watch_zone_eligible(0, 3, true, false, noct, relay, k), "a zone without a channel");
    const uint8_t norelay[3] = {0, 2, 4};
    TEST_CHECK(!element_watch_zone_eligible(0, 3, true, false, ct3, norelay, k), "a zone without a heater relay");
    TEST_CHECK(!element_watch_zone_eligible(2, 2, true, false, ct3, relay, k), "a zone past the zone count");
    const uint32_t h0 = element_watch_zone_hash(1, 2, 2, 2);
    TEST_CHECK(h0 != 0u && h0 == element_watch_zone_hash(1, 2, 2, 2), "the zone hash is stable and never 0");
    TEST_CHECK(h0 != element_watch_zone_hash(0, 2, 2, 2) && h0 != element_watch_zone_hash(1, 3, 2, 2) &&
                   h0 != element_watch_zone_hash(1, 2, 3, 2) && h0 != element_watch_zone_hash(1, 2, 2, 3),
               "zone, relay, thermocouple and current channel each change it");
}

static void test_back_to_back(void)
{
    TEST_SECTION("two runs with no idle tick between them are two firings (run key)");
    setup();
    fspec_t s = spec_default();
    s.ticks = 1500;
    IN.run_key = 1u;
    fire_range(&s, 0, s.ticks);
    IN.run_key = 2u; /* the next run started: the executor never showed an end state */
    fire_range(&s, 0, s.ticks);
    TEST_CHECK(rec()->zone[0].n_cand == 1, "the first run counted when the key changed");
    fire_finish(EWF_RUN_DONE);
    TEST_CHECK(rec()->zone[0].n_cand == 2, "and the second at its own end: two firings, not one merged");
    IN.run_key = 3u;
    fire(&s);
    IN.run_key = 4u;
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand >= 2, "runs ending normally still count each");
}

static void test_zone_change_in_firing(void)
{
    TEST_SECTION("a zone whose configuration changes in a firing: only that zone is spoiled");
    setup();
    fspec_t s = spec_default();
    fire(&s);
    fire(&s);
    TEST_CHECK(rec()->zone[0].n_cand == 2 && rec()->zone[1].n_cand == 2, "two firings recorded");
    fire_range(&s, 0, 2500);
    IN.zone_hash[0] = HASH + 77u;
    fire_range(&s, 2500, 2503); /* settles (two ticks) in the firing: the zone restarts */
    TEST_CHECK(rec()->zone[0].n_cand == 0, "the zone restarted in the firing");
    fire_range(&s, 2503, s.ticks);
    fire_finish(EWF_RUN_DONE);
    TEST_CHECK(rec()->zone[0].n_cand == 0 && rec()->zone[0].has_ref == 0, "the rest of that firing is not counted for the zone");
    TEST_CHECK(rec()->zone[1].has_ref && rec()->zone[2].has_ref, "the other zones complete their reference from the same firing");
    /* the same in the very first firing, with nothing stored yet: the samples of the old wiring must not count for the new one */
    setup();
    tick();
    tick();
    fire_range(&s, 0, 2500);
    for (int z = 0; z < 3; z++) IN.zone_hash[z] = HASH + 77u + (uint32_t)z;
    fire_range(&s, 2500, s.ticks);
    fire_finish(EWF_RUN_DONE);
    TEST_CHECK(rec()->zone[0].n_cand == 0 && got().last_use == EW_USE_SETUP, "first firing, every zone rewired in it: nothing counted, reason: the setup changed");
    for (int z = 0; z < 3; z++) IN.zone_hash[z] = HASH + (uint32_t)z;
    /* a change seen for the first time on the very tick the firing ends is not settled: the zone adds nothing */
    setup();
    fire(&s);
    fire(&s);
    fire_range(&s, 0, s.ticks);
    IN.zone_hash[0] = HASH + 88u;
    IN.run = EWF_RUN_DONE;
    tick();
    TEST_CHECK(rec()->zone[0].n_cand == 2 && rec()->zone[1].has_ref, "an unsettled hash at the end: that zone's samples are dropped, the others count");
}

static void test_state_copy(void)
{
    TEST_SECTION("published state: a copy-out, one owner");
    element_watch_state_reset_for_test();
    ew_out_t o, in;
    memset(&in, 0, sizeof(in));
    in.state = EW_ST_WEAKER;
    in.percent = 15;
    TEST_CHECK(!element_watch_get(&o), "nothing published: false");
    element_watch_state_publish(&in);
    TEST_CHECK(element_watch_get(&o) && o.state == EW_ST_WEAKER && o.percent == 15, "the published struct is copied out");
    in.percent = 20;
    element_watch_state_publish(&in);
    TEST_CHECK(element_watch_get(&o) && o.percent == 20, "a newer one replaces it");
    TEST_CHECK(!element_watch_state_take_clear(), "no request pending");
    element_watch_restart();
    TEST_CHECK(element_watch_state_take_clear() && !element_watch_state_take_clear(), "a posted request is taken once");
}

int main(void)
{
    test_cadence();
    test_three_firings_and_file();
    test_sources();
    test_pause();
    test_run_ends();
    test_restart_mid_firing();
    test_last_use();
    test_empty_record_with_and_without_sensors();
    test_hash_and_requests();
    test_store_damage();
    test_write_retry();
    test_unmounted_and_backoff();
    test_sensor_factor();
    test_eligibility_and_hash();
    test_back_to_back();
    test_zone_change_in_firing();
    test_state_copy();
    printf("\n%d/%d checks passed\n", g_test_count - g_test_failures, g_test_count);
    return g_test_failures ? 1 : 0;
}
